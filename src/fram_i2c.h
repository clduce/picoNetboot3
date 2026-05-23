#pragma once

#include "hardware/i2c.h"
#include <stdint.h>
#include <stdbool.h>

class FRAM_I2C {
public:
    FRAM_I2C(i2c_inst_t *i2c, uint8_t baseAddr);

    uint8_t  readUInt8 (uint8_t address, bool page = false);
    bool     writeUInt8(uint8_t address, uint8_t  value, bool page = false);

    uint16_t readUInt16 (uint8_t address, bool page = false);
    bool     writeUInt16(uint8_t address, uint16_t value, bool page = false);

    uint32_t readUInt32 (uint8_t address, bool page = false);
    bool     writeUInt32(uint8_t address, uint32_t value, bool page = false);

private:
    i2c_inst_t *_i2c;
    uint8_t     _baseAddr;

    uint8_t pageAddr(bool page) const { return _baseAddr | (page ? 1u : 0u); }
};
