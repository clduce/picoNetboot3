#include "definitions.h"
#include "fram_i2c.h"
#include "Arduino_10BASE_T1S_UDP.h"
#include "microchip/TC6_Arduino_10BASE_T1S.h"
#include "MacAddress.h"
#include "T1SPlcaSettings.h"
#include "T1SMacSettings.h"
#include "hardware/gpio.h"
#include <stdio.h>

/* Globals owned by main.cpp */
extern FRAM_I2C                      fram_memory;
extern TC6::TC6_Io                   t1s_io;
extern TC6::TC6_Arduino_10BASE_T1S   t1s_phy;
extern Arduino_10BASE_T1S_UDP        udp_server;

/* --------------------------------------------------------------------------
   Read four consecutive FRAM bytes starting at start_address and return
   them as an IPAddress (big-endian, octet 0 first).
   Used to retrieve IP address, subnet mask, and gateway from the FRAM map.
   -------------------------------------------------------------------------- */
IPAddress get_octets_from_FRAM(uint8_t start_address) {
    uint8_t b0 = fram_memory.readUInt8(start_address + 0);
    uint8_t b1 = fram_memory.readUInt8(start_address + 1);
    uint8_t b2 = fram_memory.readUInt8(start_address + 2);
    uint8_t b3 = fram_memory.readUInt8(start_address + 3);
    return IPAddress(b0, b1, b2, b3);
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
   nodes) is read from the port FRAM so each board can be configured
   independently without reflashing.  The MAC address is derived from the
   RP2350 unique ID so it is globally unique per chip.

   The IRQ pin is configured for falling-edge interrupts before calling
   t1s_io.begin() so no interrupt is missed during PHY reset.
   -------------------------------------------------------------------------- */
void init_LAN_10BASET_1S() {
    uint8_t const T1S_PLCA_NODE_ID   = fram_memory.readUInt8(FRAM_PLCA_NODE_ID);
    uint8_t const T1S_PLCA_MAX_NODES = fram_memory.readUInt8(FRAM_PLCA_MAX_NODES);

    IPAddress const ip_addr      = get_octets_from_FRAM(FRAM_IP_OCTET_0);
    IPAddress const network_mask = get_octets_from_FRAM(FRAM_SUBNET_MASK_OCTET_0);
    IPAddress const gateway      = get_octets_from_FRAM(FRAM_GATEWAY_OCTET_0);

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
        while (1);
    }

    MacAddress const mac_addr = MacAddress::create_from_uid();

    /* Bring up the 10BASE-T1S PHY with LWIP */
    if (!t1s_phy.begin(ip_addr, network_mask, gateway,
                       mac_addr, t1s_plca_settings, t1s_default_mac_settings)) {
        printf("[ ERROR ] t1s_phy.begin() failed.\n");
        while (1);
    }
    printf("[ INFO  ] Getting Network Settings from Port FRAM\n");
    printf("[NETWORK] IP : %u.%u.%u.%u\n", ip_addr[0], ip_addr[1], ip_addr[2], ip_addr[3]);
    printf("[NETWORK] NM : %u.%u.%u.%u\n", network_mask[0], network_mask[1], network_mask[2], network_mask[3]);
    printf("[NETWORK] GW : %u.%u.%u.%u\n", gateway[0], gateway[1], gateway[2], gateway[3]);
    printf("[NETWORK] Node ID   : %u\n", T1S_PLCA_NODE_ID);
    printf("[NETWORK] Max Nodes : %u\n", T1S_PLCA_MAX_NODES);
    printf("[ INFO  ] Bootloader UDP Port : %u\n", UDP_SERVER_LOCAL_PORT);

    if (!udp_server.begin(UDP_SERVER_LOCAL_PORT)) {
        printf("[ ERROR ] UDP Server begin failed\n");
        while (1);
    }
}
