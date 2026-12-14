#include "definitions.h"
#include "board.h"
#include "SPI.h"
#include "hardware/i2c.h"
#include "hardware/spi.h"
#include "hardware/uart.h"
#include "hardware/gpio.h"
#include "hardware/flash.h"
#include "pico/stdio_uart.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include "heartbeat.h"

/* Globals owned by main.cpp */
extern HardwareSPI SPI1;
extern uint8_t  reserved_command;
extern uint8_t  ready;
extern int      activated_interface;

/* Defined in lan.cpp */
void init_LAN_10BASET_1S();

/* --------------------------------------------------------------------------
   Initialize UART0 as the debug serial port (routed to the picoprobe).
   Called right after board_detect() so printf is available immediately.
   The TX pin depends on the board revision (GPIO0 on PCB6019, GPIO44 on
   PCB6049).
   -------------------------------------------------------------------------- */
void init_debug_uart() {
    stdio_uart_init_full(uart0, 115200, (int)board_uart0_tx_pin(), PIN_UART0_RX);
    sleep_ms(1);
}

/* --------------------------------------------------------------------------
   Report the flash chip's JEDEC ID and the size it encodes, next to the
   compile-time limit the bootloader enforces (PICO_FLASH_SIZE_BYTES).
   Informational only: the limit stays fixed. The capacity byte is log2 of the
   size in bytes (0x15 = 2 MB). Safe here because the bootloader runs from RAM
   (flash_do_cmd briefly suspends XIP).
   -------------------------------------------------------------------------- */
uint8_t g_flash_jedec[3];   /* kept for the ID command (unit_id.cpp) */

void print_flash_info() {
    uint8_t tx[4] = {0x9F, 0, 0, 0};
    uint8_t rx[4] = {0};
    flash_do_cmd(tx, rx, sizeof(tx));
    g_flash_jedec[0] = rx[1];
    g_flash_jedec[1] = rx[2];
    g_flash_jedec[2] = rx[3];

    uint8_t const cap = rx[3];
    uint32_t const limit = (uint32_t)PICO_FLASH_SIZE_BYTES;
    if (cap >= 0x10 && cap <= 0x20) {
        uint32_t const detected = 1u << cap;
        printf("[ INFO  ] Flash: JEDEC %02X %02X %02X -> %lu KB, limit %lu KB\n",
               rx[1], rx[2], cap, (unsigned long)(detected / 1024), (unsigned long)(limit / 1024));
        if (detected != limit)
            printf("[ WARN  ] Flash size mismatch: chip reports %lu KB, bootloader limit is %lu KB\n",
                   (unsigned long)(detected / 1024), (unsigned long)(limit / 1024));
    } else {
        printf("[ WARN  ] Flash: JEDEC %02X %02X %02X, size not recognised, limit %lu KB\n",
               rx[1], rx[2], cap, (unsigned long)(limit / 1024));
    }
}

/* --------------------------------------------------------------------------
   Initialize I2C1 used for the port FRAM, RTC, and camera (all on I2C1).
   Pins are pulled up internally; external pull-ups also present on the PCB.
   -------------------------------------------------------------------------- */
void init_wire1() {
    i2c_init(i2c1, 100000);
    gpio_set_function(PIN_I2C1_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_I2C1_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(PIN_I2C1_SDA);
    gpio_pull_up(PIN_I2C1_SCL);
}

/* --------------------------------------------------------------------------
   Configure SPI1 pin assignments for the LAN8650 10BASE-T1S PHY.
   TC6_Io::begin() calls SPI1.begin() internally and handles CS / RESET;
   this function only stores the pin mapping before that call is made.
   -------------------------------------------------------------------------- */
void init_LAN_SPI() {
    SPI1.setRX(PIN_LAN_MISO);
    SPI1.setSCK(PIN_LAN_SCLK);
    SPI1.setTX(PIN_LAN_MOSI);
}

/* --------------------------------------------------------------------------
   Configure the GPIO lines that connect the CP to the Experiment Processor.
   On entry the EP is held in reset with power off — the bootloader never
   applies EP power unless explicitly commanded (UF2, UART boot, or self-test).
   -------------------------------------------------------------------------- */
void init_pins_to_experiment() {
    gpio_init(PIN_EXP_PWR_EN);
    gpio_set_dir(PIN_EXP_PWR_EN, GPIO_OUT);
    gpio_put(PIN_EXP_PWR_EN, false);   /* EP power off */

    gpio_init(PIN_EXP_RESET);
    gpio_set_dir(PIN_EXP_RESET, GPIO_OUT);
    gpio_put(PIN_EXP_RESET, false);    /* EP held in reset */

    gpio_init(PIN_EXP_UF2_BOOT);
    gpio_set_dir(PIN_EXP_UF2_BOOT, GPIO_IN); /* float — EP has internal pull-up */
}

/* --------------------------------------------------------------------------
   Top-level hardware initialisation called once on bootloader entry.
   Order matters: I2C1 must be up before init_LAN_10BASET_1S() reads the
   network configuration from the FRAM.
   -------------------------------------------------------------------------- */
void Init() {
    sleep_ms(100);
    printf("[ INFO  ] delay\n");

    init_wire1();
    printf("[ INFO  ] I2C\n");

    init_LAN_SPI();
    printf("[ INFO  ] SPI\n");

    init_LAN_10BASET_1S();
    printf("[ INFO  ] LAN8650, 10BASET-1S\n");

    init_pins_to_experiment();
    printf("[ INFO  ] Init Done (I2C, SPI, LAN8650, 10BASET-1S, EXP IO)\n");
}

/* --------------------------------------------------------------------------
   Shut down all peripherals and return GPIO pins to floating inputs before
   jumping to the application.

   The application re-initialises every peripheral it needs, so leaving any
   peripheral running could interfere with its startup sequence. The bootloader
   state variables are also reset so if the application somehow returns here
   the bootloader starts cleanly.
   -------------------------------------------------------------------------- */
void Deinit() {
    printf("[ INFO  ] Deinitializing. Prepare to run application...\n");
    sleep_ms(100);

    /* 1. Stop the heartbeat (GPIO15 back to an input) and disable the PHY IRQ */
    heartbeat_stop();
    gpio_set_irq_enabled(PIN_LAN_IRQ, GPIO_IRQ_EDGE_FALL, false);

    /* 2. Shut down peripheral hardware */
    spi_deinit(spi1);
    i2c_deinit(i2c1);
    uart_deinit(uart0);

    /* 3. Return all peripheral pins to floating inputs */
    gpio_init(board_uart0_tx_pin());   /* never GPIO0 on PCB6049 (PSRAM CS) */
    gpio_init(PIN_UART0_RX);
    gpio_init(PIN_I2C1_SDA);
    gpio_init(PIN_I2C1_SCL);
    gpio_init(PIN_LAN_MISO);
    gpio_init(PIN_LAN_MOSI);
    gpio_init(PIN_LAN_SCLK);
    gpio_init(PIN_LAN_CS);
    gpio_init(PIN_LAN_RESET);
    gpio_init(PIN_LAN_IRQ);
    gpio_init(PIN_EXP_PWR_EN);
    gpio_init(PIN_EXP_RESET);
    gpio_init(PIN_EXP_UF2_BOOT);

    /* 4. Reset bootloader state */
    reserved_command    = NO_COMMAND;
    ready               = 1;
    activated_interface = NO_INTERFACE;
}
