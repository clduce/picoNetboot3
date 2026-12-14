#include "netcfg.h"
#include "hardware/structs/watchdog.h"

#define NETCFG_MAGIC      0x4E45u   /* "NE" */
#define NETCFG_TAG        0xA5u

static uint32_t pack_ip(const uint8_t a[4]) {
    return ((uint32_t)a[0] << 24) | ((uint32_t)a[1] << 16) | ((uint32_t)a[2] << 8) | a[3];
}

static void unpack_ip(uint32_t v, uint8_t a[4]) {
    a[0] = (uint8_t)(v >> 24); a[1] = (uint8_t)(v >> 16);
    a[2] = (uint8_t)(v >> 8);  a[3] = (uint8_t)v;
}

/* Prefix length of a netmask, or -1 if the mask isn't contiguous ones then zeros. */
static int mask_prefix(uint32_t m) {
    int n = 0;
    while (n < 32 && (m & (0x80000000u >> n)))
        n++;
    uint32_t expect = n ? (0xFFFFFFFFu << (32 - n)) : 0;
    return (m == expect) ? n : -1;
}

static uint16_t check16(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t s = (a & 0xFFFF) + (a >> 16) + (b & 0xFFFF) + (b >> 16) + (c & 0xFFFF) + (c >> 16);
    return (uint16_t)s;
}

/* Rules:
   - node ID 1..254 (0 is the PLCA coordinator: a MicroLab must never take it)
   - max nodes greater than the node ID
   - mask contiguous, prefix 8..30
   - IP host part neither all zeros nor all ones
   - gateway 0.0.0.0 (none) or inside the subnet and different from the IP */
bool netcfg_valid(const NetSettings &n) {
    if (n.plca_node_id == 0 || n.plca_node_id == 255 || n.plca_max_nodes <= n.plca_node_id)
        return false;
    uint32_t ip = pack_ip(n.ip), mask = pack_ip(n.mask), gw = pack_ip(n.gw);
    int prefix = mask_prefix(mask);
    if (prefix < 8 || prefix > 30)
        return false;
    uint32_t host = ip & ~mask;
    if (host == 0 || host == ~mask)
        return false;
    if (gw != 0 && ((gw & mask) != (ip & mask) || gw == ip))
        return false;
    return true;
}

void netcfg_store(const NetSettings &n) {
    uint32_t s1 = pack_ip(n.ip);
    uint32_t s2 = pack_ip(n.gw);
    uint32_t s3 = (uint32_t)n.plca_node_id | ((uint32_t)n.plca_max_nodes << 8) |
                  ((uint32_t)mask_prefix(pack_ip(n.mask)) << 16) | ((uint32_t)NETCFG_TAG << 24);
    watchdog_hw->scratch[1] = s1;
    watchdog_hw->scratch[2] = s2;
    watchdog_hw->scratch[3] = s3;
    watchdog_hw->scratch[0] = ((uint32_t)NETCFG_MAGIC << 16) | check16(s1, s2, s3);
}

bool netcfg_load(NetSettings &n) {
    uint32_t s0 = watchdog_hw->scratch[0];
    uint32_t s1 = watchdog_hw->scratch[1];
    uint32_t s2 = watchdog_hw->scratch[2];
    uint32_t s3 = watchdog_hw->scratch[3];
    if ((s0 >> 16) != NETCFG_MAGIC || (s0 & 0xFFFF) != check16(s1, s2, s3) || (s3 >> 24) != NETCFG_TAG)
        return false;
    uint32_t prefix = (s3 >> 16) & 0xFF;
    if (prefix < 8 || prefix > 30)
        return false;
    NetSettings t;
    unpack_ip(s1, t.ip);
    unpack_ip(s2, t.gw);
    unpack_ip(0xFFFFFFFFu << (32 - prefix), t.mask);
    t.plca_node_id   = (uint8_t)s3;
    t.plca_max_nodes = (uint8_t)(s3 >> 8);
    if (!netcfg_valid(t))
        return false;
    n = t;
    return true;
}

void netcfg_clear() {
    watchdog_hw->scratch[0] = 0;
}
