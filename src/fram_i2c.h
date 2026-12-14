#pragma once

#include "hardware/i2c.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* --------------------------------------------------------------------------
   Minimal I2C driver for the Fujitsu MB85RC series FRAM (Ferroelectric RAM).

   The FRAM appears as a single I2C device but uses a two-address scheme:
     base address (page=false): data memory access (8-bit address space)
     base address | 1 (page=true): reserved/ID page (not used by this driver)

   All multi-byte values are stored big-endian (MSB first) to match the
   original Arduino port.  Reads use a repeated-start (no stop between
   address write and data read) as required by the MB85RC datasheet.
   -------------------------------------------------------------------------- */
class FRAM_I2C {
public:
    /* Construct with the I2C peripheral and the 7-bit base I2C address. */
    FRAM_I2C(i2c_inst_t *i2c, uint8_t baseAddr);

    /* Read len bytes starting at address. Returns false on NACK or timeout,
       so callers can fall back to defaults instead of using garbage. */
    bool     readBytes(uint8_t address, uint8_t *buf, size_t len, bool page = false);

    /* Read/write a single byte at the given FRAM address.
       The readUInt* calls return 0 if the read fails. */
    uint8_t  readUInt8 (uint8_t address, bool page = false);
    bool     writeUInt8(uint8_t address, uint8_t  value, bool page = false);

    /* Read/write a 16-bit big-endian value. */
    uint16_t readUInt16 (uint8_t address, bool page = false);
    bool     writeUInt16(uint8_t address, uint16_t value, bool page = false);

    /* Read/write a 32-bit big-endian value. */
    uint32_t readUInt32 (uint8_t address, bool page = false);
    bool     writeUInt32(uint8_t address, uint32_t value, bool page = false);

private:
    i2c_inst_t *_i2c;
    uint8_t     _baseAddr;

    /* Return the I2C device address for the given page select.
       page=false → base address (data memory)
       page=true  → base address | 1 (ID/reserved page) */
    uint8_t pageAddr(bool page) const { return _baseAddr | (page ? 1u : 0u); }
};
