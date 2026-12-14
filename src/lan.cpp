#include "definitions.h"
#include "fram_i2c.h"
#include "netcfg.h"
#include "heartbeat.h"
#include "unit_id.h"
#include "Arduino_10BASE_T1S_UDP.h"
#include "microchip/TC6_Arduino_10BASE_T1S.h"
#include "MacAddress.h"
#include "T1SPlcaSettings.h"
#include "T1SMacSettings.h"
#include "hardware/gpio.h"
#include <stdio.h>
#include <string.h>

/* Globals owned by main.cpp */
extern FRAM_I2C                      fram_memory;
extern TC6::TC6_Io                   t1s_io;
extern TC6::TC6_Arduino_10BASE_T1S   t1s_phy;
extern Arduino_10BASE_T1S_UDP        udp_server;

/* --------------------------------------------------------------------------
   Network settings, read from the port EEPROM (the code calls it "FRAM").
   If any read fails (NACK or timeout) every field falls back to the
   defaults in definitions.h, so the bootloader stays reachable even when
   the EEPROM or the I2C bus is dead. Returns true if the EEPROM was used.
   -------------------------------------------------------------------------- */
static bool read_net_settings(NetSettings &n) {
    uint8_t ipblock[12];   /* IP, subnet mask, gateway: FRAM 0..11 */
    uint8_t plca[2];       /* node ID, max nodes: FRAM 16..17 */
    bool ok = fram_memory.readBytes(FRAM_IP_OCTET_0, ipblock, sizeof(ipblock)) &&
              fram_memory.readBytes(FRAM_PLCA_NODE_ID, plca, sizeof(plca));
    if (ok) {
        memcpy(n.ip,   &ipblock[FRAM_IP_OCTET_0],          4);
        memcpy(n.mask, &ipblock[FRAM_SUBNET_MASK_OCTET_0], 4);
        memcpy(n.gw,   &ipblock[FRAM_GATEWAY_OCTET_0],     4);
        n.plca_node_id   = plca[0];
        n.plca_max_nodes = plca[1];
        return true;
    }
    static const NetSettings defaults = {
        {DEFAULT_IP_0, DEFAULT_IP_1, DEFAULT_IP_2, DEFAULT_IP_3},
        {DEFAULT_NETMASK_0, DEFAULT_NETMASK_1, DEFAULT_NETMASK_2, DEFAULT_NETMASK_3},
        {DEFAULT_GATEWAY_0, DEFAULT_GATEWAY_1, DEFAULT_GATEWAY_2, DEFAULT_GATEWAY_3},
        DEFAULT_PLCA_NODE_ID, DEFAULT_PLCA_MAX_NODES,
    };
    n = defaults;
    return false;
}

/* --------------------------------------------------------------------------
   GPIO interrupt callback for the LAN8650 ALERT/IRQ pin (active low).
   Must live in RAM (.not_in_flash) because flash is inaccessible while a
   flash write is in progress (PROGRAM_COMMAND disables interrupts, but any
   other IRQ that fires before that window must not fetch from flash).
   -------------------------------------------------------------------------- */
static void __not_in_flash_func(t1s_gpio_irq_handler)(uint gpio, uint32_t events) {
    (void)events;
    if (gpio == PIN_LAN_IRQ)
        t1s_io.onInterrupt();
}

/* --------------------------------------------------------------------------
   Initialise the LAN8650 10BASE-T1S PHY and bring up the UDP server.

   Network configuration (IP, subnet mask, gateway, PLCA node ID and max
   nodes) is read from the port EEPROM so each board can be configured
   independently without reflashing. If that read fails, the defaults in
   definitions.h are used instead.  The MAC address is derived from the
   RP2350 unique ID so it is globally unique per chip.

   The IRQ pin is configured for falling-edge interrupts before calling
   t1s_io.begin() so no interrupt is missed during PHY reset.
   -------------------------------------------------------------------------- */
