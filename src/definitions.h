
// IO pin definitions

//Board revision ID (see board.h)
//PCB6019: unconnected (reads high with pull-up). PCB6049: tied to GND.
#define PIN_BOARD_ID        7

//UART0 Debug serial
//Connects to the debug probe uart for debugging.
//TX pin depends on the board revision: use board_uart0_tx_pin().
#define PIN_UART0_TX_PCB6019 0
#define PIN_UART0_TX_PCB6049 44
#define PIN_UART0_RX        1

//PCB6049 only: IS66WVS16M8FBLL 16 MB PSRAM on the QSPI bus, CS = GPIO0 (XIP_CS1)
#define PIN_PSRAM_CS        0

//UART1 Coprocessor <--> Experiment Processor
#define PIN_UART1_TX        4
#define PIN_UART1_RX        5

//I2C0
//Used for the ADS1015 ADC (current/voltage monitors)
#define PIN_I2C0_SDA        16
#define PIN_I2C0_SCL        17

//I2C1
//Used for the ID FRAM, RTC, and Camera on motherboard
#define PIN_I2C1_SDA        46
#define PIN_I2C1_SCL        47

//LAN8650 Pins
#define PIN_LAN_MISO       24
#define PIN_LAN_CS         25
#define PIN_LAN_SCLK       26
#define PIN_LAN_MOSI       27
#define PIN_LAN_IRQ        28
#define PIN_LAN_RESET      29

//I2C addresses
#define I2C_ADDR_FRAM    0x56
#define I2C_ADDR_CAM     0x3C
#define I2C_ADDR_RTC     0x51
#define I2C_ADDR_ADS1015 0x48
#define I2C_ADDR_BMP585  0x46   // PCB6049 only, SDO tied to GND

// I2C transaction timeout (per transaction) for the timeout-safe calls
#define I2C_TIMEOUT_US   10000

// Default network settings, used when the port EEPROM can't be read.
// Network plan: coordinator (Pi usb0) 192.168.0.100 = PLCA node 0; up to 22 MicroLabs at
// .101-.122 = nodes 1-22 (node ID = last octet - 100). The fallback uses .124 / node 24,
// which no MicroLab uses. The coordinator's node count must be >= 25 so node 24 gets a
// transmit opportunity (the MicroLab's own max-nodes value is ignored unless it is node 0).
#define DEFAULT_IP_0            192
#define DEFAULT_IP_1            168
#define DEFAULT_IP_2            0
#define DEFAULT_IP_3            124
#define DEFAULT_NETMASK_0       255
#define DEFAULT_NETMASK_1       255
#define DEFAULT_NETMASK_2       255
#define DEFAULT_NETMASK_3       0
#define DEFAULT_GATEWAY_0       192
#define DEFAULT_GATEWAY_1       168
#define DEFAULT_GATEWAY_2       0
#define DEFAULT_GATEWAY_3       100
#define DEFAULT_PLCA_NODE_ID    24
#define DEFAULT_PLCA_MAX_NODES  25

// ADS1015 alert/ready output — active low, open-drain
#define PIN_ADC_ALERT    6

// FRAM memory map
#define FRAM_IP_OCTET_0   0
#define FRAM_IP_OCTET_1   1
#define FRAM_IP_OCTET_2   2
#define FRAM_IP_OCTET_3   3

#define FRAM_SUBNET_MASK_OCTET_0   4
#define FRAM_SUBNET_MASK_OCTET_1   5
#define FRAM_SUBNET_MASK_OCTET_2   6
#define FRAM_SUBNET_MASK_OCTET_3   7

#define FRAM_GATEWAY_OCTET_0   8
#define FRAM_GATEWAY_OCTET_1   9
#define FRAM_GATEWAY_OCTET_2   10
#define FRAM_GATEWAY_OCTET_3   11

#define FRAM_PLCA_NODE_ID      16
#define FRAM_PLCA_MAX_NODES    17

//The coprocessor will read this pin on boot and will enter network bootloader mode if
//it is set low. Once the coprocessor is running, it sends a heartbeat on this pin.
//This heartbeat is monitored by the port processor on the motherboard
#define PIN_NETBOOT_HEARTBEAT       15

