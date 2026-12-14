# picoNetboot3

A custom network bootloader for the **MicroLab ISS300 Coprocessor** — an RP2350B-based board that communicates over **10BASE-T1S** (single-pair Ethernet). The bootloader allows firmware on the Coprocessor (CP) to be updated over the network without physical access, and includes a full hardware self-test suite.

---

## Overview

The system has two parts:

| Component | Language | Description |
|---|---|---|
| `src/` | C++ (Pico SDK) | Bootloader firmware running on the RP2350B Coprocessor |
| `companionScript/picoNetboot.py` | Python 3 | Command-line client running on a Linux host |

On boot, the Coprocessor checks a dedicated GPIO pin (`PIN_NETBOOT_HEARTBEAT`). If the pin is held low by the Port Processor on the motherboard, the bootloader runs and waits for UDP commands over 10BASE-T1S. If the pin is high, the bootloader immediately jumps to the application code stored at flash offset `0x00020000` (128 KB).

Because the entire bootloader is copied to RAM at startup (`PICO_COPY_TO_RAM = 1`), flash is never accessed during execution — making it safe to erase and reprogram the application (and the bootloader itself) while the network stack is running.

---

## Hardware

### Coprocessor (CP)

- **MCU**: Raspberry Pi RP2350B (QFN-80, 48 GPIOs, ARM Cortex-M33)
- **Network**: Microchip LAN8650 10BASE-T1S PHY via SPI1
- **Memory**: Fujitsu MB85RC FRAM on I2C1 (stores network configuration)
- **Camera**: OV5640 parallel interface on GPIO 30–43 and I2C1
- **RTC**: NXP PCF85263A on I2C1 (battery-backed)
- **ADC**: TI ADS1015 on I2C0 (monitors 3.3 V rail and current sensors)
- **SD card**: microSD via SDIO/SPI on GPIO 8–14
- **Flash LED**: GPIO 18
- **ADC Alert**: GPIO 6

### Experiment Processor (EP)

A second RP2350B on the same board, connected to the CP via:
- UART1 (GPIO 4/5 on CP) for firmware updates (ExpPicoBoot bootloader)
- Reset, power enable, UF2 boot, and UART boot control signals

### Flash Layout

```
0x00000000  ┌─────────────────┐
            │   Bootloader    │  128 KB  (this firmware)
0x00020000  ├─────────────────┤
            │ Application code│  remainder of the 2 MB flash (RP2354)
0x00200000  └─────────────────┘
```

The RP2354 has 2 MB of in-package flash (`PICO_FLASH_SIZE_BYTES`). The bootloader refuses `READ`, `PROGRAM` and `ERASE` beyond it, because addresses above 2 MB alias back to 0. At boot it prints the flash's JEDEC ID and the size it reports, next to this limit.

---

## Building the Firmware

### Requirements

