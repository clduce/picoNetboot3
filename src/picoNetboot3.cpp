#include "definitions.h"
#include "board.h"
#include "netcfg.h"
#include "heartbeat.h"
#include "unit_id.h"
#include "selftest.h"
#include "Arduino_10BASE_T1S_UDP.h"
#include "microchip/TC6_Arduino_10BASE_T1S.h"
#include "pico/stdlib.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/address_mapped.h"
#include <stdio.h>
#include <string.h>

/* RP2350 Vector Table Offset Register — fall back to hard value if SDK header
   hasn't defined it yet (it lives in hardware/regs/m33.h on pico-sdk 2.x). */
#ifndef M33_VTOR_OFFSET
#define M33_VTOR_OFFSET 0x0000ED08u
#endif
#define VTOR_OFFSET M33_VTOR_OFFSET

/* Globals owned by main.cpp */
extern TC6::TC6_Arduino_10BASE_T1S  t1s_phy;
extern Arduino_10BASE_T1S_UDP       udp_server;
extern int      activated_interface;
extern uint8_t  ready;
extern uint8_t  reserved_command;
extern uint32_t reserved_flash_address;
extern uint16_t reserved_num_of_bytes;
extern uint16_t reserved_erase_sector;
extern uint8_t  reserved_program_data[];

extern void Deinit(); /* defined in init.cpp */

/* Forward declaration */
static void picoNetboot3_t1s_udp_handler(int packetSize);

/* Running CRC32 accumulator state.
   Reset to 0xFFFFFFFF at the start of each new firmware image and updated
   page-by-page as data arrives.  Finalized with XOR 0xFFFFFFFF on request.
   Matches Python binascii.crc32 (ISO-HDLC / zlib polynomial 0xEDB88320). */
static uint32_t s_app_crc32         = 0xFFFFFFFFu;
static uint32_t s_app_bytes_written = 0;

/* Bootloader self-update unlock state.
   Set by BOOTLOADER_UNLOCK_COMMAND; cleared by any command that is not
   part of the bootloader programming sequence (see handler below).
   No timeout — the flag persists until explicitly cleared. */
static bool s_bootloader_unlocked = false;

/* SET_NETWORK: settings accepted in the handler, applied after the reply has
   been sent so the host gets its answer from the old address. */
static bool        s_net_pending = false;
static NetSettings s_net_new;
bool lan_apply_network(const NetSettings &n);   /* lan.cpp */

/* --------------------------------------------------------------------------
   Little-endian extraction helpers for the UDP packet buffer.
   -------------------------------------------------------------------------- */
static inline uint32_t read_le32(const uint8_t *p) {
    return ((uint32_t)p[0])        |
           ((uint32_t)p[1] <<  8)  |
           ((uint32_t)p[2] << 16)  |
           ((uint32_t)p[3] << 24);
}

static inline uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* --------------------------------------------------------------------------
   Feed len bytes of data into a running CRC32 accumulator.

   Uses the ISO-HDLC / zlib polynomial (reflected form 0xEDB88320).
   The caller supplies the current accumulator value (start with 0xFFFFFFFF)
   and receives the updated value; XOR with 0xFFFFFFFF to finalise.

   Kept as a separate accumulation step so the running transfer CRC can be
   updated incrementally as flash pages arrive.
   -------------------------------------------------------------------------- */
static uint32_t crc32_feed(uint32_t crc, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1u));
    }
    return crc;
}

/* --------------------------------------------------------------------------
   Compute the CRC32 of a flash region by reading it directly through the
   XIP window.  The result is a fully-finalised CRC (XOR'd with 0xFFFFFFFF)
   suitable for direct comparison with binascii.crc32 output in Python.
   -------------------------------------------------------------------------- */
static uint32_t flash_readback_crc32(uint32_t flash_offset, uint32_t len) {
    const uint8_t *p = (const uint8_t *)(XIP_BASE + flash_offset);
    return crc32_feed(0xFFFFFFFFu, p, len) ^ 0xFFFFFFFFu;
}

