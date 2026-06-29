#pragma once
#include <stdint.h>

#define SELFTEST_COUNT 12

void        selftest_log_reset();
const char *selftest_get_log(int *len);

bool    selftest_camera_detect();
bool    selftest_camera_io();
bool    selftest_camera_data_bus();
bool    selftest_rtc_detect();
bool    selftest_rtc_info();
bool    selftest_adc_detect();
bool    selftest_adc_ep_current();
bool    selftest_adc_cp_current();
bool    selftest_adc_alert();
bool    selftest_led_flash();
bool    selftest_experiment_comms();
bool    selftest_microsd_detect();

uint8_t selftest_run_all(uint8_t *results);
