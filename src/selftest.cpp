#include "selftest.h"
#include "definitions.h"
#include "board.h"
#include "psram.h"
#include "hardware/i2c.h"
#include "hardware/uart.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "unit_id.h"

/* ==========================================================================
   Log buffer — output goes to both the debug UART and a UDP-returnable buffer.
   Call selftest_log_reset() before running tests, selftest_get_log() after.
   ========================================================================== */
static char s_log_buf[2048];
static int  s_log_len;

/* Clear the log buffer. Call before selftest_run_all(). */
void selftest_log_reset(void) {
    s_log_len    = 0;
    s_log_buf[0] = '\0';
}

static void selftest_log(const char *fmt, ...) {
    va_list args;

    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);

    int remaining = (int)sizeof(s_log_buf) - s_log_len - 1;
    if (remaining > 0) {
        va_start(args, fmt);
        int written = vsnprintf(s_log_buf + s_log_len, (size_t)(remaining + 1), fmt, args);
        va_end(args);
        if (written > 0)
            s_log_len += (written < remaining) ? written : remaining;
    }
}

/* Return a pointer to the accumulated log text and its length in bytes. */
const char *selftest_get_log(int *len) {
    *len = s_log_len;
    return s_log_buf;
}

/* ==========================================================================
   Shared helpers
   ========================================================================== */

static bool i2c_probe(i2c_inst_t *i2c, uint8_t addr) {
    uint8_t rxdata;
    return i2c_read_blocking(i2c, addr, &rxdata, 1, false) >= 0;
}

/* --------------------------------------------------------------------------
   Camera power helpers
   -------------------------------------------------------------------------- */
static uint camera_xclk_slice;

static void camera_power_on() {
    gpio_init(PIN_CAMERA_PWR_EN);
    gpio_set_dir(PIN_CAMERA_PWR_EN, GPIO_OUT);
    gpio_put(PIN_CAMERA_PWR_EN, true);

    gpio_init(PIN_CAM_PWDN);
    gpio_set_dir(PIN_CAM_PWDN, GPIO_OUT);
    gpio_put(PIN_CAM_PWDN, true);

    gpio_init(PIN_CAM_RESET);
    gpio_set_dir(PIN_CAM_RESET, GPIO_OUT);
    gpio_put(PIN_CAM_RESET, false);
    sleep_ms(50);

    gpio_set_function(PIN_CAM_XCLK, GPIO_FUNC_PWM);
    camera_xclk_slice = pwm_gpio_to_slice_num(PIN_CAM_XCLK);
    uint32_t div16 = (clock_get_hz(clk_sys) << 4) / 24000000u;
    pwm_set_clkdiv_int_frac(camera_xclk_slice, div16 >> 4, div16 & 0xF);
    pwm_set_wrap(camera_xclk_slice, 1);
    pwm_set_gpio_level(PIN_CAM_XCLK, 1);
    pwm_set_enabled(camera_xclk_slice, true);
    sleep_ms(50);

    gpio_put(PIN_CAM_PWDN, false);
    sleep_ms(10);
    gpio_put(PIN_CAM_RESET, true);
    sleep_ms(100);
}

static void camera_power_off() {
    pwm_set_enabled(camera_xclk_slice, false);
    gpio_init(PIN_CAM_XCLK);
    gpio_set_dir(PIN_CAMERA_PWR_EN, GPIO_OUT);
    gpio_put(PIN_CAMERA_PWR_EN, false);
    gpio_set_dir(PIN_CAM_PWDN, GPIO_OUT);
    gpio_put(PIN_CAM_PWDN, true);
    gpio_init(PIN_CAM_RESET);
    sleep_ms(50);
}

static void cam_write_reg(uint16_t reg, uint8_t val) {
    uint8_t buf[3] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF), val };
    i2c_write_blocking(i2c1, I2C_ADDR_CAM, buf, 3, false);
}

/* ==========================================================================
   Camera test 1 — I2C detect
   ========================================================================== */
