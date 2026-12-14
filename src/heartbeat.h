#pragma once
/* --------------------------------------------------------------------------
   NetBoot/heartbeat pin (CON1.12 -> R24 -> GPIO15).

   At power-up the port processor drives this pin low to request the
   bootloader. Once it releases the pin (NetBoot disabled) it measures the
   PERIOD between falling edges, in ms, and reports it on the dev dashboard
   (Socket.IO event port:heartbeat-period; 0xFFFF = no edges for ~2 s).
   The bootloader outputs a 50 % square wave whose period gives its state:

      50 ms  idle, network address from the port EEPROM
     100 ms  idle, on the fallback address or a temporary SET_NETWORK address
     150 ms  busy: flash program/erase or self-test (held 2 s after the last one)
     200 ms  fatal: network init failed, bootloader halted

   Periods of 250 ms and up are reserved for the application (keep them under
   ~2 s or the port processor reports signal loss).

   The wave comes from PWM hardware (phase-correct mode), so it keeps running
   while interrupts are masked for flash erase and never glitches.
   -------------------------------------------------------------------------- */
#include <stdint.h>

#define HEARTBEAT_IDLE_MS         50u
#define HEARTBEAT_ALT_ADDR_MS    100u
#define HEARTBEAT_BUSY_MS        150u
#define HEARTBEAT_FATAL_MS       200u
#define HEARTBEAT_BUSY_HOLD_MS  2000u

void heartbeat_start();                  /* start the wave (idle) on GPIO15 */
void heartbeat_stop();                   /* stop and return the pin to an input */
void heartbeat_set_idle(uint16_t ms);    /* HEARTBEAT_IDLE_MS or HEARTBEAT_ALT_ADDR_MS */
void heartbeat_busy(uint32_t hold_ms = HEARTBEAT_BUSY_HOLD_MS);
void heartbeat_fatal();
void heartbeat_poll();                   /* main loop: ends the busy state after the hold */