/* --------------------------------------------------------------------------
   Jump to the application code stored at PICONETBOOT3_APPCODE_OFFSET.

   The RP2350 (Cortex-M33) boots from address 0 (XIP_BASE).  The application
   vector table starts at XIP_BASE + PICONETBOOT3_APPCODE_OFFSET.  Booting it
   requires:
     1. Writing the new vector table address to the VTOR register so interrupt
        vectors resolve correctly in the application.
     2. Loading the initial stack pointer from word 0 of the new vector table.
     3. Branching to the reset handler stored in word 1.

   This is done in inline assembly to guarantee the exact instruction sequence
   with no compiler-inserted prologue or stack references.
   -------------------------------------------------------------------------- */
void picoNetboot3_go_to_appcode() {
    asm volatile(
        "ldr r0, =%[appcode]\n"   /* r0 = address of application vector table */
        "ldr r1, =%[vtor]\n"      /* r1 = address of VTOR register */
        "str r0, [r1]\n"          /* VTOR = application vector table address */
        "ldmia r0, {r0, r1}\n"   /* r0 = initial SP, r1 = reset handler */
        "msr msp, r0\n"           /* set main stack pointer */
        "bx  r1\n"                /* branch to application reset handler */
        :
        : [appcode] "i" (XIP_BASE + PICONETBOOT3_APPCODE_OFFSET),
          [vtor]    "i" (PPB_BASE + VTOR_OFFSET)
        :);
}

/* --------------------------------------------------------------------------
   Service the 10BASE-T1S network stack and dispatch any received UDP packet.
   Called every iteration of the main loop.
   -------------------------------------------------------------------------- */
void picoNetboot3_t1s_service() {
    t1s_phy.service();
    int packetSize = udp_server.parsePacket();
    if (packetSize > 0)
        picoNetboot3_t1s_udp_handler(packetSize);
}

/* --------------------------------------------------------------------------
   Parse an incoming UDP packet and respond to bootloader commands.

   The bootloader uses a simple single-byte command protocol.  All responses
   are sent synchronously within this function except PROGRAM_COMMAND and
   ERASE_COMMAND, which set reserved_command and return immediately (the
   actual flash operation is deferred to picoNetboot3_reserved_command_handler
   in the main loop so it runs outside of the network interrupt context).

   The ACTIVATE_COMMAND handshake must be received before any other command
   is accepted.  While a deferred flash operation is in progress (ready == 0)
   only READY_BUSY_COMMAND is accepted so the host can poll for completion.
   -------------------------------------------------------------------------- */
