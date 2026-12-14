#include "fram_i2c.h"
#include "definitions.h"

/* --------------------------------------------------------------------------
   Internal helper: write the FRAM register address, then read len bytes.
   Uses a repeated-start (nostop=true on the write) so the bus is not
   released between the address phase and the read phase, as required by
   the MB85RC datasheet.

   Uses the timeout versions of the SDK calls: the blocking versions hang
   forever if the bus is dead (seen on boards with damaged I2C pads).
   Returns true only if both phases transferred every byte.
   -------------------------------------------------------------------------- */
static bool fram_read(i2c_inst_t *i2c, uint8_t dev, uint8_t address,
                      uint8_t *buf, size_t len) {
    if (i2c_write_timeout_us(i2c, dev, &address, 1, true, I2C_TIMEOUT_US) != 1)
        return false;
    return i2c_read_timeout_us(i2c, dev, buf, len, false, I2C_TIMEOUT_US) == (int)len;
}

static bool fram_write(i2c_inst_t *i2c, uint8_t dev, const uint8_t *buf, size_t len) {
    return i2c_write_timeout_us(i2c, dev, buf, len, false, I2C_TIMEOUT_US) == (int)len;
}

/* -------------------------------------------------------------------------- */

FRAM_I2C::FRAM_I2C(i2c_inst_t *i2c, uint8_t baseAddr)
    : _i2c(i2c), _baseAddr(baseAddr) {}

/* Read len bytes starting at address. Returns false on NACK or timeout. */
bool FRAM_I2C::readBytes(uint8_t address, uint8_t *buf, size_t len, bool page) {
    return fram_read(_i2c, pageAddr(page), address, buf, len);
}

/* Read a single byte from the given FRAM address (0 on failure). */
uint8_t FRAM_I2C::readUInt8(uint8_t address, bool page) {
    uint8_t val = 0;
    fram_read(_i2c, pageAddr(page), address, &val, 1);
    return val;
}

/* Write a single byte to the given FRAM address.
   Returns true if the I2C transaction was acknowledged. */
bool FRAM_I2C::writeUInt8(uint8_t address, uint8_t value, bool page) {
    uint8_t buf[2] = {address, value};
    return fram_write(_i2c, pageAddr(page), buf, 2);
}

/* Read a 16-bit big-endian value (MSB at address, LSB at address+1). */
uint16_t FRAM_I2C::readUInt16(uint8_t address, bool page) {
    uint8_t buf[2] = {0, 0};
    fram_read(_i2c, pageAddr(page), address, buf, 2);
    return (uint16_t)((buf[0] << 8) | buf[1]);
}

/* Write a 16-bit big-endian value. */
bool FRAM_I2C::writeUInt16(uint8_t address, uint16_t value, bool page) {
    uint8_t buf[3] = {address, (uint8_t)(value >> 8), (uint8_t)(value & 0xFF)};
    return fram_write(_i2c, pageAddr(page), buf, 3);
}

/* Read a 32-bit big-endian value (MSB at address, LSB at address+3). */
uint32_t FRAM_I2C::readUInt32(uint8_t address, bool page) {
    uint8_t buf[4] = {0, 0, 0, 0};
    fram_read(_i2c, pageAddr(page), address, buf, 4);
    return ((uint32_t)buf[0] << 24) | ((uint32_t)buf[1] << 16) |
           ((uint32_t)buf[2] <<  8) |  (uint32_t)buf[3];
}

/* Write a 32-bit big-endian value. */
bool FRAM_I2C::writeUInt32(uint8_t address, uint32_t value, bool page) {
    uint8_t buf[5] = {
        address,
        (uint8_t)(value >> 24),
        (uint8_t)(value >> 16),
        (uint8_t)(value >>  8),
        (uint8_t)(value & 0xFF)
    };
    return fram_write(_i2c, pageAddr(page), buf, 5);
}
