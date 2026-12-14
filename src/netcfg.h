#pragma once
#include <stdint.h>
#include <stdbool.h>

/* --------------------------------------------------------------------------
   Network settings and the temporary-address hand-off.

   Sources, highest priority first:
     1. Hand-off block in watchdog scratch 0-3, written by SET_NETWORK_COMMAND.
        Survives GO_TO_APPCODE (a jump), SWD resets and software/watchdog
        reboots; cleared by the carrier reset (RUN pin) and power cycles
        (measured on PCB6019, 2026-12-14). The app reads the same block.
     2. Port EEPROM ("FRAM").
     3. Fallback defaults in definitions.h (192.168.0.124, node 24).

   Hand-off block layout (all uint32):
     scratch[1] = IP       a.b.c.d as (a<<24)|(b<<16)|(c<<8)|d
     scratch[2] = gateway  same encoding
     scratch[3] = node_id | (max_nodes << 8) | (prefix_len << 16) | (0xA5 << 24)
     scratch[0] = (0x4E45 << 16) | check, where check = low 16 bits of the sum of
                  the six 16-bit halves of scratch[1..3]
   Watchdog scratch 4-7 belong to the SDK / boot ROM and are not used.
   -------------------------------------------------------------------------- */

struct NetSettings {
    uint8_t ip[4], mask[4], gw[4];
    uint8_t plca_node_id, plca_max_nodes;
};

/* True if the settings are usable by a MicroLab (see netcfg.cpp for the rules). */
bool netcfg_valid(const NetSettings &n);

/* Write / read / clear the hand-off block. netcfg_load returns false if there
   is no valid block (wrong magic, bad check value or invalid settings). */
void netcfg_store(const NetSettings &n);
bool netcfg_load(NetSettings &n);
void netcfg_clear();