static void picoNetboot3_t1s_udp_handler(int packetSize) {
    static uint8_t udp_buffer[RECEIVE_BUFFER_SIZE];

    if (packetSize > RECEIVE_BUFFER_SIZE) {
        printf("[ ERROR ] UDP packet too big: %d bytes (max %d)\n",
               packetSize, RECEIVE_BUFFER_SIZE);
        return;
    }

    udp_server.read(udp_buffer, packetSize);

    uint8_t command = udp_buffer[0];

    if (command == ACTIVATE_COMMAND)
        activated_interface = UDP_INTERFACE;

    if (activated_interface != UDP_INTERFACE) {
        printf("[ ERROR ] Interface not yet activated. Command ignored.\n");
        return;
    }

    if (!ready && command != READY_BUSY_COMMAND) {
        printf("[ INFO  ] System is busy. Command ignored.\n");
        return;
    }

    /* Clear the bootloader unlock flag for any command that is not part of
       the bootloader programming sequence:
         READY_BUSY_COMMAND      — polled between every page; must not clear.
         PROGRAM_COMMAND         — handles flag per-address inside the case.
         BOOTLOADER_UNLOCK_CMD   — sets the flag; must not also clear it.
       Everything else (version, CRC queries, self-test, go, etc.) clears it,
       so the unlock must be immediately followed by the -b programming session. */
    if (command != READY_BUSY_COMMAND &&
        command != PROGRAM_COMMAND &&
        command != BOOTLOADER_UNLOCK_COMMAND &&
        command != ACTIVATE_COMMAND) {
        s_bootloader_unlocked = false;
    }

    udp_server.beginPacket(udp_server.remoteIP(), udp_server.remotePort());

    switch (command) {

        /* Poll readiness. Returns 1 when idle, 0 while a flash operation is
           in progress. Accepted even while busy (ready == 0). */
        case READY_BUSY_COMMAND:
            udp_server.write(&ready, 1);
            break;

        /* Return the 3-byte firmware version (major, minor, patch). */
        case VERSION_COMMAND: {
            printf("[RECEIVED] VERSION_COMMAND\n");
            /* [major][minor][patch][PCB number (uint16 LE), from v1.3.0].
               Older hosts read only the first 3 bytes. */
            uint16_t const pcb = board_pcb_number();
            uint8_t const version[] = {
                PICONETBOOT3_MAJOR_VERSION,
                PICONETBOOT3_MINOR_VERSION,
                PICONETBOOT3_PATCH_VERSION,
                (uint8_t)(pcb & 0xFF),
                (uint8_t)(pcb >> 8)
            };
            udp_server.write(version, sizeof(version));
            break;
        }

        /* Unit identity as one line of text (see unit_id.h). */
        case ID_COMMAND: {
            printf("[RECEIVED] ID_COMMAND\n");
            char reply[128];
            int n = unit_id_reply(reply, sizeof(reply));
            udp_server.write((const uint8_t *)reply, (size_t)n);
            break;
        }

        /* Read num_of_bytes from flash starting at flash_address.
           Packet format: [CMD(1)] [address(4 LE)] [length(2 LE)] */
        case READ_COMMAND: {
            printf("[RECEIVED] READ_COMMAND\n");
            if (packetSize < 7) break;
            uint32_t flash_address = read_le32(udp_buffer + 1);
            uint16_t num_of_bytes  = read_le16(udp_buffer + 5);
            /* Only inside the flash: above PICO_FLASH_SIZE_BYTES the XIP window
               aliases or maps other memory. (Written to avoid uint32 overflow.) */
            if (num_of_bytes >= 1 && num_of_bytes <= MAX_READ_BYTES &&
                flash_address < (uint32_t)PICO_FLASH_SIZE_BYTES &&
                num_of_bytes <= (uint32_t)PICO_FLASH_SIZE_BYTES - flash_address)
                udp_server.write((uint8_t *)(XIP_BASE + flash_address), num_of_bytes);
            break;
        }

        /* Queue a 256-byte page write to flash. The actual write is deferred
           to picoNetboot3_reserved_command_handler() so it runs with
           interrupts disabled in the main loop, not inside the network stack.
           Writes to the bootloader region (address < PICONETBOOT3_APPCODE_OFFSET)
           require a prior BOOTLOADER_UNLOCK_COMMAND within the 60-second window.
           Packet format: [CMD(1)] [address(4 LE)] [length(2 LE)] [data(256)] */
        case PROGRAM_COMMAND: {
            if (packetSize < 7) {
                printf("[ ERROR ] Packet too short: got %d bytes, need 7+\n", packetSize);
                break;
            }
            uint32_t flash_address = read_le32(udp_buffer + 1);
            uint16_t num_of_bytes  = read_le16(udp_buffer + 5);

            /* App-region write clears the BL unlock flag so the unlock is
               consumed by the programming session that follows it. */
            if (flash_address >= PICONETBOOT3_APPCODE_OFFSET)
                s_bootloader_unlocked = false;

            /* BL-region write requires the unlock flag.  Return a 1-byte
               error (0x01) so the Python client can detect the rejection
               immediately rather than silently writing nothing. */
            if (flash_address < PICONETBOOT3_APPCODE_OFFSET && !s_bootloader_unlocked) {
                printf("[ ERROR ] Bootloader write rejected — run --unlockbootloader first\n");
                uint8_t err = 0x01;
                udp_server.write(&err, 1);
                break;
            }

            printf("[RECEIVED] %u Bytes -> FLASH 0x%08lX\n",
                   num_of_bytes, (unsigned long)flash_address);

            if (num_of_bytes > FLASH_PAGE_SIZE) {
                printf("[ ERROR ] Payload exceeds flash page size\n");
                break;
            }
            if (packetSize < 7 + num_of_bytes) {
                printf("[ ERROR ] Packet size smaller than declared payload\n");
                break;
            }

            reserved_flash_address = flash_address;
            reserved_num_of_bytes  = num_of_bytes;
            memset(reserved_program_data, 0, FLASH_PAGE_SIZE);
            memcpy(reserved_program_data, udp_buffer + 7, num_of_bytes);
            reserved_command = PROGRAM_COMMAND;
            ready = 0;
            break;
        }

        /* Queue a 4 KB sector erase.
           Erasing a sector in the bootloader region requires a prior
           BOOTLOADER_UNLOCK_COMMAND within the 60-second window.
           Packet format: [CMD(1)] [sector_number(2 LE)] */
        case ERASE_COMMAND: {
            printf("[RECEIVED] ERASE_COMMAND\n");
            if (packetSize < 3) {
                printf("[ ERROR ] Erase command too short\n");
                break;
            }
            uint16_t sector = read_le16(udp_buffer + 1);
            if (sector < PICONETBOOT3_APPCODE_OFFSET / FLASH_SECTOR_SIZE && !s_bootloader_unlocked) {
                printf("[ ERROR ] Bootloader sector erase rejected — send BOOTLOADER_UNLOCK_COMMAND first\n");
                break;
            }
            reserved_erase_sector = sector;
            reserved_command = ERASE_COMMAND;
            ready = 0;
            break;
        }

        /* Queue a jump to the application; handled after Deinit(). */
        case GO_TO_APPCODE_COMMAND:
            printf("[RECEIVED] GO_TO_APPCODE_COMMAND\n");
            reserved_command = GO_TO_APPCODE_COMMAND;
            ready = 0;
            break;

        /* Return the total flash size in bytes (4-byte little-endian). */
        case FLASH_SIZE_COMMAND: {
            printf("[RECEIVED] FLASH_SIZE_COMMAND\n");
            uint32_t flash_size = PICO_FLASH_SIZE_BYTES;
            udp_server.write((uint8_t *)&flash_size, 4);
            break;
        }

        /* Activation handshake. Returns the PICONETBOOT3_ACTIVATION_RESPONSE
           string so the host can confirm it is talking to this bootloader. */
        case ACTIVATE_COMMAND: {
            printf("[RECEIVED] ACTIVATE_COMMAND\n");
            activated_interface = UDP_INTERFACE;
            static const uint8_t activation_response[] = PICONETBOOT3_ACTIVATION_RESPONSE;
            udp_server.write(activation_response, sizeof(activation_response));
            break;
        }

        /* Return the running transfer CRC (accumulates across all PROGRAM_COMMANDs
           since the last page written to PICONETBOOT3_APPCODE_OFFSET). */
        case READ_TRANSFER_CRC_COMMAND: {
            uint32_t crc = s_app_crc32 ^ 0xFFFFFFFFu;
            printf("[RECEIVED] READ_TRANSFER_CRC_COMMAND. CRC-T: 0x%08X\n", crc);
            udp_server.write((uint8_t *)&crc, 4);
            break;
        }

        /* Compute and return the CRC32 of the bootloader flash region.
           Guard against calling flash_readback_crc32 with offset 0 and len 0:
           evaluating XIP_BASE+0 with no bytes written causes the UDP write
           to silently fail, returning an empty packet to the host. */
        case READ_FLASH_BOOTLOADER_CRC_COMMAND: {
            uint32_t crc = (s_app_bytes_written > 0)
                           ? flash_readback_crc32(0, s_app_bytes_written)
                           : 0x00000000u;
            printf("[RECEIVED] READ_FLASH_BOOTLOADER_CRC_COMMAND. CRC: 0x%08X\n", crc);
            udp_server.write((uint8_t *)&crc, 4);
            break;
        }

        /* Compute and return the CRC32 of the application flash region. */
        case READ_FLASH_APP_CRC_COMMAND: {
            uint32_t crc = (s_app_bytes_written > 0)
                           ? flash_readback_crc32(PICONETBOOT3_APPCODE_OFFSET, s_app_bytes_written)
                           : 0x00000000u;
            printf("[RECEIVED] READ_FLASH_APP_CRC_COMMAND. CRC: 0x%08X\n", crc);
            udp_server.write((uint8_t *)&crc, 4);
            break;
        }

        /* Power on the Experiment Processor and boot it into UF2 bootloader mode
           so its firmware can be updated over USB.
           Sequence: hold reset → assert UF2_BOOT low → apply power →
                     release reset → release UF2_BOOT. */
        case PUT_EXPERIMENT_INTO_UF2_COMMAND: {
            printf("[RECEIVED] PUT_EXPERIMENT_INTO_UF2_COMMAND\n");

            gpio_put(PIN_EXP_RESET, false);

            gpio_set_dir(PIN_EXP_UF2_BOOT, GPIO_OUT);
            gpio_put(PIN_EXP_UF2_BOOT, false);

            gpio_put(PIN_EXP_PWR_EN, true);
            sleep_ms(100);

            gpio_put(PIN_EXP_RESET, true);

            sleep_ms(10);
            gpio_set_dir(PIN_EXP_UF2_BOOT, GPIO_IN);
            break;
        }

        /* Set temporary network settings (RAM only). Validated here, stored in
           the watchdog-scratch hand-off block, applied after the reply. */
        case SET_NETWORK_COMMAND: {
            printf("[RECEIVED] SET_NETWORK_COMMAND\n");
            uint8_t response = 0x00;
            if (packetSize >= 15) {
                NetSettings n;
                memcpy(n.ip,   udp_buffer + 1, 4);
                memcpy(n.mask, udp_buffer + 5, 4);
                memcpy(n.gw,   udp_buffer + 9, 4);
                n.plca_node_id   = udp_buffer[13];
                n.plca_max_nodes = udp_buffer[14];
                if (netcfg_valid(n)) {
                    s_net_new     = n;
                    s_net_pending = true;
                    response      = 0x01;
                } else {
                    printf("[ ERROR ] SET_NETWORK rejected: invalid settings\n");
                }
            } else {
                printf("[ ERROR ] SET_NETWORK packet too short\n");
            }
            udp_server.write(&response, 1);
            break;
        }

        /* Unlock the bootloader flash region for 60 seconds.
           Packet format: [CMD(1)] [magic(4 LE)] where magic == BOOTLOADER_UNLOCK_MAGIC.
           Returns 0x01 on success, 0x00 on magic mismatch.
           Must be sent before any PROGRAM or ERASE targeting address < 128 KB. */
        case BOOTLOADER_UNLOCK_COMMAND: {
            printf("[RECEIVED] BOOTLOADER_UNLOCK_COMMAND\n");
            uint8_t response = 0x00;
            if (packetSize >= 5 && read_le32(udp_buffer + 1) == BOOTLOADER_UNLOCK_MAGIC) {
                s_bootloader_unlocked = true;
                printf("[ INFO  ] Bootloader region unlocked\n");
                response = 0x01;
            } else {
                printf("[ ERROR ] Bootloader unlock failed — wrong magic\n");
            }
            udp_server.write(&response, 1);
            break;
        }

        /* Run all hardware self-tests and return formatted [PASS]/[FAIL]/[INFO]
           text to the host.  The test suite takes ~15-20 s; the host must
           use an appropriately long socket timeout. */
        case SELFTEST_COMMAND: {
            printf("[RECEIVED] SELFTEST_COMMAND\n");
            uint8_t results[SELFTEST_COUNT];
            selftest_log_reset();
            heartbeat_busy(60000);          /* cleared to the 2 s hold below */
            selftest_run_all(results);
            heartbeat_busy();
            int log_len = 0;
            const char *log = selftest_get_log(&log_len);
            udp_server.write((const uint8_t *)log, (size_t)log_len);
            break;
        }

        default:
            break;
    }

    udp_server.endPacket();

    if (s_net_pending) {
        s_net_pending = false;
        netcfg_store(s_net_new);
        lan_apply_network(s_net_new);
    }
}