- [Raspberry Pi Pico SDK 2.2.0](https://github.com/raspberrypi/pico-sdk)
- ARM GCC toolchain 14.2 (installed automatically by the VS Code Pico extension)
- CMake 3.31+, Ninja
- VS Code with the [Raspberry Pi Pico extension](https://marketplace.visualstudio.com/items?itemName=raspberry-pi.raspberry-pi-pico)

### Custom Board Definition

The board uses an **RP2350B** (48 GPIOs). The standard `pico2` board definition targets RP2350A (30 GPIOs) and will silently break `gpio_get`/`gpio_pull_up` for any GPIO above 31. A custom board header is included:

```
boards/microlab_rp2350b.h   ← defines PICO_RP2350B=1
```

CMakeLists.txt references this automatically — **do not change `PICO_BOARD`** back to `pico2`.

### Build

```bash
# First build: delete any existing build directory to clear the CMake cache
rm -rf build
mkdir build && cd build
cmake ..
ninja
```

After a successful build, two deliverable files are copied to the `output/` directory at the project root:

| File | Use |
|---|---|
| `output/picoNetboot3_t1s.uf2` | First-time install — hold BOOTSEL, apply power, drag onto USB drive |
| `output/picoNetboot3_t1s.bin` | Network bootloader self-update via `picoNetboot.py -f ... -b` |

### Flashing (First Time)

Use a Raspberry Pi Debugprobe (picoprobe) via OpenOCD, or hold BOOTSEL on reset and drag `picoNetboot3_t1s.uf2` to the USB mass-storage volume.

---

## Network Configuration

Network settings are stored in the onboard FRAM so each board can be configured independently without reflashing.

| FRAM Address | Contents |
|---|---|
| 0x00–0x03 | IP address (4 octets) |
| 0x04–0x07 | Subnet mask (4 octets) |
| 0x08–0x0B | Gateway (4 octets) |
| 0x10 | PLCA Node ID |
| 0x11 | PLCA Max Nodes |

If the EEPROM can't be read (no ACK, or the I2C bus times out), the bootloader logs a `[ WARN  ]` line and uses the defaults in `definitions.h`: IP 192.168.0.124, mask 255.255.255.0, gateway 192.168.0.100, PLCA node ID 24, max nodes 25. The network plan puts the coordinator at .100 (node 0) and up to 22 MicroLabs at .101-.122 (nodes 1-22), so the fallback can't collide with a working board. The coordinator's node count must be at least 25 for node 24 to be able to transmit.

### Unit identity and MAC address

Every unit is identified by its **MicroLab ID**: the last 3 bytes of the RP2354's 64-bit unique chip ID, as 6 uppercase hex digits (for example `847954`). It's the ID the simulator shows when a MicroLab is plugged in (`microlabId`), and the app derives the same value. The bootloader prints it at boot and returns it with the `ID` command (v1.3.1+):

```bash
python companionScript/picoNetboot.py -i 192.168.0.104 --id
# [+] Unit: id=847954 uid=0CD40B290F847954 board=PCB6019 bl=1.3.1 mac=0A:29:0F:84:79:55 jedec=EF4015
```

From v1.3.1 the bootloader uses the **same MAC address as the app**: chip ID bytes 2–7, unicast and locally administered, last bit flipped. The MAC no longer changes when the board jumps to the app. Before v1.3.1 the bootloader used Arduino's OUI `A8:61:0A` plus only the first 3 bytes of the chip ID.

### Temporary address (SET_NETWORK)

A board on the fallback address can be given its intended address without touching the EEPROM:

```bash
python companionScript/picoNetboot.py -i 192.168.0.124 --setnet 192.168.0.107 --node 7
```

`--mask` (default 255.255.255.0), `--gw` (default 192.168.0.100) and `--maxnodes` (default 25) are optional. The board replies from its old address, switches, and the script confirms it answers on the new one. The bootloader refuses node ID 0 (the coordinator), a node ID not below max nodes, a non-contiguous mask, a host address of 0 or broadcast, and a gateway outside the subnet.

The settings are kept in RAM only, in a hand-off block in watchdog scratch registers 0-3 (layout in `src/netcfg.h`). Network settings are chosen in this order: the hand-off block, then the EEPROM, then the fallback.

| Event | Temporary address |
|---|---|
| `GO_TO_APPCODE`, SWD reset, software or watchdog reboot | Kept. The app can read the same block |
| Carrier reset (nRESET, the RP2354 RUN pin) or power cycle | Cleared. The board returns to its EEPROM settings |

The bootloader UDP server listens on **port 8888**.

### Heartbeat (GPIO15)

At power-up the port processor drives NetBoot (CON1.12 → R24 → GPIO15) low to select the bootloader. When NetBoot is disabled it makes the pin an input, measures the time between **falling edges** and shows it in ms on the dev dashboard (`port:heartbeat-period`). While in bootloader mode the CP drives GPIO15 with a 50 % square wave from PWM slice 7 B; its period gives the state:

| Period | Bootloader state |
|---|---|
| 50 ms | Idle, address from the port EEPROM |
| 100 ms | Idle, on the fallback address (192.168.0.124) or a temporary `SET_NETWORK` address |
| 150 ms | Busy: flash program or erase, or self-test (held 2 s after the last one) |
| 200 ms | Fatal: network start-up failed, bootloader halted |

Periods of 250 ms and up are for the application. The port processor reports signal loss (0xFFFF) after about 2 s without an edge. The PWM keeps running while interrupts are masked for flash erases, so the period stays exact. While NetBoot is enabled the port processor holds the pin low; the CP's high half-cycles then fight it through R24 (about 3 mA, harmless) and the dashboard shows no useful value. The heartbeat stops and GPIO15 returns to an input before the jump to the application; when the app starts directly at power-up the bootloader never drives it.

---

## Python Client

### Requirements

Python 3.7+ with the standard library is sufficient — no third-party packages required.

### Usage

```
python companionScript/picoNetboot.py -i <IP> [options]
```

| Flag | Description |
|---|---|
| `-i / --ip` | Target IP address (required) |
| `-p / --port` | UDP port (default: 8888) |
| `-f / --file` | Path to `.bin` file to program |
| `-b / --bootloader` | Program `-f` into the bootloader region (requires `--unlockbootloader` first) |
| `--unlockbootloader` | Unlock bootloader region for programming — must be used alone |
| `-v / --ver` | Print bootloader version and board (PCB6019 / PCB6049) |
| `--go` | Jump to application code |
| `--crct` | Query transfer CRC (accumulated during last flash session) |
| `--crc-application` | Query flash readback CRC for the application region |
| `--crc-bootloader` | Query flash readback CRC for the bootloader region |
| `--epboot` | Boot Experiment Processor into UF2 mode |
| `--selftest` | Run hardware self-test suite |
| `--id` | Print the unit identity: MicroLab ID, chip ID, board, version, MAC (v1.3.1+) |
| `--id-short` | Print only the 6-character MicroLab ID (e.g. `847954`), nothing else; errors go to stderr with exit code 1. For scripts. Must be used alone (v1.3.1+) |
| `--setnet IP --node N` | Give the board a temporary address and PLCA node ID (RAM only). Optional `--mask`, `--gw`, `--maxnodes`. Must be used alone |

### Flash Application Firmware

```bash
python companionScript/picoNetboot.py -i 192.168.0.105 -f my_app.bin
```

Pages are written in forward order starting at `0x00020000`. After flashing, use `--crct` / `--crc-application` to verify and `--go` to start the application:

```bash
python companionScript/picoNetboot.py -i 192.168.0.105 -f my_app.bin --crct --crc-application --go
```

### Query Version

```bash
python companionScript/picoNetboot.py -i 192.168.0.105 -v
```

### Query Unit Identity (v1.3.1+)

```bash
python companionScript/picoNetboot.py -i 192.168.0.105 --id
```

Prints the MicroLab ID, full chip ID, board, bootloader version, MAC and flash JEDEC ID on one line. Can be combined with `-v`.

For scripts, `--id-short` prints only the ID:

```bash
ID=$(python companionScript/picoNetboot.py -i 192.168.0.105 --id-short)   # A4A582
```

### Boot Experiment Processor into UF2 Mode

```bash
python companionScript/picoNetboot.py -i 192.168.0.105 --epboot
```

The CP asserts the EP's UF2 boot pin, applies power, and releases reset. The EP then appears as a USB mass-storage device for drag-and-drop firmware update.

---

## Hardware Self-Test

The self-test suite runs 12 tests covering all major hardware subsystems, plus 2 more on PCB6049 (BMP585, PSRAM). The log starts with the detected board. Results are returned as formatted text with `[  PASS  ]`, `[**FAIL**]`, and `[  INFO  ]` prefixes.

```bash
python companionScript/picoNetboot.py -i 192.168.0.105 --selftest
```

Example output (PCB6019):

```
[  INFO  ] Board: PCB6019, bootloader v1.3.0
[  PASS  ] Camera I2C detect (0x3C on I2C1)
[  PASS  ] Camera IO pin test
[  PASS  ] Camera data bus
[  PASS  ] RTC detect (0x51 on I2C1)
[  INFO  ] RTC: elapsed=162 s
[  PASS  ] ADC I2C detect (0x48 on I2C0)
[  INFO  ] ADC EP: off=0.4mA  on=47.6mA  3V3=3308mV
[  INFO  ] ADC CP current: 34.0mA
[  PASS  ] ADC alert pin (GPIO6)
[  INFO  ] LED flash: 5 flashes complete
[  PASS  ] Experiment comms (ExpPicoBoot)
[  PASS  ] MicroSD (CMD0:pass D1:pass D2:pass)
```

### Test Descriptions

| Test | Method | Pass Condition |
|---|---|---|
| Camera I2C detect | I2C probe OV5640 at 0x3C (I2C1) | Device ACKs |
| Camera IO pin test | Pull-up / drive-low on D2–D9, HREF, PCLK, VSYNC | No shorts to GND or VCC |
| Camera data bus | Sample `gpio_hi_in` during HREF active after enabling DVP outputs | Bus is not stuck |
| RTC detect | I2C probe PCF85263A at 0x51 (I2C1) | Device ACKs |
| RTC info | Report elapsed stopwatch time and OS flag; clear OS flag | Informational only |
| ADC I2C detect | I2C probe ADS1015 at 0x48 (I2C0) | Device ACKs |
| ADC EP current | ADS1015 AIN2: EP off then on (ExpPicoBoot running) + AIN0 3.3V rail | Informational display |
| ADC CP current | ADS1015 AIN1: CP baseline current | Informational display |
| ADC alert pin | ADS1015 conversion-ready mode pulses GPIO6 low | GPIO6 asserts within 10 ms |
| LED flash | 5 × 200 ms flashes on camera flash LED (GPIO18) | Visual / always pass |
| Experiment comms | UART1 500kbaud, UART boot, send 0xA5, expect "pbt3" | Activation response received |
| MicroSD detect | Bit-bang SPI CMD0 + GPIO pull test on D1/D2 | CMD0 R1=0x01, D1/D2 respond |
| BMP585 (PCB6049 only) | Chip ID at 0x46 (I2C1), one forced-mode reading | ID = 0x51; -40 to 85 C and 300 to 1250 hPa |
| PSRAM (PCB6049 only) | QMI direct mode on CS1 (GPIO0): reset, read ID (0x9F), quad write (0x38) of 8 bytes, single read-back (0x03) | Read-back matches; raw ID bytes reported. A missing chip fails |

### RTC OS Flag Behaviour

The RTC oscillator stop (OS) flag is a latching sticky flag — set when the oscillator stops (e.g. power cycle with no battery) and cleared by the self-test after reading. It is reported as `[  INFO  ]` only. If the OS flag is set on the next run it means the oscillator stopped since the last test, indicating a missing or depleted battery.

### ADC Conversion Factors

| Channel | Signal | Formula |
|---|---|---|
| AIN0 | EP 3.3 V rail | `count × 4 mV` (2 mV/LSB, ÷2 voltage divider) |
| AIN1 | CP current | `count × 0.2 mA` (0.5 Ω shunt, 20 V/V amp gain → 5 counts/mA) |
| AIN2 | EP current | same as AIN1 |

---

## Bootloader Self-Update

The bootloader can update itself over the network. Because `PICO_COPY_TO_RAM=1`, the bootloader runs entirely from RAM — it is always safe to write to the first 128 KB of flash while the network stack is running.

### Safety Mechanisms

1. **Two-step process** — unlock and program are separate commands that must be run in immediate succession. Any intervening command (other than the mandatory ACTIVATE handshake and READY_BUSY polling) clears the unlock flag and the write will be rejected.
2. **Unlock command with magic payload** — `BOOTLOADER_UNLOCK_COMMAND (0xB0)` must be sent with the 4-byte magic value `0xB00710AD`. Wrong magic is rejected.
3. **Explicit rejection response** — if a bootloader-region write is attempted without the unlock flag set, the firmware returns a 1-byte error `0x01` and the Python tool aborts immediately with a clear message.

### Performing a Bootloader Update

```bash
# Step 1 — unlock the bootloader region (run alone)
python companionScript/picoNetboot.py -i 192.168.0.105 --unlockbootloader

# Step 2 — program immediately after (any other command between steps will clear the lock)
python companionScript/picoNetboot.py -i 192.168.0.105 -f picoNetboot3_t1s.bin -b

# Optional — verify the write
python companionScript/picoNetboot.py -i 192.168.0.105 --crc-bootloader
```

### Recovery (if something goes wrong)

1. Hold the **BOOTSEL** button on the RP2350 board.
2. Apply power (or press reset).
3. Release BOOTSEL — the board appears as a USB mass-storage device.
4. Drag and drop `picoNetboot3_t1s.uf2` onto the drive.

The RP2350 internal ROM bootloader always provides this recovery path regardless of flash contents.

---

## UDP Command Protocol

All communication uses UDP. The host must first send `ACTIVATE_COMMAND (0xA5)` and receive the `picoNetboot3` handshake string before any other command is accepted.

| Command | Code | Payload (host → device) | Response |
|---|---|---|---|
| `READY_BUSY_COMMAND` | `0x01` | — | `0x01` (ready) or `0x00` (busy) |
| `VERSION_COMMAND` | `0x02` | — | 5 bytes: major, minor, patch, PCB number (2LE: 6019 or 6049). Before v1.3.0: 3 bytes |
| `READ_COMMAND` | `0x10` | `[addr:4LE] [len:2LE]` | `len` bytes from flash |
| `PROGRAM_COMMAND` | `0x20` | `[addr:4LE] [len:2LE] [data:256]` | empty ack (success) or `0x01` (BL region rejected) |
| `ERASE_COMMAND` | `0x30` | `[sector:2LE]` | empty ack |
| `GO_TO_APPCODE_COMMAND` | `0x40` | — | (jumps, no response) |
| `FLASH_SIZE_COMMAND` | `0x50` | — | 4 bytes LE: total flash size |
| `READ_TRANSFER_CRC_COMMAND` | `0x60` | — | 4 bytes LE: running transfer CRC32 |
| `READ_FLASH_APP_CRC_COMMAND` | `0x70` | — | 4 bytes LE: application region CRC32 |
| `READ_FLASH_BOOTLOADER_CRC_COMMAND` | `0x71` | — | 4 bytes LE: bootloader region CRC32 |
| `SELFTEST_COMMAND` | `0x80` | — | formatted text log |
| `PUT_EXPERIMENT_INTO_UF2_COMMAND` | `0x81` | — | empty ack |
| `ID_COMMAND` | `0x91` | — | One line of ASCII text: `id=<MicroLab ID> uid=<chip ID> board=PCB60xx bl=x.y.z mac=<MAC> jedec=<ID>` (v1.3.1+; older versions send an empty reply) |
| `SET_NETWORK_COMMAND` | `0x90` | `[ip:4] [mask:4] [gw:4] [node_id:1] [max_nodes:1]` (addresses in network byte order) | `0x01` (accepted, sent from the old address before switching) or `0x00` (rejected) |
| `ACTIVATE_COMMAND` | `0xA5` | — | `picoNetboot3` (ASCII) |
| `BOOTLOADER_UNLOCK_COMMAND` | `0xB0` | `[magic:4LE]` | `0x01` (accepted) or `0x00` (rejected) |

All multi-byte fields are **little-endian**. The CRC32 uses the ISO-HDLC / zlib polynomial (`0xEDB88320`, reflected), matching Python `binascii.crc32()`.

### Program/Erase Address Map

| Region | Address range | Sectors |
|---|---|---|
| Bootloader (protected by default) | `0x00000000` – `0x0001FFFF` | 0 – 31 |
| Application | `0x00020000` – end of flash | 32+ |

Writes and erases to the bootloader region are rejected unless `BOOTLOADER_UNLOCK_COMMAND` has been accepted and no other command (except `READY_BUSY_COMMAND`, `ACTIVATE_COMMAND`, and bootloader-region `PROGRAM_COMMAND`) has been received since.

---

## File Structure

```
picoNetboot3-Arduino-vscode/
├── src/
│   ├── definitions.h          Pin assignments, I2C addresses, command codes
│   ├── main.cpp               Entry point — boot pin check, main loop
│   ├── init.cpp               Hardware initialisation and Deinit()
│   ├── lan.cpp                LAN8650 10BASE-T1S PHY and UDP server init
│   ├── fram_i2c.h/.cpp        I2C FRAM driver (MB85RC)
│   ├── picoNetboot3.cpp       UDP command handler, flash write/erase engine
│   ├── board.h/.cpp           Board revision detection (GPIO7: PCB6019 / PCB6049)
│   ├── psram.h/.cpp           PSRAM probe for PCB6049 (QMI direct mode, runs from RAM)
│   ├── netcfg.h/.cpp          Network settings validation and the SET_NETWORK hand-off block
│   ├── heartbeat.h/.cpp       NetBoot pin heartbeat: bootloader state as a PWM period
│   ├── unit_id.h/.cpp         MicroLab ID, chip ID and MAC (same formula as the app)
│   ├── selftest.h             Self-test interface and SELFTEST_COUNT
│   └── selftest.cpp           Hardware self-test suite (12 tests, 14 on PCB6049)
├── boards/
│   └── microlab_rp2350b.h    Custom RP2350B board definition (PICO_RP2350B=1)
├── Arduino_10BASE_T1S/        Microchip TC6 / 10BASE-T1S Arduino library (ported)
├── arduino_shim/              Minimal Arduino API shim (SPI, IPAddress, etc.)
├── companionScript/
│   ├── picoNetboot.py         Python client / flash tool
│   └── verify_bootloader.py   Release verification of every UDP command (see docs/)
├── CMakeLists.txt
└── lwipopts.h                 lwIP configuration
```

---

## Version History

| Version | Notes |
|---|---|
| 1.3.1 | Current. `ID` command (0x91) and `picoNetboot.py --id`: MicroLab ID (as shown by the simulator), chip ID, board, version, MAC; MicroLab ID in the boot log and self-test header; bootloader MAC now the same as the app's (was Arduino OUI + 3 bytes of the chip ID) |
| 1.3.0 | Supports PCB6019 and PCB6049 (board detected from GPIO7, debug UART TX on GPIO0 or GPIO44); board in `-v` reply and self-test log; PCB6049 self-tests for BMP585 and PSRAM; EEPROM reads time out and fall back to a default network (192.168.0.124, node 24); `SET_NETWORK` temporary address with hand-off to the app; flash limit corrected to 2 MB (fixes unprotected writes to the bootloader through the 2 MB alias), `READ` bounded; network MTU 1500 (replies over 1472 bytes were lost); `pbuf` leak fixed; JEDEC flash ID in the boot log; heartbeat on GPIO15 (period 50/100/150/200 ms by state) |
| 1.2.0 | Two-step bootloader self-update, expanded CRC commands, RTC/ADC test improvements |
| 1.1.0 | Self-test suite (12 tests), initial bootloader self-update, RP2350B board fix |
| 1.0.x | Initial release — application flash, CRC verification, EP UF2 boot |

---

## License

See [LICENSE](LICENSE).
