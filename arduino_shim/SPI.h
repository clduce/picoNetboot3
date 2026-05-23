#pragma once

#include "Arduino.h"
#include "hardware/spi.h"
#include <stdint.h>
#include <stddef.h>

#define MSBFIRST    0
#define LSBFIRST    1

#define SPI_MODE0   0
#define SPI_MODE1   1
#define SPI_MODE2   2
#define SPI_MODE3   3

struct SPISettings {
    uint32_t clock;
    uint8_t  bitOrder;
    uint8_t  dataMode;

    SPISettings(uint32_t clock_, uint8_t bitOrder_, uint8_t dataMode_)
        : clock(clock_), bitOrder(bitOrder_), dataMode(dataMode_) {}
    SPISettings()
        : clock(1000000), bitOrder(MSBFIRST), dataMode(SPI_MODE0) {}
};

class HardwareSPI {
public:
    explicit HardwareSPI(spi_inst_t *spi)
        : _spi(spi), _rx_pin(-1), _tx_pin(-1), _sck_pin(-1), _started(false) {}

    void setRX(int pin)  { _rx_pin  = pin; }
    void setTX(int pin)  { _tx_pin  = pin; }
    void setSCK(int pin) { _sck_pin = pin; }
    void setCS(int)      { /* software CS managed by TC6_Io; ignored here */ }

    void begin(bool /*hwCS*/ = false) {
        if (_started) return;
        _started = true;
        spi_init(_spi, 1000000);
        if (_rx_pin  >= 0) gpio_set_function((uint)_rx_pin,  GPIO_FUNC_SPI);
        if (_tx_pin  >= 0) gpio_set_function((uint)_tx_pin,  GPIO_FUNC_SPI);
        if (_sck_pin >= 0) gpio_set_function((uint)_sck_pin, GPIO_FUNC_SPI);
    }

    void end() {
        if (!_started) return;
        spi_deinit(_spi);
        if (_rx_pin  >= 0) gpio_init((uint)_rx_pin);
        if (_tx_pin  >= 0) gpio_init((uint)_tx_pin);
        if (_sck_pin >= 0) gpio_init((uint)_sck_pin);
        _started = false;
    }

    void beginTransaction(SPISettings s) {
        spi_set_baudrate(_spi, s.clock);
        spi_cpol_t  cpol  = (s.dataMode == SPI_MODE2 || s.dataMode == SPI_MODE3)
                            ? SPI_CPOL_1 : SPI_CPOL_0;
        spi_cpha_t  cpha  = (s.dataMode == SPI_MODE1 || s.dataMode == SPI_MODE3)
                            ? SPI_CPHA_1 : SPI_CPHA_0;
        spi_order_t order = (s.bitOrder == LSBFIRST) ? SPI_LSB_FIRST : SPI_MSB_FIRST;
        spi_set_format(_spi, 8, cpol, cpha, order);
    }

    void endTransaction() { /* nothing needed */ }

    /* In-place transfer: caller must have already copied TX into buf */
    void transfer(uint8_t *buf, size_t len) {
        spi_write_read_blocking(_spi, buf, buf, len);
    }

private:
    spi_inst_t *_spi;
    int         _rx_pin, _tx_pin, _sck_pin;
    bool        _started;
};

extern HardwareSPI SPI1;
