#pragma once
#include <stdint.h>
#include <stdbool.h>

/* --------------------------------------------------------------------------
   PSRAM probe for PCB6049 (IS66WVS16M8FBLL, 16 MB, QSPI bus, CS = GPIO0 as
   QMI XIP_CS1). PCB6049 only: on PCB6019 GPIO0 is the debug UART TX.

   Uses QMI direct mode at a low clock and only standard SPI commands:
     0xF5 (quad)  exit QPI, in case an app left the chip in QPI mode
     0x66, 0x99   reset enable, reset
     0x9F         read ID (24 address bits, then ID bytes)
     0x38         quad write (1-4-4): command on SD0, address and data on SD0-3
     0x03         read (1-1-1): data back on SD1
   Writing in quad and reading back in single mode checks all four data
   lines plus SCK and CS without depending on read wait-cycle settings.
   The probe writes 8 bytes at PSRAM address 0; the PSRAM is not mapped
   into the address space afterwards.
   -------------------------------------------------------------------------- */

#define PSRAM_ID_LEN       8
#define PSRAM_PATTERN_LEN  8

struct psram_probe_t {
    uint8_t id[PSRAM_ID_LEN];          /* raw bytes after 0x9F + 3 address bytes */
    uint8_t wrote[PSRAM_PATTERN_LEN];  /* pattern written with 0x38 */
    uint8_t read[PSRAM_PATTERN_LEN];   /* bytes read back with 0x03 */
};

/* Run the probe. Returns true if the read-back matches the written pattern. */
bool psram_probe(psram_probe_t *r);