/* --------------------------------------------------------------------------
   Execute deferred flash commands from the main loop.

   Flash writes and erases must run with interrupts disabled (the XIP cache
   becomes unavailable during flash operations).  Placing this function in
   the .time_critical section ensures it runs from RAM so it does not fetch
   instructions through XIP while flash is busy.

   Commands handled here:
     GO_TO_APPCODE — calls Deinit() then jumps to the application.
     PROGRAM       — validates bounds/alignment, erases if sector-aligned,
                     writes one 256-byte page, then updates the running CRC.
     ERASE         — erases one 4 KB sector by sector number.

   On completion (or error) ready is set back to 1 so the host knows it can
   send the next command.
   -------------------------------------------------------------------------- */
__attribute__((noinline, section(".time_critical.picoNetboot3_reserved_command_handler")))
void picoNetboot3_reserved_command_handler() {
    switch (reserved_command) {

        case GO_TO_APPCODE_COMMAND:
            printf("[RECEIVED] GO_TO_APPCODE_COMMAND — jumping\n");
            Deinit();
            picoNetboot3_go_to_appcode();
            break;

        case PROGRAM_COMMAND: {
            uint32_t flash_address = reserved_flash_address;
            uint16_t num_of_bytes  = reserved_num_of_bytes;

            /* Reject writes outside flash, misaligned writes, and bootloader-region
               writes that somehow arrived without the unlock flag set. */
            if (flash_address >= (uint32_t)PICO_FLASH_SIZE_BYTES ||
                num_of_bytes > (uint32_t)PICO_FLASH_SIZE_BYTES - flash_address ||
                flash_address % FLASH_PAGE_SIZE != 0 ||
                (flash_address < PICONETBOOT3_APPCODE_OFFSET && !s_bootloader_unlocked)) {
                printf("[ ERROR ] Out-of-bounds, misaligned, or unlocked bootloader write\n");
                reserved_command = NO_COMMAND;
                ready = 1;
                break;
            }
            if (num_of_bytes == 0 || num_of_bytes % FLASH_PAGE_SIZE != 0) {
                printf("[ ERROR ] Invalid chunk size\n");
                reserved_command = NO_COMMAND;
                ready = 1;
                break;
            }

            heartbeat_busy();
            uint32_t irq = save_and_disable_interrupts();
            /* Auto-erase the sector when writing to the first page of a sector.
               Both app and bootloader regions use this same mechanism — the
               Python tool sends pages in forward order so the erase always
               occurs before any pages in that sector are written. */
            if (flash_address % FLASH_SECTOR_SIZE == 0)
                flash_range_erase(flash_address, FLASH_SECTOR_SIZE);
            flash_range_program(flash_address, reserved_program_data, num_of_bytes);
            restore_interrupts(irq);

            /* Reset the CRC accumulator at the start of a new image (either
               bootloader at address 0 or application at PICONETBOOT3_APPCODE_OFFSET),
               then accumulate across all subsequent pages of that image. */
            if (flash_address == 0 || flash_address == PICONETBOOT3_APPCODE_OFFSET) {
                s_app_crc32         = 0xFFFFFFFFu;
                s_app_bytes_written = 0;
            }
            s_app_crc32 = crc32_feed(s_app_crc32, reserved_program_data, num_of_bytes);
            s_app_bytes_written += num_of_bytes;

            reserved_command = NO_COMMAND;
            ready = 1;
            break;
        }

        case ERASE_COMMAND: {
            uint16_t sector = reserved_erase_sector;
            if ((uint32_t)PICO_FLASH_SIZE_BYTES / FLASH_SECTOR_SIZE <= sector ||
                (sector < PICONETBOOT3_APPCODE_OFFSET / FLASH_SECTOR_SIZE && !s_bootloader_unlocked)) {
                printf("[ ERROR ] Sector out of range or bootloader erase without unlock\n");
                reserved_command = NO_COMMAND;
                ready = 1;
                break;
            }
            heartbeat_busy();
            uint32_t irq = save_and_disable_interrupts();
            flash_range_erase((uint32_t)FLASH_SECTOR_SIZE * sector, FLASH_SECTOR_SIZE);
            restore_interrupts(irq);
            reserved_command = NO_COMMAND;
            ready = 1;
            break;
        }

        default:
            break;
    }
}
