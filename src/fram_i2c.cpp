#include "fram_i2c.h"

FRAM_I2C::FRAM_I2C(i2c_inst_t *i2c, uint8_t baseAddr)
    : _i2c(i2c), _baseAddr(baseAddr) {}

uint8_t FRAM_I2C::readUInt8(uint8_t address, bool page) {
    uint8_t dev = pageAddr(page);
    i2c_write_blocking(_i2c, dev, &address, 1, true);   // keep bus (repeated start)
    uint8_t val = 0;
    i2c_read_blocking(_i2c, dev, &val, 1, false);
    return val;
}

bool FRAM_I2C::writeUInt8(uint8_t address, uint8_t value, bool page) {
    uint8_t buf[2] = {address, value};
    return i2c_write_blocking(_i2c, pageAddr(page), buf, 2, false) == 2;
}

uint16_t FRAM_I2C::readUInt16(uint8_t address, bool page) {
    uint8_t dev = pageAddr(page);
    i2c_write_blocking(_i2c, dev, &address, 1, true);
    uint8_t buf[2] = {0, 0};
    i2c_read_blocking(_i2c, dev, buf, 2, false);
    return (uint16_t)((buf[0] << 8) | buf[1]);   // big-endian (matching original)
}

bool FRAM_I2C::writeUInt16(uint8_t address, uint16_t value, bool page) {
    uint8_t buf[3] = {address, (uint8_t)(value >> 8), (uint8_t)(value & 0xFF)};
    return i2c_write_blocking(_i2c, pageAddr(page), buf, 3, false) == 3;
}

uint32_t FRAM_I2C::readUInt32(uint8_t address, bool page) {
    uint8_t dev = pageAddr(page);
    i2c_write_blocking(_i2c, dev, &address, 1, true);
    uint8_t buf[4] = {0, 0, 0, 0};
    i2c_read_blocking(_i2c, dev, buf, 4, false);
    return ((uint32_t)buf[0] << 24) | ((uint32_t)buf[1] << 16) |
           ((uint32_t)buf[2] <<  8) |  (uint32_t)buf[3];
}

bool FRAM_I2C::writeUInt32(uint8_t address, uint32_t value, bool page) {
    uint8_t buf[5] = {
        address,
        (uint8_t)(value >> 24),
        (uint8_t)(value >> 16),
        (uint8_t)(value >>  8),
        (uint8_t)(value & 0xFF)
    };
    return i2c_write_blocking(_i2c, pageAddr(page), buf, 5, false) == 5;
}
