#include "definitions.h"
#include "Arduino_10BASE_T1S_UDP.h"
#include "microchip/TC6_Arduino_10BASE_T1S.h"
#include "pico/stdlib.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/address_mapped.h"
#include <stdio.h>
#include <string.h>

/* RP2350 Vector Table Offset Register – fall back to hard value if SDK header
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

/* Running CRC32 state (ISO-HDLC / zlib polynomial, matches Python binascii.crc32). */
static uint32_t s_app_crc32        = 0xFFFFFFFFu;
static uint32_t s_app_bytes_written = 0;

static uint32_t crc32_feed(uint32_t crc, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1u));
    }
    return crc;
}

static uint32_t flash_readback_crc32(uint32_t flash_offset, uint32_t len) {
    const uint8_t *p = (const uint8_t *)(XIP_BASE + flash_offset);
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1u));
    }
    return crc ^ 0xFFFFFFFFu;
}

/* -------------------------------------------------------------------------- */

void picoNetboot3_go_to_appcode() {
    asm volatile(
        "ldr r0, =%[appcode]\n"
        "ldr r1, =%[vtor]\n"
        "str r0, [r1]\n"
        "ldmia r0, {r0, r1}\n"
        "msr msp, r0\n"
        "bx  r1\n"
        :
        : [appcode] "i" (XIP_BASE + PICONETBOOT3_APPCODE_OFFSET),
          [vtor]    "i" (PPB_BASE + VTOR_OFFSET)
        :);
}

void picoNetboot3_t1s_service() {
    t1s_phy.service();
    int packetSize = udp_server.parsePacket();
    if (packetSize > 0)
        picoNetboot3_t1s_udp_handler(packetSize);
}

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

    udp_server.beginPacket(udp_server.remoteIP(), udp_server.remotePort());

    switch (command) {

        case READY_BUSY_COMMAND:
            // printf("[RECEIVED] READY_BUSY_COMMAND\n");
            udp_server.write(&ready, 1);
            break;

        case VERSION_COMMAND: {
            printf("[RECEIVED] VERSION_COMMAND\n");
            static const uint8_t version[] = {
                PICONETBOOT3_MAJOR_VERSION,
                PICONETBOOT3_MINOR_VERSION,
                PICONETBOOT3_PATCH_VERSION
            };
            udp_server.write(version, sizeof(version));
            break;
        }

        case READ_COMMAND: {
            printf("[RECEIVED] READ_COMMAND\n");
            if (packetSize < 7) break;
            uint32_t flash_address =
                ((uint32_t)udp_buffer[1])        |
                ((uint32_t)udp_buffer[2] <<  8)  |
                ((uint32_t)udp_buffer[3] << 16)  |
                ((uint32_t)udp_buffer[4] << 24);
            uint16_t num_of_bytes =
                ((uint16_t)udp_buffer[5]) |
                ((uint16_t)udp_buffer[6] << 8);
            if (num_of_bytes >= 1 && num_of_bytes <= MAX_READ_BYTES)
                udp_server.write((uint8_t *)(XIP_BASE + flash_address), num_of_bytes);
            break;
        }

        case PROGRAM_COMMAND: {
            // printf("[RECEIVED] PROGRAM_COMMAND\n");
            if (packetSize < 7) {
                printf("[ ERROR ] Packet too short: got %d bytes, need 7+\n", packetSize);
                break;
            }
            uint32_t flash_address =
                ((uint32_t)udp_buffer[1])        |
                ((uint32_t)udp_buffer[2] <<  8)  |
                ((uint32_t)udp_buffer[3] << 16)  |
                ((uint32_t)udp_buffer[4] << 24);
            uint16_t num_of_bytes =
                ((uint16_t)udp_buffer[5]) |
                ((uint16_t)udp_buffer[6] << 8);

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

        case ERASE_COMMAND: {
            printf("[RECEIVED] ERASE_COMMAND\n");
            if (packetSize < 3) {
                printf("[ ERROR ] Erase command too short\n");
                break;
            }
            reserved_erase_sector =
                ((uint16_t)udp_buffer[1]) |
                ((uint16_t)udp_buffer[2] << 8);
            reserved_command = ERASE_COMMAND;
            ready = 0;
            break;
        }

        case GO_TO_APPCODE_COMMAND:
            printf("[RECEIVED] GO_TO_APPCODE_COMMAND\n");
            reserved_command = GO_TO_APPCODE_COMMAND;
            ready = 0;
            break;

        case FLASH_SIZE_COMMAND: {
            printf("[RECEIVED] FLASH_SIZE_COMMAND\n");
            uint32_t flash_size = PICO_FLASH_SIZE_BYTES;
            udp_server.write((uint8_t *)&flash_size, 4);
            break;
        }

        case ACTIVATE_COMMAND: {
            printf("[RECEIVED] ACTIVATE_COMMAND\n");
            activated_interface = UDP_INTERFACE;
            static const uint8_t activation_response[] = PICONETBOOT3_ACTIVATION_RESPONSE;
            udp_server.write(activation_response, sizeof(activation_response));
            break;
        }

        case READ_TRANSFER_CRC_COMMAND: {
            uint32_t crc = s_app_crc32 ^ 0xFFFFFFFFu;
            printf("[RECEIVED] READ_TRANSFER_CRC_COMMAND. CRC-T: 0x%08X\n", crc);
            udp_server.write((uint8_t *)&crc, 4);
            break;
        }

        case READ_FLASH_CRC_COMMAND: {
            uint32_t crc = flash_readback_crc32(PICONETBOOT3_APPCODE_OFFSET, s_app_bytes_written);
            printf("[RECEIVED] READ_FLASH_CRC_COMMAND.    CRC-F: 0x%08X\n", crc);
            udp_server.write((uint8_t *)&crc, 4);
            break;
        }

        default:
            break;
    }

    udp_server.endPacket();
}

/* Placed in RAM (.time_critical) so flash writes don't stall execution */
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

            // printf("[ Reserved ] PROGRAM 0x%08lX  len=%u\n", (unsigned long)flash_address, num_of_bytes);

            if (PICONETBOOT3_APPCODE_OFFSET > flash_address ||
                (uint32_t)PICO_FLASH_SIZE_BYTES < flash_address + num_of_bytes ||
                flash_address % FLASH_PAGE_SIZE != 0) {
                printf("[ ERROR ] Out-of-bounds or misaligned flash write\n");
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

            uint32_t irq = save_and_disable_interrupts();
            if (flash_address % FLASH_SECTOR_SIZE == 0)
                flash_range_erase(flash_address, FLASH_SECTOR_SIZE);
            flash_range_program(flash_address, reserved_program_data, num_of_bytes);
            restore_interrupts(irq);

            if (flash_address == PICONETBOOT3_APPCODE_OFFSET) {
                s_app_crc32         = 0xFFFFFFFFu;
                s_app_bytes_written = 0;
            }
            s_app_crc32 = crc32_feed(s_app_crc32, reserved_program_data, num_of_bytes);
            s_app_bytes_written += num_of_bytes;
            // printf("[ INFO ] Flash page committed\n");
            reserved_command = NO_COMMAND;
            ready = 1;
            break;
        }

        case ERASE_COMMAND: {
            uint16_t sector = reserved_erase_sector;
            if ((uint32_t)PICONETBOOT3_APPCODE_OFFSET / FLASH_SECTOR_SIZE > sector ||
                (uint32_t)PICO_FLASH_SIZE_BYTES / FLASH_SECTOR_SIZE <= sector) {
                reserved_command = NO_COMMAND;
                ready = 1;
                break;
            }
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
