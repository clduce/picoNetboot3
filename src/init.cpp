#include "definitions.h"
#include "SPI.h"
#include "hardware/i2c.h"
#include "hardware/spi.h"
#include "hardware/uart.h"
#include "hardware/gpio.h"
#include "pico/stdio_uart.h"
#include "pico/stdlib.h"
#include <stdio.h>

/* Globals owned by main.cpp */
extern HardwareSPI SPI1;
extern uint8_t  reserved_command;
extern uint8_t  ready;
extern int      activated_interface;

/* Defined in lan.cpp */
void init_LAN_10BASET_1S();

void init_debug_uart() {
    stdio_uart_init_full(uart0, 115200, PIN_UART0_TX, PIN_UART0_RX);
    sleep_ms(1);
}

void init_wire1() {
    i2c_init(i2c1, 100000);
    gpio_set_function(PIN_I2C1_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_I2C1_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(PIN_I2C1_SDA);
    gpio_pull_up(PIN_I2C1_SCL);
}

void init_LAN_SPI() {
    /* Store SPI1 pin assignments; TC6_Io::begin() calls SPI1.begin() and
       handles CS / RESET toggling itself. */
    SPI1.setRX(PIN_LAN_MISO);
    SPI1.setSCK(PIN_LAN_SCLK);
    SPI1.setTX(PIN_LAN_MOSI);
}

void Init() {
    sleep_ms(100);
    init_wire1();
    init_LAN_SPI();
    init_LAN_10BASET_1S();
    printf("[ INFO  ] Init Done (I2C, SPI, LAN8650, 10BASET-1S)\n");
}

void Deinit() {
    printf("[ INFO  ] Deinitializing. Prepare to run application...\n");
    sleep_ms(100);

    /* 1. Disable PHY IRQ before anything else */
    gpio_set_irq_enabled(PIN_LAN_IRQ, GPIO_IRQ_EDGE_FALL, false);

    /* 2. Shut down peripheral hardware */
    spi_deinit(spi1);
    i2c_deinit(i2c1);
    uart_deinit(uart0);

    /* 3. Return all peripheral pins to floating inputs */
    gpio_init(PIN_UART0_TX);
    gpio_init(PIN_UART0_RX);
    gpio_init(PIN_I2C1_SDA);
    gpio_init(PIN_I2C1_SCL);
    gpio_init(PIN_LAN_MISO);
    gpio_init(PIN_LAN_MOSI);
    gpio_init(PIN_LAN_SCLK);
    gpio_init(PIN_LAN_CS);
    gpio_init(PIN_LAN_RESET);
    gpio_init(PIN_LAN_IRQ);

    /* 4. Reset bootloader state */
    reserved_command    = NO_COMMAND;
    ready               = 1;
    activated_interface = NO_INTERFACE;
}