bool selftest_camera_detect() {
    camera_power_on();
    bool pass = i2c_probe(i2c1, I2C_ADDR_CAM);
    selftest_log("%s Camera I2C detect (0x%02X on I2C1)\n",
                 pass ? "[  PASS  ]" : "[**FAIL**]", I2C_ADDR_CAM);
    camera_power_off();
    return pass;
}

/* ==========================================================================
   Camera test 2 — GPIO / IO pin test
   ========================================================================== */
bool selftest_camera_io() {
    camera_power_on();
    uint8_t disable_buf[3];
    disable_buf[0] = 0x30; disable_buf[1] = 0x17; disable_buf[2] = 0x00;
    i2c_write_blocking(i2c1, I2C_ADDR_CAM, disable_buf, 3, false);
    disable_buf[0] = 0x30; disable_buf[1] = 0x18; disable_buf[2] = 0x00;
    i2c_write_blocking(i2c1, I2C_ADDR_CAM, disable_buf, 3, false);
    sleep_ms(10);

    static const uint io_pins[] = {
        PIN_CAM_D2, PIN_CAM_D3, PIN_CAM_D4, PIN_CAM_D5,
        PIN_CAM_D6, PIN_CAM_D7, PIN_CAM_D8, PIN_CAM_D9,
        PIN_CAM_HREF, PIN_CAM_PCLK, PIN_CAM_VSYNC
    };
    static const char * const io_names[] = {
        "D2", "D3", "D4", "D5", "D6", "D7", "D8", "D9",
        "HREF", "PCLK", "VSYNC"
    };
    const int n = (int)(sizeof(io_pins) / sizeof(io_pins[0]));
    bool pass = true;

    for (int i = 0; i < n; i++) {
        uint pin = io_pins[i];

        gpio_init(pin);
        gpio_set_dir(pin, GPIO_IN);
        gpio_pull_up(pin);
        sleep_us(10);
        bool hi = gpio_get(pin);

        gpio_set_drive_strength(pin, GPIO_DRIVE_STRENGTH_2MA);
        gpio_set_dir(pin, GPIO_OUT);
        gpio_put(pin, false);
        sleep_us(10);
        bool lo = !gpio_get(pin);

        gpio_init(pin);

        if (!hi || !lo) {
            pass = false;
            if (!hi)
                selftest_log("[**FAIL**] Camera IO: GPIO%u (%s) short to GND\n", pin, io_names[i]);
            if (!lo)
                selftest_log("[**FAIL**] Camera IO: GPIO%u (%s) short to VCC\n", pin, io_names[i]);
        }
    }

    camera_power_off();
    selftest_log("%s Camera IO pin test\n", pass ? "[  PASS  ]" : "[**FAIL**]");
    return pass;
}

/* ==========================================================================
   Camera test 3 — parallel data bus activity
   ========================================================================== */
