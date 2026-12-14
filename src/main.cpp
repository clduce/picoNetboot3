#include "definitions.h"
#include "fram_i2c.h"
#include "board.h"
#include "SPI.h"
#include "Arduino_10BASE_T1S_UDP.h"
#include "microchip/TC6_Arduino_10BASE_T1S.h"
#include "pico/stdlib.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/gpio.h"
#include <stdio.h>

/* --------------------------------------------------------------------------
   Hardware peripheral singleton
   SPI1 must be declared before t1s_io (which stores a reference to it).
   -------------------------------------------------------------------------- */
HardwareSPI SPI1(spi1);

/* --------------------------------------------------------------------------
   Library object globals (referenced by lan.cpp and picoNetboot3.cpp)
   -------------------------------------------------------------------------- */
FRAM_I2C                     fram_memory(i2c1, I2C_ADDR_FRAM);
TC6::TC6_Io                  t1s_io(SPI1, PIN_LAN_CS, PIN_LAN_RESET, PIN_LAN_IRQ);
TC6::TC6_Arduino_10BASE_T1S  t1s_phy(t1s_io);
Arduino_10BASE_T1S_UDP        udp_server;

/* --------------------------------------------------------------------------
   Bootloader state (referenced by init.cpp, lan.cpp, picoNetboot3.cpp)
   -------------------------------------------------------------------------- */
int      activated_interface        = NO_INTERFACE;
uint8_t  ready                      = 1;
uint8_t  reserved_command           = NO_COMMAND;
uint32_t reserved_flash_address     = 0;
uint16_t reserved_num_of_bytes      = 0;
uint16_t reserved_erase_sector      = 0;
uint8_t  reserved_program_data[FLASH_PAGE_SIZE];

/* --------------------------------------------------------------------------
   Forward declarations
   -------------------------------------------------------------------------- */
void init_debug_uart();
void print_flash_info();
void Init();
void picoNetboot3_go_to_appcode();
void picoNetboot3_t1s_service();
void picoNetboot3_reserved_command_handler();
#include "heartbeat.h"
#include "unit_id.h"

/* --------------------------------------------------------------------------
   Entry point.

   On boot the CP reads PIN_NETBOOT_HEARTBEAT (pulled high internally).
   If the port processor is asserting it low we stay in the bootloader;
   otherwise we jump immediately to the application code at the fixed
   offset PICONETBOOT3_APPCODE_OFFSET (128 KB into flash).
   -------------------------------------------------------------------------- */
int main() {
    /* Board detection must come first: the debug UART TX pin depends on it,
       and on PCB6049 GPIO0 is the PSRAM chip select. */
    board_detect();
    init_debug_uart();
    printf("\nMicroLab picoNetboot3   ");
    printf("v%d.%d.%d\n", PICONETBOOT3_MAJOR_VERSION,PICONETBOOT3_MINOR_VERSION,PICONETBOOT3_PATCH_VERSION);
    printf("[ INFO  ] Board: %s (GPIO%d %s), debug UART TX on GPIO%u\n",
           board_name(), PIN_BOARD_ID, board_rev() == BOARD_PCB6049 ? "low" : "high",
           board_uart0_tx_pin());
    {
        char id[UNIT_ID_LEN + 1], uid[UNIT_UID_LEN + 1];
        unit_id_microlab(id);
        unit_id_chip_hex(uid);
        printf("[ INFO  ] MicroLab ID: %s (chip ID %s)\n", id, uid);
    }
    print_flash_info();

    gpio_init(PIN_NETBOOT_HEARTBEAT);
    gpio_set_dir(PIN_NETBOOT_HEARTBEAT, GPIO_IN);
    gpio_pull_up(PIN_NETBOOT_HEARTBEAT);

    if (gpio_get(PIN_NETBOOT_HEARTBEAT)) {
        printf("[ INFO  ]  Netboot pin is high. Jumping to application code at offset: 0x%08X\n",
               PICONETBOOT3_APPCODE_OFFSET);
        picoNetboot3_go_to_appcode();
        printf("Shouldn't be here...\n");
        while (1);
    }

    printf("[ INFO  ] Netboot pin is low. Running bootloader\n");
    /* From here GPIO15 is the heartbeat output (see heartbeat.h) */
    heartbeat_start();
    Init();

    while (1) {
        picoNetboot3_t1s_service();
        picoNetboot3_reserved_command_handler();
        heartbeat_poll();
    }
}