//Micro SD Card
#define PIN_uSD_D0          8
#define PIN_uSD_D1          9
#define PIN_uSD_D2          10
#define PIN_uSD_D3          11   // also used as SPI CS in bit-bang mode
#define PIN_uSD_CMD         12   // also used as SPI MOSI in bit-bang mode
#define PIN_uSD_CLK         13
#define PIN_uSD_PWR_EN      14

//Pins to the Experiment Processor
#define PIN_EXP_PWR_EN     45
#define PIN_EXP_RESET      2     //Set low to hold the Experiment Processor in reset
#define PIN_EXP_UF2_BOOT   21    //used to signal the experiment processor to enter UF2 bootloader
#define PIN_EXP_UART_BOOT  3     //used to signal the experiment processor to enter uart bootloader

//Camera
#define PIN_CAMERA_PWR_EN  23
#define PIN_CAMERA_FLASH   18
#define PIN_CAM_RESET      30
#define PIN_CAM_PWDN       31
#define PIN_CAM_D2         32
#define PIN_CAM_D3         33
#define PIN_CAM_D4         34
#define PIN_CAM_D5         35
#define PIN_CAM_D6         36
#define PIN_CAM_D7         37
#define PIN_CAM_D8         38
#define PIN_CAM_D9         39
#define PIN_CAM_HREF       40
#define PIN_CAM_PCLK       41
#define PIN_CAM_VSYNC      42
#define PIN_CAM_XCLK       43


//======================================================================================================

// Response string to allow the host to recognize the bootloader
#define PICONETBOOT3_ACTIVATION_RESPONSE "picoNetboot3"

// A version code to inform the host of the bootloader capability
#define PICONETBOOT3_MAJOR_VERSION 1
#define PICONETBOOT3_MINOR_VERSION 3
#define PICONETBOOT3_PATCH_VERSION 1

// Offset of the application code
#define PICONETBOOT3_APPCODE_OFFSET (128 * 1024)

#define RECEIVE_BUFFER_SIZE 4200
#define MAX_READ_BYTES 4096  // For read command

// Interface definitions
#define NO_INTERFACE 0
#define UDP_INTERFACE  2

// Command codes
#define NO_COMMAND 0
#define READY_BUSY_COMMAND 0x1
#define VERSION_COMMAND 0x2
#define READ_COMMAND 0x10
#define PROGRAM_COMMAND 0x20
#define ERASE_COMMAND 0x30
#define GO_TO_APPCODE_COMMAND 0x40
#define FLASH_SIZE_COMMAND 0x50
#define READ_TRANSFER_CRC_COMMAND 0x60
#define READ_FLASH_APP_CRC_COMMAND 0x70
#define READ_FLASH_BOOTLOADER_CRC_COMMAND 0x71
#define SELFTEST_COMMAND 0x80
#define PUT_EXPERIMENT_INTO_UF2_COMMAND 0x81
/* Temporary network settings (RAM only, see netcfg.h).
   Packet: [CMD][IP 4][mask 4][gateway 4][node_id 1][max_nodes 1], addresses in
   network order (a.b.c.d as 4 bytes). Reply 0x01 accepted / 0x00 rejected, sent
   from the OLD address; the board then switches. */
#define SET_NETWORK_COMMAND 0x90
/* Unit identity (v1.3.1). Request: [CMD]. Reply: one line of ASCII text,
   "id=847954 uid=<16 hex> board=PCB6019 bl=1.3.1 mac=<MAC> jedec=EF4015".
   id = MicroLab ID shown by the simulator (last 3 bytes of the chip ID). */
#define ID_COMMAND 0x91
#define ACTIVATE_COMMAND 0xA5

/* Bootloader self-update support.
   Two-step process: first send BOOTLOADER_UNLOCK_COMMAND (with correct magic),
   then immediately send the PROGRAM commands targeting address 0.
   The unlock flag is cleared by any command other than READY_BUSY, PROGRAM,
   ACTIVATE, and BOOTLOADER_UNLOCK_COMMAND itself. */
#define BOOTLOADER_UNLOCK_COMMAND  0xB0
#define BOOTLOADER_UNLOCK_MAGIC    0xB00710ADu  /* "bootload" mnemonic */