bool selftest_camera_data_bus() {
    static const struct { uint16_t reg; uint8_t val; } ov5640_init[] = {
        {0x3008, 0x02}, {0x3103, 0x11}, {0x3017, 0x7F}, {0x3018, 0xFF},
        {0x302a, 0x06}, {0x302b, 0x06}, {0x4300, 0x30}, {0x501f, 0x01},
        {0x5000, 0x00}, {0x503d, 0x80}, {0x503e, 0x00},
        {0xFFFF, 0xFF}
    };

    camera_power_on();
    for (int i = 0; ov5640_init[i].reg != 0xFFFF; i++)
        cam_write_reg(ov5640_init[i].reg, ov5640_init[i].val);
    sleep_ms(10);

    for (int b = 0; b < 8; b++) {
        gpio_init(PIN_CAM_D2 + b);
        gpio_set_dir(PIN_CAM_D2 + b, GPIO_IN);
    }
    gpio_init(PIN_CAM_HREF);  gpio_set_dir(PIN_CAM_HREF,  GPIO_IN);
    gpio_init(PIN_CAM_PCLK);  gpio_set_dir(PIN_CAM_PCLK,  GPIO_IN);
    gpio_init(PIN_CAM_VSYNC); gpio_set_dir(PIN_CAM_VSYNC, GPIO_IN);

    absolute_time_t deadline = make_timeout_time_ms(2000);
    while (!gpio_get(PIN_CAM_HREF) && !time_reached(deadline));

    if (!gpio_get(PIN_CAM_HREF)) {
        selftest_log("[**FAIL**] Camera data bus: HREF timeout (no active line)\n");
        camera_power_off();
        return false;
    }

    uint8_t data[100];
    int count = 0;
    deadline = make_timeout_time_ms(2000);
    while (count < 100 && !time_reached(deadline)) {
        uint32_t hi = sio_hw->gpio_hi_in;
        if (hi & (1u << (PIN_CAM_HREF - 32)))
            data[count++] = (uint8_t)(hi & 0xFFu);
    }

    if (count < 100) {
        selftest_log("[**FAIL**] Camera data bus: only captured %d samples\n", count);
        camera_power_off();
        return false;
    }

    bool all_low = true, all_high = true;
    for (int i = 0; i < 100; i++) {
        if (data[i] != 0x00) all_low  = false;
        if (data[i] != 0xFF) all_high = false;
    }
    bool pass = !all_low && !all_high;

    if (all_low)  selftest_log("[**FAIL**] Camera data bus: stuck low (all 0x00)\n");
    if (all_high) selftest_log("[**FAIL**] Camera data bus: stuck high (all 0xFF)\n");
    selftest_log("%s Camera data bus\n", pass ? "[  PASS  ]" : "[**FAIL**]");

    camera_power_off();
    return pass;
}

/* ==========================================================================
   RTC shared helpers
   ========================================================================== */

static uint8_t bcd_to_dec(uint8_t bcd) {
    return (uint8_t)((bcd >> 4) * 10u + (bcd & 0x0Fu));
}

static uint8_t rtc_read_reg(uint8_t reg) {
    i2c_write_blocking(i2c1, I2C_ADDR_RTC, &reg, 1, true);
    uint8_t val = 0;
    i2c_read_blocking(i2c1, I2C_ADDR_RTC, &val, 1, false);
    return val;
}

static void rtc_write_reg(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = {reg, val};
    i2c_write_blocking(i2c1, I2C_ADDR_RTC, buf, 2, false);
}

static uint32_t rtc_read_stopwatch_seconds() {
    uint8_t reg = 0x00;
    i2c_write_blocking(i2c1, I2C_ADDR_RTC, &reg, 1, true);
    uint8_t data[3] = {0};
    i2c_read_blocking(i2c1, I2C_ADDR_RTC, data, 3, false);
    uint8_t secs = bcd_to_dec(data[1] & 0x7Fu);
    uint8_t mins = bcd_to_dec(data[2] & 0x7Fu);
    return (uint32_t)mins * 60u + secs;
}

/* ==========================================================================
   RTC — detect PCF85263A on I2C1.
   ========================================================================== */
bool selftest_rtc_detect() {
    bool pass = i2c_probe(i2c1, I2C_ADDR_RTC);
    selftest_log("%s RTC detect (0x%02X on I2C1)\n",
                 pass ? "[  PASS  ]" : "[**FAIL**]", I2C_ADDR_RTC);
    return pass;
}

/* ==========================================================================
   RTC — status report (informational only, always returns true).

   Reports the elapsed stopwatch time and the state of the OS (Oscillator Stop)
   flag, then clears the OS flag so the next power cycle can detect a fresh
   oscillator stop.

   The OS flag is latching: once set it stays set until explicitly cleared,
   even after the oscillator restarts.  Clearing it here means the flag will
   only be set on the next run if the oscillator actually stopped since the
   last self-test — i.e. the board was power-cycled without a battery.
   ========================================================================== */
