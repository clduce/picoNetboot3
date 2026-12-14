#include "unit_id.h"
#include "definitions.h"
#include "board.h"
#include "pico/unique_id.h"
#include <stdio.h>

/* Flash JEDEC ID, read once at boot by print_flash_info() (init.cpp). */
extern uint8_t g_flash_jedec[3];

static void chip_id(uint8_t id[8]) {
    pico_unique_board_id_t b;
    pico_get_unique_board_id(&b);
    for (int i = 0; i < 8; i++)
        id[i] = b.id[i];
}

void unit_id_microlab(char out[UNIT_ID_LEN + 1]) {
    uint8_t id[8];
    chip_id(id);
    snprintf(out, UNIT_ID_LEN + 1, "%02X%02X%02X", id[5], id[6], id[7]);
}

void unit_id_chip_hex(char out[UNIT_UID_LEN + 1]) {
    uint8_t id[8];
    chip_id(id);
    for (int i = 0; i < 8; i++)
        snprintf(out + 2 * i, 3, "%02X", id[i]);
}

void unit_id_mac(uint8_t mac[6]) {
    uint8_t id[8];
    chip_id(id);
    for (int i = 0; i < 6; i++)
        mac[i] = id[2 + i];
    mac[0] &= (uint8_t)~0x01;   /* unicast */
    mac[0] |= 0x02;             /* locally administered */
    mac[5] ^= 0x01;             /* as the app: keeps clear of the app's USB MAC */
}

int unit_id_reply(char *buf, size_t len) {
    char id[UNIT_ID_LEN + 1], uid[UNIT_UID_LEN + 1];
    uint8_t m[6];
    unit_id_microlab(id);
    unit_id_chip_hex(uid);
    unit_id_mac(m);
    int n = snprintf(buf, len,
                     "id=%s uid=%s board=%s bl=%d.%d.%d mac=%02X:%02X:%02X:%02X:%02X:%02X jedec=%02X%02X%02X",
                     id, uid, board_name(),
                     PICONETBOOT3_MAJOR_VERSION, PICONETBOOT3_MINOR_VERSION, PICONETBOOT3_PATCH_VERSION,
                     m[0], m[1], m[2], m[3], m[4], m[5],
                     g_flash_jedec[0], g_flash_jedec[1], g_flash_jedec[2]);
    if (n < 0)
        return 0;
    return (size_t)n < len ? n : (int)len - 1;
}
