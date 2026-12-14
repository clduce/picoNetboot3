#pragma once

// Custom board definition for MicroLab coprocessor (RP2350B, QFN-80, 48 GPIOs).
// The RP2350B has GPIOs 0-47 vs the RP2350A's 0-29. Setting PICO_RP2350B here
// causes the SDK to use gpio_hi_in/gpio_hi_out for GPIOs 32-47 and sets
// NUM_BANK0_GPIOS=48, enabling pull-up/pull-down and gpio_get on those pins.

#ifndef PICO_RP2350B
#define PICO_RP2350B 1
#endif

#ifndef XOSC_MHZ
#define XOSC_MHZ 12
#endif

#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

/* RP2354A/B: 2 MB of in-package flash. Must match the real part: the bootloader
   uses this to bound PROGRAM/ERASE/READ, and flash above 2 MB aliases back to 0
   (a write at 0x200000 would land on the bootloader). */
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (2 * 1024 * 1024)
#endif

#ifndef PICO_BOOT_STAGE2_CHOOSE_W25Q080
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1
#endif
