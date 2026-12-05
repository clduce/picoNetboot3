#include "board.h"
#include "definitions.h"
#include "hardware/gpio.h"
#include "pico/stdlib.h"

static board_rev_t s_board = BOARD_PCB6019;

/* Read GPIO7 with the internal pull-up enabled, sampled 8 times. All 8
   samples must read low to select PCB6049, so a floating pin that picks up
   noise is still treated as PCB6019.
   The pull-up and the input buffer are disabled afterwards: on PCB6049 the
   pin is grounded (a pull-up would waste current), on PCB6019 it floats. */
board_rev_t board_detect() {
    gpio_init(PIN_BOARD_ID);
    gpio_set_dir(PIN_BOARD_ID, GPIO_IN);
    gpio_pull_up(PIN_BOARD_ID);
    busy_wait_us(100);

    int lows = 0;
    for (int i = 0; i < 8; i++) {
        if (!gpio_get(PIN_BOARD_ID))
            lows++;
        busy_wait_us(10);
    }

    gpio_disable_pulls(PIN_BOARD_ID);
    gpio_set_input_enabled(PIN_BOARD_ID, false);

    s_board = (lows == 8) ? BOARD_PCB6049 : BOARD_PCB6019;
    return s_board;
}

board_rev_t board_rev() { return s_board; }

const char *board_name() {
    return (s_board == BOARD_PCB6049) ? "PCB6049" : "PCB6019";
}

uint16_t board_pcb_number() {
    return (s_board == BOARD_PCB6049) ? 6049 : 6019;
}

uint32_t board_uart0_tx_pin() {
    return (s_board == BOARD_PCB6049) ? PIN_UART0_TX_PCB6049 : PIN_UART0_TX_PCB6019;
}