void init_LAN_10BASET_1S() {
    printf("[ INFO  ] 0\n");
    NetSettings net;
    const char *source;
    bool from_eeprom = false;
    if (netcfg_load(net)) {
        source = "SET_NETWORK (temporary, RAM)";
    } else if (read_net_settings(net)) {
        source = "port EEPROM";
        from_eeprom = true;
    } else {
        source = "DEFAULTS";
        printf("[ WARN  ] Port EEPROM read failed (0x%02X on I2C1). Using default network settings\n",
               I2C_ADDR_FRAM);
    }
    printf("[ INFO  ] 1\n");

    uint8_t const T1S_PLCA_NODE_ID   = net.plca_node_id;
    uint8_t const T1S_PLCA_MAX_NODES = net.plca_max_nodes;

    IPAddress const ip_addr     (net.ip[0],   net.ip[1],   net.ip[2],   net.ip[3]);
    IPAddress const network_mask(net.mask[0], net.mask[1], net.mask[2], net.mask[3]);
    IPAddress const gateway     (net.gw[0],   net.gw[1],   net.gw[2],   net.gw[3]);

    T1SPlcaSettings const t1s_plca_settings{T1S_PLCA_NODE_ID, T1S_PLCA_MAX_NODES, 0, 128};
    T1SMacSettings  const t1s_default_mac_settings;

    static constexpr uint16_t UDP_SERVER_LOCAL_PORT = 8888;

    /* Configure the IRQ pin and attach the GPIO interrupt callback */
    gpio_init(PIN_LAN_IRQ);
    gpio_set_dir(PIN_LAN_IRQ, GPIO_IN);
    gpio_pull_up(PIN_LAN_IRQ);
    gpio_set_irq_enabled_with_callback(PIN_LAN_IRQ, GPIO_IRQ_EDGE_FALL, true,
                                        t1s_gpio_irq_handler);

    /* Initialize the SPI + PHY hardware (TC6_Io resets the LAN chip here) */
    if (!t1s_io.begin()) {
        printf("[ ERROR ] TC6_Io::begin() failed.\n");
        heartbeat_fatal();
        while (1);
    }

    /* Same MAC as the app (see unit_id.h), not the library's create_from_uid() */
    uint8_t mac_bytes[6];
    unit_id_mac(mac_bytes);
    MacAddress const mac_addr(mac_bytes);

    /* Bring up the 10BASE-T1S PHY with LWIP */
    if (!t1s_phy.begin(ip_addr, network_mask, gateway,
                       mac_addr, t1s_plca_settings, t1s_default_mac_settings)) {
        printf("[ ERROR ] t1s_phy.begin() failed.\n");
        heartbeat_fatal();
        while (1);
    }
    printf("[ INFO  ] Network settings from %s\n", source);
    heartbeat_set_idle(from_eeprom ? HEARTBEAT_IDLE_MS : HEARTBEAT_ALT_ADDR_MS);
    printf("[NETWORK] MAC: %02X:%02X:%02X:%02X:%02X:%02X\n", mac_bytes[0], mac_bytes[1],
           mac_bytes[2], mac_bytes[3], mac_bytes[4], mac_bytes[5]);
    printf("[NETWORK] IP : %u.%u.%u.%u\n", ip_addr[0], ip_addr[1], ip_addr[2], ip_addr[3]);
    printf("[NETWORK] NM : %u.%u.%u.%u\n", network_mask[0], network_mask[1], network_mask[2], network_mask[3]);
    printf("[NETWORK] GW : %u.%u.%u.%u\n", gateway[0], gateway[1], gateway[2], gateway[3]);
    printf("[NETWORK] Node ID   : %u\n", T1S_PLCA_NODE_ID);
    printf("[NETWORK] Max Nodes : %u\n", T1S_PLCA_MAX_NODES);
    printf("[ INFO  ] Bootloader UDP Port : %u\n", UDP_SERVER_LOCAL_PORT);

    if (!udp_server.begin(UDP_SERVER_LOCAL_PORT)) {
        printf("[ ERROR ] UDP Server begin failed\n");
        heartbeat_fatal();
        while (1);
    }
}

/* --------------------------------------------------------------------------
   Apply new network settings while running (SET_NETWORK_COMMAND). The caller
   has validated them and already sent its reply from the old address.
   -------------------------------------------------------------------------- */
bool lan_apply_network(const NetSettings &n) {
    T1SPlcaSettings const plca{n.plca_node_id, n.plca_max_nodes, 0, 128};
    bool ok = t1s_phy.setNetwork(IPAddress(n.ip[0], n.ip[1], n.ip[2], n.ip[3]),
                                 IPAddress(n.mask[0], n.mask[1], n.mask[2], n.mask[3]),
                                 IPAddress(n.gw[0], n.gw[1], n.gw[2], n.gw[3]),
                                 plca);
    printf("[NETWORK] SET_NETWORK %s: IP %u.%u.%u.%u  NM %u.%u.%u.%u  GW %u.%u.%u.%u  Node %u/%u\n",
           ok ? "applied" : "FAILED",
           n.ip[0], n.ip[1], n.ip[2], n.ip[3], n.mask[0], n.mask[1], n.mask[2], n.mask[3],
           n.gw[0], n.gw[1], n.gw[2], n.gw[3], n.plca_node_id, n.plca_max_nodes);
    if (ok)
        heartbeat_set_idle(HEARTBEAT_ALT_ADDR_MS);
    return ok;
}
