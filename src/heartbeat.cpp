#include "heartbeat.h"
#include "definitions.h"
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"

/* clk_sys / 255 = 588 kHz at 150 MHz. Phase-correct counts up and down, so
   period = 2 * TOP / rate: 200 ms -> TOP 58 823, inside 16 bits. */
#define HB_CLKDIV 255u

static bool     s_running = false;
static uint16_t s_idle_ms = HEARTBEAT_IDLE_MS;
static bool     s_fatal = false;
static uint64_t s_busy_until_us = 0;
static uint16_t s_period_ms = 0;

static void apply(uint16_t ms) {
    if (!s_running || ms == s_period_ms)
        return;
    uint slice = pwm_gpio_to_slice_num(PIN_NETBOOT_HEARTBEAT);
    uint32_t top = (uint32_t)((uint64_t)clock_get_hz(clk_sys) / HB_CLKDIV * ms / 2000u);
    if (top > 0xFFFFu)
        top = 0xFFFFu;
    /* TOP and level are double-buffered: the change lands at the end of a
       period, so every period on the pin is a whole one. */
    pwm_set_wrap(slice, (uint16_t)top);
    pwm_set_gpio_level(PIN_NETBOOT_HEARTBEAT, (uint16_t)(top / 2));
    s_period_ms = ms;
}

static void update() {
    if (s_fatal)
        apply(HEARTBEAT_FATAL_MS);
    else if (time_us_64() < s_busy_until_us)
        apply(HEARTBEAT_BUSY_MS);
    else
        apply(s_idle_ms);
}

void heartbeat_start() {
    uint slice = pwm_gpio_to_slice_num(PIN_NETBOOT_HEARTBEAT);
    pwm_config cfg = pwm_get_default_config();
    pwm_config_set_phase_correct(&cfg, true);
    pwm_config_set_clkdiv_int(&cfg, HB_CLKDIV);
    pwm_init(slice, &cfg, false);
    s_running = true;
    s_period_ms = 0;
    update();
    pwm_set_enabled(slice, true);
    gpio_set_function(PIN_NETBOOT_HEARTBEAT, GPIO_FUNC_PWM);
}

void heartbeat_stop() {
    pwm_set_enabled(pwm_gpio_to_slice_num(PIN_NETBOOT_HEARTBEAT), false);
    gpio_init(PIN_NETBOOT_HEARTBEAT);          /* SIO input; pull-up from main() kept */
    s_running = false;
}

void heartbeat_set_idle(uint16_t ms) { s_idle_ms = ms; update(); }

void heartbeat_busy(uint32_t hold_ms) {
    s_busy_until_us = time_us_64() + (uint64_t)hold_ms * 1000u;
    update();
}

void heartbeat_fatal() { s_fatal = true; update(); }

void heartbeat_poll() { update(); }
