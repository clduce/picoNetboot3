#pragma once
#include <stdint.h>

/* --------------------------------------------------------------------------
   MicroLab board revision detection.

   GPIO7 is unconnected on PCB6019 and tied to GND on PCB6049. With the
   internal pull-up enabled it reads high on PCB6019 and low on PCB6049.

   Differences handled by the bootloader:
     PCB6019: debug UART0 TX on GPIO0.
     PCB6049: debug UART0 TX on GPIO44; GPIO0 is the PSRAM chip select
              (QMI XIP_CS1); BMP585 pressure sensor on I2C1.
   UART0 RX stays on GPIO1 on both boards.

   board_detect() must be the first thing main() calls: on PCB6049 GPIO0
   must never be driven as UART TX.
   -------------------------------------------------------------------------- */

enum board_rev_t : uint8_t {
    BOARD_PCB6019 = 0,
    BOARD_PCB6049 = 1,
};

board_rev_t board_detect();      /* read GPIO7 once; result cached */
board_rev_t board_rev();         /* cached result */
const char *board_name();        /* "PCB6019" / "PCB6049" */
uint16_t    board_pcb_number();  /* 6019 / 6049 (sent in the VERSION reply) */
uint32_t    board_uart0_tx_pin();
