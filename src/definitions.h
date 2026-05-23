
// IO pin definitions

//UART0 Debug serial
//Connects to the debug probe uart for debugging
#define PIN_UART0_TX        0
#define PIN_UART0_RX        1

//I2C1
//Used for the ID FRAM on motherboard
#define PIN_I2C1_SDA        46
#define PIN_I2C1_SCL        47

//LAN8650 Pins
#define PIN_LAN_MISO       24
#define PIN_LAN_CS         25
#define PIN_LAN_SCLK       26
#define PIN_LAN_MOSI       27
#define PIN_LAN_IRQ        28
#define PIN_LAN_RESET      29
#define PIN_LAN_WAKE_IN    19
#define PIN_LAN_WAKE_OUT   20

//I2C addresses
#define I2C_ADDR_FRAM    0x56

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

#define HEART_BEAT_FREQ_BOOTLOADER         30

//The coprocessor will read this pin on boot and will enter network bootloader mode if
//it is set low. Once the coprocessor is running, it sends a heartbeat on this pin.
//This heartbeat is monitored by the port processor on the motherboard
#define PIN_NETBOOT_HEARTBEAT       15

//======================================================================================================

// Response string to allow the host to recognize the bootloader
#define PICONETBOOT3_ACTIVATION_RESPONSE "picoNetboot3"

// A version code to inform the host of the bootloader capability
#define PICONETBOOT3_MAJOR_VERSION 1
#define PICONETBOOT3_MINOR_VERSION 0
#define PICONETBOOT3_PATCH_VERSION 0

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
#define READ_FLASH_CRC_COMMAND 0x70
#define ACTIVATE_COMMAND 0xA5