bool selftest_rtc_info() {
    uint8_t sec_reg = rtc_read_reg(0x01);
    bool    os_flag = (sec_reg & 0x80u) != 0;
    uint32_t elapsed = rtc_read_stopwatch_seconds();

    if (os_flag) {
        selftest_log("[  INFO  ] RTC: oscillator stop flag SET (oscillator was stopped since last test)\n");
        /* Clear the flag so the next power cycle can set it fresh if needed */
        rtc_write_reg(0x01, sec_reg & 0x7Fu);
    }

    selftest_log("[  INFO  ] RTC: elapsed=%lu s\n", (unsigned long)elapsed);
    return true;
}

/* ==========================================================================
   ADS1015 shared helpers
   ========================================================================== */

static void adc_i2c_init() {
    i2c_init(i2c0, 100000);
    gpio_set_function(PIN_I2C0_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_I2C0_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(PIN_I2C0_SDA);
    gpio_pull_up(PIN_I2C0_SCL);
    sleep_ms(5);
}

static void adc_i2c_deinit() {
    i2c_deinit(i2c0);
    gpio_init(PIN_I2C0_SDA);
    gpio_init(PIN_I2C0_SCL);
}

static int16_t ads1015_read(uint8_t channel) {
    uint8_t mux    = (uint8_t)(0x04u | (channel & 0x03u));
    uint8_t cfg[3] = {
        0x01u,
        (uint8_t)(0x80u | (mux << 4) | 0x03u),
        0x83u
    };
    i2c_write_blocking(i2c0, I2C_ADDR_ADS1015, cfg, 3, false);
    sleep_ms(2);

    uint8_t ptr = 0x00u;
    i2c_write_blocking(i2c0, I2C_ADDR_ADS1015, &ptr, 1, true);
    uint8_t data[2] = {0, 0};
    i2c_read_blocking(i2c0, I2C_ADDR_ADS1015, data, 2, false);
    return (int16_t)(((uint16_t)data[0] << 8) | data[1]) >> 4;
}

/* Format a current count as "NNN.NmA" into buf (must be >= 12 bytes). */
static void fmt_current(char *buf, int16_t count) {
    int32_t tenths = (int32_t)count * 2;
    snprintf(buf, 12, "%ld.%ldmA", (long)(tenths / 10), (long)(tenths % 10));
}

/* ==========================================================================
   ADC — detect ADS1015 on I2C0.
   ========================================================================== */
bool selftest_adc_detect() {
    adc_i2c_init();
    bool pass = i2c_probe(i2c0, I2C_ADDR_ADS1015);
    adc_i2c_deinit();
    selftest_log("%s ADC I2C detect (0x%02X on I2C0)\n",
                 pass ? "[  PASS  ]" : "[**FAIL**]", I2C_ADDR_ADS1015);
    return pass;
}

/* ==========================================================================
   ADC — EP current (AIN2) and 3.3 V rail voltage (AIN0).
   AIN0 measures the EP 3.3 V rail (÷2 divider): actual_mV = count × 4.
   EP current: count / 5 mA (0.5 Ω shunt, 20 V/V amp).
   ========================================================================== */
bool selftest_adc_ep_current() {
    adc_i2c_init();

    int16_t count_ep_off = ads1015_read(2);

    gpio_put(PIN_EXP_PWR_EN, true);
    gpio_put(PIN_EXP_RESET,  true);
    sleep_ms(300);

    int16_t count_ep_on = ads1015_read(2);
    int16_t count_vcc   = ads1015_read(0);

    gpio_put(PIN_EXP_PWR_EN, false);
    gpio_put(PIN_EXP_RESET,  false);

    adc_i2c_deinit();

    char off_str[12], on_str[12];
    fmt_current(off_str, count_ep_off);
    fmt_current(on_str,  count_ep_on);
    selftest_log("[  INFO  ] ADC EP: off=%s  on=%s  3V3=%ldmV\n",
                 off_str, on_str, (long)((int32_t)count_vcc * 4));
    return true;
}

/* ==========================================================================
   ADC — CP current baseline (AIN1).
   ========================================================================== */
bool selftest_adc_cp_current() {
    adc_i2c_init();
    int16_t count = ads1015_read(1);
    adc_i2c_deinit();

    char curr_str[12];
    fmt_current(curr_str, count);
    selftest_log("[  INFO  ] ADC CP current: %s\n", curr_str);
    return true;
}

/* ==========================================================================
   ADC — ALERT/RDY pin connectivity (GPIO 6).
   Conversion-ready mode: Lo_thresh=0x0000, Hi_thresh=0x8000.
   ALERT/RDY pulses low after each conversion (open-drain, active low).
   ========================================================================== */
bool selftest_adc_alert() {
    adc_i2c_init();

    uint8_t lo[3] = {0x02, 0x00, 0x00};
    uint8_t hi[3] = {0x03, 0x80, 0x00};
    i2c_write_blocking(i2c0, I2C_ADDR_ADS1015, lo, 3, false);
    i2c_write_blocking(i2c0, I2C_ADDR_ADS1015, hi, 3, false);

    gpio_init(PIN_ADC_ALERT);
    gpio_set_dir(PIN_ADC_ALERT, GPIO_IN);
    gpio_pull_up(PIN_ADC_ALERT);
    sleep_us(10);

    uint8_t cfg[3] = {0x01u, 0xC3u, 0x80u};
    i2c_write_blocking(i2c0, I2C_ADDR_ADS1015, cfg, 3, false);

    absolute_time_t deadline = make_timeout_time_ms(10);
    while (gpio_get(PIN_ADC_ALERT) && !time_reached(deadline));
    bool pass = !gpio_get(PIN_ADC_ALERT);

    uint8_t ptr = 0x00u;
    uint8_t data[2];
    i2c_write_blocking(i2c0, I2C_ADDR_ADS1015, &ptr, 1, true);
    i2c_read_blocking(i2c0, I2C_ADDR_ADS1015, data, 2, false);

    uint8_t lo_rst[3] = {0x02, 0x80, 0x00};
    uint8_t hi_rst[3] = {0x03, 0x7F, 0xF0};
    i2c_write_blocking(i2c0, I2C_ADDR_ADS1015, lo_rst, 3, false);
    i2c_write_blocking(i2c0, I2C_ADDR_ADS1015, hi_rst, 3, false);

    gpio_init(PIN_ADC_ALERT);
    adc_i2c_deinit();

    selftest_log("%s ADC alert pin (GPIO%d)\n",
                 pass ? "[  PASS  ]" : "[**FAIL**]", PIN_ADC_ALERT);
    return pass;
}

/* ==========================================================================
   LED flash — 5 flashes over 2 seconds, visual confirmation.
   ========================================================================== */
bool selftest_led_flash() {
    gpio_init(PIN_CAMERA_FLASH);
    gpio_set_dir(PIN_CAMERA_FLASH, GPIO_OUT);

    for (int i = 0; i < 5; i++) {
        gpio_put(PIN_CAMERA_FLASH, true);
        sleep_ms(200);
        gpio_put(PIN_CAMERA_FLASH, false);
        sleep_ms(200);
    }

    gpio_init(PIN_CAMERA_FLASH);
    selftest_log("[  INFO  ] LED flash: 5 flashes complete\n");
    return true;
}

/* ==========================================================================
   Experiment processor comms
   ========================================================================== */
bool selftest_experiment_comms() {
    uart_init(uart1, 500000);
    gpio_set_function(PIN_UART1_TX, GPIO_FUNC_UART);
    gpio_set_function(PIN_UART1_RX, GPIO_FUNC_UART);

    gpio_init(PIN_EXP_UART_BOOT);
    gpio_set_dir(PIN_EXP_UART_BOOT, GPIO_OUT);
    gpio_put(PIN_EXP_UART_BOOT, false);

    gpio_put(PIN_EXP_RESET, false);
    gpio_put(PIN_EXP_PWR_EN, true);
    sleep_ms(50);
    gpio_put(PIN_EXP_RESET, true);
    sleep_ms(200);

    const uint8_t activate = ACTIVATE_COMMAND;
    uart_write_blocking(uart1, &activate, 1);

    const uint8_t expected[4] = {0x70, 0x62, 0x74, 0x33};
    uint8_t buf[8] = {0};
    int idx = 0;
    absolute_time_t deadline = make_timeout_time_ms(500);
    while (idx < (int)sizeof(buf) && !time_reached(deadline)) {
        if (uart_is_readable(uart1))
            uart_read_blocking(uart1, &buf[idx++], 1);
    }

    bool pass = false;
    for (int i = 0; i <= idx - 4; i++) {
        if (memcmp(&buf[i], expected, 4) == 0) { pass = true; break; }
    }

    selftest_log("%s Experiment comms (ExpPicoBoot)\n", pass ? "[  PASS  ]" : "[**FAIL**]");

    gpio_put(PIN_EXP_PWR_EN, false);
    gpio_put(PIN_EXP_RESET, false);
    gpio_init(PIN_EXP_UART_BOOT);
    uart_deinit(uart1);
    gpio_init(PIN_UART1_TX);
    gpio_init(PIN_UART1_RX);

    return pass;
}

/* ==========================================================================
   MicroSD — bit-bang SPI CMD0 + GPIO pull test on D1/D2.
   ========================================================================== */
static void sd_clk(int n) {
    for (int i = 0; i < n; i++) {
        gpio_put(PIN_uSD_CLK, 1); sleep_us(1);
        gpio_put(PIN_uSD_CLK, 0); sleep_us(1);
    }
}

static void sd_send_byte(uint8_t b) {
    for (int i = 7; i >= 0; i--) {
        gpio_put(PIN_uSD_CMD, (b >> i) & 1);
        gpio_put(PIN_uSD_CLK, 1); sleep_us(1);
        gpio_put(PIN_uSD_CLK, 0); sleep_us(1);
    }
}

static uint8_t sd_recv_byte() {
    uint8_t b = 0;
    for (int i = 7; i >= 0; i--) {
        gpio_put(PIN_uSD_CLK, 1); sleep_us(1);
        b |= (uint8_t)(gpio_get(PIN_uSD_D0) << i);
        gpio_put(PIN_uSD_CLK, 0); sleep_us(1);
    }
    return b;
}

bool selftest_microsd_detect() {
    gpio_init(PIN_uSD_PWR_EN);
    gpio_set_dir(PIN_uSD_PWR_EN, GPIO_OUT);
    gpio_put(PIN_uSD_PWR_EN, true);
    sleep_ms(250);

    gpio_init(PIN_uSD_CLK); gpio_set_dir(PIN_uSD_CLK, GPIO_OUT); gpio_put(PIN_uSD_CLK, 0);
    gpio_init(PIN_uSD_CMD); gpio_set_dir(PIN_uSD_CMD, GPIO_OUT); gpio_put(PIN_uSD_CMD, 1);
    gpio_init(PIN_uSD_D0);  gpio_set_dir(PIN_uSD_D0,  GPIO_IN);  gpio_pull_up(PIN_uSD_D0);
    gpio_init(PIN_uSD_D3);  gpio_set_dir(PIN_uSD_D3,  GPIO_OUT); gpio_put(PIN_uSD_D3, 1);

    sd_clk(80);

    gpio_put(PIN_uSD_D3, 0);
    sleep_us(10);
    sd_send_byte(0xFF);
    sd_send_byte(0x40);
    sd_send_byte(0x00);
    sd_send_byte(0x00);
    sd_send_byte(0x00);
    sd_send_byte(0x00);
    sd_send_byte(0x95);

    bool cmd0_pass = false;
    for (int i = 0; i < 8; i++) {
        uint8_t r = sd_recv_byte();
        if (r != 0xFF) { cmd0_pass = (r == 0x01); break; }
    }

    gpio_put(PIN_uSD_D3, 1);

    bool d1_pass = false, d2_pass = false;
    const uint pins[]  = {PIN_uSD_D1, PIN_uSD_D2};
    bool *results[]    = {&d1_pass,   &d2_pass};
    for (int p = 0; p < 2; p++) {
        gpio_init(pins[p]);
        gpio_set_dir(pins[p], GPIO_IN);
        gpio_pull_up(pins[p]);   sleep_us(10);
        bool hi = gpio_get(pins[p]);
        gpio_pull_down(pins[p]); sleep_us(10);
        bool lo = !gpio_get(pins[p]);
        gpio_disable_pulls(pins[p]);
        *results[p] = hi && lo;
    }

    gpio_put(PIN_uSD_PWR_EN, false);
    gpio_init(PIN_uSD_CLK); gpio_init(PIN_uSD_CMD); gpio_init(PIN_uSD_D0);
    gpio_init(PIN_uSD_D1);  gpio_init(PIN_uSD_D2);  gpio_init(PIN_uSD_D3);
    gpio_init(PIN_uSD_PWR_EN);

    bool pass = cmd0_pass && d1_pass && d2_pass;
    selftest_log("%s MicroSD (CMD0:%s D1:%s D2:%s)\n",
                 pass      ? "[  PASS  ]" : "[**FAIL**]",
                 cmd0_pass ? "pass"   : "fail",
                 d1_pass   ? "pass"   : "fail",
                 d2_pass   ? "pass"   : "fail");
    return pass;
}

/* ==========================================================================
   PCB6049 only — BMP585 pressure sensor on I2C1 (0x46, SDO tied to GND).

   Checks the chip ID (0x51 = BMP585), then takes one forced-mode reading
   (1x oversampling) and reports temperature and pressure. Uses the timeout
   I2C calls so a dead bus can't hang the self-test.
   ========================================================================== */
#define BMP585_REG_CHIP_ID      0x01
#define BMP585_REG_TEMP_XLSB    0x1D   /* 0x1D..0x1F temp, 0x20..0x22 press */
#define BMP585_REG_OSR_CONFIG   0x36
#define BMP585_REG_ODR_CONFIG   0x37
#define BMP585_CHIP_ID          0x51

static bool bmp585_read(uint8_t reg, uint8_t *buf, size_t len) {
    if (i2c_write_timeout_us(i2c1, I2C_ADDR_BMP585, &reg, 1, true, I2C_TIMEOUT_US) != 1)
        return false;
    return i2c_read_timeout_us(i2c1, I2C_ADDR_BMP585, buf, len, false, I2C_TIMEOUT_US) == (int)len;
}

static bool bmp585_write(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = {reg, val};
    return i2c_write_timeout_us(i2c1, I2C_ADDR_BMP585, buf, 2, false, I2C_TIMEOUT_US) == 2;
}

bool selftest_bmp585() {
    uint8_t id = 0;
    if (!bmp585_read(BMP585_REG_CHIP_ID, &id, 1)) {
        selftest_log("[**FAIL**] BMP585 detect (0x%02X on I2C1): not detected\n", I2C_ADDR_BMP585);
        return false;
    }
    if (id != BMP585_CHIP_ID) {
        selftest_log("[**FAIL**] BMP585 detect (0x%02X on I2C1): chip ID 0x%02X, expected 0x%02X\n",
                     I2C_ADDR_BMP585, id, BMP585_CHIP_ID);
        return false;
    }
    selftest_log("[  PASS  ] BMP585 detect (0x%02X on I2C1, chip ID 0x%02X)\n", I2C_ADDR_BMP585, id);

    /* Pressure enabled, 1x oversampling for both; then one forced conversion
       (pwr_mode = 2, deep standby disabled). */
    uint8_t d[6];
    bool ok = bmp585_write(BMP585_REG_OSR_CONFIG, 0x40) &&
              bmp585_write(BMP585_REG_ODR_CONFIG, 0x82);
    if (ok) {
        sleep_ms(20);
        ok = bmp585_read(BMP585_REG_TEMP_XLSB, d, sizeof(d));
    }
    if (!ok) {
        selftest_log("[**FAIL**] BMP585 reading: I2C error\n");
        return false;
    }

    /* Temperature: signed 24-bit, 1/65536 degC. Pressure: unsigned 24-bit, 1/64 Pa. */
    int32_t  t_raw = (int32_t)(((uint32_t)d[2] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[0] << 8)) >> 8;
    uint32_t p_raw = ((uint32_t)d[5] << 16) | ((uint32_t)d[4] << 8) | d[3];
    int32_t  t_c100 = (int32_t)(((int64_t)t_raw * 100) / 65536);
    uint32_t p_pa   = p_raw / 64;
    uint32_t t_abs  = (uint32_t)(t_c100 < 0 ? -t_c100 : t_c100);

    bool pass = (t_c100 > -4000 && t_c100 < 8500) && (p_pa > 30000 && p_pa < 125000);
    selftest_log("%s BMP585 reading: T=%s%lu.%02lu C  P=%lu.%02lu hPa\n",
                 pass ? "[  PASS  ]" : "[**FAIL**]",
                 t_c100 < 0 ? "-" : "", (unsigned long)(t_abs / 100), (unsigned long)(t_abs % 100),
                 (unsigned long)(p_pa / 100), (unsigned long)(p_pa % 100));
    return pass;
}

/* ==========================================================================
   PCB6049 only — PSRAM (IS66WVS16M8FBLL) on the QSPI bus, CS = GPIO0.
   See psram.h. Reports the raw ID bytes and the data-line pattern check.
   A missing chip is a FAIL.
   ========================================================================== */
bool selftest_psram() {
    psram_probe_t r;
    bool pass = psram_probe(&r);

    selftest_log("[  INFO  ] PSRAM ID: MF=0x%02X KGD=0x%02X EID=%02X %02X %02X %02X %02X %02X\n",
                 r.id[0], r.id[1], r.id[2], r.id[3], r.id[4], r.id[5], r.id[6], r.id[7]);
    if (pass) {
        selftest_log("[  PASS  ] PSRAM detect (GPIO0 CS1, quad write / read-back OK)\n");
    } else {
        selftest_log("[**FAIL**] PSRAM detect (GPIO0 CS1): wrote %02X %02X %02X %02X %02X %02X %02X %02X"
                     " read %02X %02X %02X %02X %02X %02X %02X %02X\n",
                     r.wrote[0], r.wrote[1], r.wrote[2], r.wrote[3],
                     r.wrote[4], r.wrote[5], r.wrote[6], r.wrote[7],
                     r.read[0], r.read[1], r.read[2], r.read[3],
                     r.read[4], r.read[5], r.read[6], r.read[7]);
    }
    return pass;
}

/* ==========================================================================
   Run all self-tests.
   ========================================================================== */
uint8_t selftest_run_all(uint8_t *results) {
    char unit[UNIT_ID_LEN + 1];
    unit_id_microlab(unit);
    selftest_log("[  INFO  ] Board: %s, bootloader v%d.%d.%d, MicroLab ID %s\n", board_name(),
                 PICONETBOOT3_MAJOR_VERSION, PICONETBOOT3_MINOR_VERSION, PICONETBOOT3_PATCH_VERSION, unit);
    results[0]  = selftest_camera_detect()    ? 1u : 0u;
    results[1]  = selftest_camera_io()        ? 1u : 0u;
    results[2]  = selftest_camera_data_bus()  ? 1u : 0u;
    results[3]  = selftest_rtc_detect()       ? 1u : 0u;
    results[4]  = selftest_rtc_info()         ? 1u : 0u;
    results[5]  = selftest_adc_detect()       ? 1u : 0u;
    results[6]  = selftest_adc_ep_current()   ? 1u : 0u;
    results[7]  = selftest_adc_cp_current()   ? 1u : 0u;
    results[8]  = selftest_adc_alert()        ? 1u : 0u;
    results[9]  = selftest_led_flash()        ? 1u : 0u;
    results[10] = selftest_experiment_comms() ? 1u : 0u;
    results[11] = selftest_microsd_detect()   ? 1u : 0u;
    if (board_rev() != BOARD_PCB6049)
        return SELFTEST_COUNT_PCB6019;
    results[12] = selftest_bmp585()           ? 1u : 0u;
    results[13] = selftest_psram()            ? 1u : 0u;
    return SELFTEST_COUNT;
}
