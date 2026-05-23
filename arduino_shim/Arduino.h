#pragma once

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "pico/time.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>

#define HIGH            1
#define LOW             0

#define INPUT           0
#define OUTPUT          1
#define INPUT_PULLUP    2
#define INPUT_PULLDOWN  3

static inline uint32_t millis() {
    return to_ms_since_boot(get_absolute_time());
}

static inline void delay(uint32_t ms) {
    sleep_ms(ms);
}

static inline void pinMode(uint pin, int mode) {
    gpio_init(pin);
    switch (mode) {
        case OUTPUT:
            gpio_set_dir(pin, GPIO_OUT);
            break;
        case INPUT_PULLUP:
            gpio_set_dir(pin, GPIO_IN);
            gpio_pull_up(pin);
            break;
        case INPUT_PULLDOWN:
            gpio_set_dir(pin, GPIO_IN);
            gpio_pull_down(pin);
            break;
        default:
            gpio_set_dir(pin, GPIO_IN);
            break;
    }
}

static inline void digitalWrite(uint pin, int value) {
    gpio_put(pin, (bool)value);
}

static inline int digitalRead(uint pin) {
    return gpio_get(pin) ? HIGH : LOW;
}
