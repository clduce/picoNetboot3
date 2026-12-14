#pragma once
/* --------------------------------------------------------------------------
   Unit identity, all from the RP2354's 64-bit unique chip ID
   (pico_get_unique_board_id(): a read of OTP, nothing is written).

   MicroLab ID: the last 3 bytes of the chip ID as 6 uppercase hex digits,
   for example "847954". This is the ID the simulator shows (microlabId) and
   that is tracked elsewhere; it must match the app and the simulator.

   MAC: the same formula as the app (iss-coproc main.cpp), so a board keeps
   one MAC in the bootloader and the app:
     chip ID bytes 2..7, unicast, locally administered, last bit flipped.
   -------------------------------------------------------------------------- */
#include <stdint.h>
#include <stddef.h>

#define UNIT_ID_LEN    6    /* MicroLab ID characters, without the NUL */
#define UNIT_UID_LEN  16    /* full chip ID as hex, without the NUL */

void unit_id_microlab(char out[UNIT_ID_LEN + 1]);   /* "847954" */
void unit_id_chip_hex(char out[UNIT_UID_LEN + 1]);  /* "0CD40B290F847954" */
void unit_id_mac(uint8_t mac[6]);

/* One-line text reply for ID_COMMAND (0x91), for example:
   id=847954 uid=0CD40B290F847954 board=PCB6019 bl=1.3.1 mac=0A:29:0F:84:79:55 jedec=EF4015
   Returns the length written (without the NUL). */
int unit_id_reply(char *buf, size_t len);
