#!/usr/bin/env python3
"""
picoNetboot.py — MicroLab picoNetboot3 UDP bootloader client.

Communicates with the picoNetboot3 bootloader running on the Coprocessor
over 10BASE-T1S (UDP port 8888).  Supports application flashing, CRC
verification, self-test, experiment processor control, and bootloader
self-update.

Usage examples:
  Flash application:        python picoNetboot.py -i 192.168.0.105 -f app.bin
  Run self-test:            python picoNetboot.py -i 192.168.0.105 --selftest
  Temporary address:        python picoNetboot.py -i 192.168.0.124 --setnet 192.168.0.107 --node 7
  Update bootloader (2 steps):
    Step 1 — unlock:        python picoNetboot.py -i 192.168.0.105 --unlockbootloader
    Step 2 — program:       python picoNetboot.py -i 192.168.0.105 -f bootloader.bin -b
"""

import argparse
import binascii
import os
import socket
import struct
import sys
import time

# ---------------------------------------------------------------------------
# Command codes — must match definitions.h in the firmware
# ---------------------------------------------------------------------------
READY_BUSY_COMMAND                  = 0x01  # Poll ready/busy state
VERSION_COMMAND                     = 0x02  # Query bootloader version
READ_COMMAND                        = 0x10  # Read bytes from flash
PROGRAM_COMMAND                     = 0x20  # Write 256-byte page to flash
ERASE_COMMAND                       = 0x30  # Erase 4 KB flash sector
GO_TO_APPCODE_COMMAND               = 0x40  # Jump to application code
FLASH_SIZE_COMMAND                  = 0x50  # Query total flash size
READ_TRANSFER_CRC_COMMAND           = 0x60  # Read running transfer CRC
READ_FLASH_APP_CRC_COMMAND          = 0x70  # Read flash readback CRC for the application region
READ_FLASH_BOOTLOADER_CRC_COMMAND   = 0x71  # Read flash readback CRC for the bootloader region
SELFTEST_COMMAND                    = 0x80  # Run hardware self-tests
PUT_EXPERIMENT_INTO_UF2_COMMAND     = 0x81  # Boot EP into UF2 mode
SET_NETWORK_COMMAND                 = 0x90  # Temporary IP / PLCA node (RAM only)
ID_COMMAND                          = 0x91  # Unit identity text (bootloader v1.3.1+)
ACTIVATE_COMMAND                    = 0xA5  # Activate bootloader session
BOOTLOADER_UNLOCK_COMMAND           = 0xB0  # Unlock bootloader flash region

# ---------------------------------------------------------------------------
# Constants
# ---------------------------------------------------------------------------

# Must match BOOTLOADER_UNLOCK_MAGIC in definitions.h.
BOOTLOADER_UNLOCK_MAGIC = 0xB00710AD   # "bootload" mnemonic

FLASH_PAGE_SIZE             = 256       # RP2350 flash write granularity (bytes)
FLASH_SECTOR_SIZE           = 4096      # RP2350 flash erase granularity (bytes)
PICONETBOOT3_APPCODE_OFFSET = 131072    # 0x00020000 — start of application in flash
MAX_READ_BYTES              = 4096      # Maximum bytes per READ_COMMAND response

# Test names — index order must match selftest_run_all() in selftest.cpp.
SELFTEST_NAMES = [
    "camera_detect",
    "camera_io",
    "camera_data_bus",
    "rtc_detect",
    "rtc_info",
    "adc_detect",
    "adc_ep_current",
    "adc_cp_current",
    "adc_alert",
    "led_flash",
    "experiment_comms",
    "microsd_detect",
    "bmp585",          # PCB6049 only
    "psram",           # PCB6049 only
]


# ==================================================================================
def calculate_crc32(data):
    """
    Compute a CRC32 over data using the ISO-HDLC / zlib polynomial.
    Matches the firmware's crc32_feed() accumulator and Python binascii.crc32().
    Returns a 32-bit unsigned integer.
    """
    return binascii.crc32(data) & 0xFFFFFFFF


# ==================================================================================
def query_version(sock, ip, port):
    """
    Send VERSION_COMMAND and return the bootloader version as 'major.minor.patch',
    followed by the board (e.g. ' (board PCB6049)') when the bootloader reports it
    (v1.3.0 and later append the PCB number as a little-endian uint16).
    Returns None if the response is absent or malformed.
    """
    packet = struct.pack("<B", VERSION_COMMAND)
    sock.sendto(packet, (ip, port))
    try:
        data, _ = sock.recvfrom(8)
        if len(data) < 3:
            print(f"[-] Version response too short: got {len(data)} byte(s), expected 3.")
            return None
        version = f"{data[0]}.{data[1]}.{data[2]}"
        if len(data) >= 5:
            version += f" (board PCB{data[3] | (data[4] << 8)})"
        return version
    except socket.timeout:
        print("[-] Timeout waiting for version response.")
        return None


# ==================================================================================
def query_crc(sock, ip, port, command):
    """
    Send a CRC query command and return the 4-byte little-endian result as an integer.

    READ_TRANSFER_CRC_COMMAND   — CRC accumulated over all data received during
                                  the current programming session.
    READ_FLASH_APP_CRC_COMMAND  — flash readback CRC of the application region.
    READ_FLASH_BOOTLOADER_CRC_COMMAND — flash readback CRC of the bootloader region.

    Returns None on timeout or short response.
    """
    packet = struct.pack("<B", command)
    sock.sendto(packet, (ip, port))
    try:
        data, _ = sock.recvfrom(8)
        if len(data) < 4:
            print(f"[-] CRC response too short: got {len(data)} byte(s), expected 4.")
            return None
        return struct.unpack("<I", data[:4])[0]
    except socket.timeout:
        print("[-] Timeout waiting for CRC response.")
        return None


# ==================================================================================
def put_experiment_processor_into_UF2_boot(sock, ip, port, command):
    """
    Command the Coprocessor to power on the Experiment Processor and boot it
    into UF2 bootloader mode so its firmware can be updated over USB.
    No response is expected from this command.
    """
    packet = struct.pack("<B", command)
    sock.sendto(packet, (ip, port))


# ==================================================================================
def query_id(sock, ip, port):
    """
    Send ID_COMMAND and return the board's identity line, for example
    "id=847954 uid=0CD40B290F847954 board=PCB6019 bl=1.3.1 mac=0A:29:0F:84:79:55 jedec=EF4015".
    id is the MicroLab ID the simulator shows. Returns None on no reply or on an
    empty reply (bootloaders before v1.3.1 don't know the command).
    """
    sock.sendto(struct.pack("<B", ID_COMMAND), (ip, port))
    try:
        data, _ = sock.recvfrom(256)
    except socket.timeout:
        print("[-] Timeout waiting for ID response.")
        return None
    if not data:
        print("[-] Empty ID reply: the bootloader is older than v1.3.1.")
        return None
    return data.decode(errors="replace")


# ==================================================================================
def run_self_test(sock, ip, port):
    """
    Send SELFTEST_COMMAND and print the formatted self-test log returned by the
    firmware.  The self-test suite takes approximately 15-20 seconds, so the
    socket timeout is raised to 30 seconds for this call.
    """
    packet = struct.pack("<B", SELFTEST_COMMAND)
    sock.sendto(packet, (ip, port))
    sock.settimeout(30)
    try:
        data, _ = sock.recvfrom(2048)
        print(data.decode(errors="replace"), end="")
    except socket.timeout:
        print("[-] Timeout waiting for self test response.")
    finally:
        sock.settimeout(1.5)


# ==================================================================================
def get_bootloader_status(sock, ip, port):
    """
    Poll the bootloader ready/busy state via READY_BUSY_COMMAND.

    Returns 1 (ready), 0 (busy), or None if the target is unresponsive.
    Uses a 3-attempt retry loop to absorb transient packet loss that can
    occur while the RP2350 has interrupts disabled during a flash write.
    """
    packet = struct.pack("<B", READY_BUSY_COMMAND)
    for retry in range(3):
        try:
            sock.sendto(packet, (ip, port))
            data, _ = sock.recvfrom(10)
            if data:
                return data[0]
        except socket.timeout:
            time.sleep(0.002)
            continue
    return None


# ==================================================================================
def program_pages(sock, ip, port, bin_data, start_address):
    """
    Stream a binary image to flash one 256-byte page at a time.

    Parameters:
        bin_data      — padded binary image (length must be a multiple of FLASH_PAGE_SIZE).
        start_address — flash byte address of the first page.
                        Use PICONETBOOT3_APPCODE_OFFSET for normal application flash.
                        Use 0 for bootloader update (requires prior --unlockbootloader).

    The firmware auto-erases each 4 KB sector when it receives the first
    sector-aligned page address within that sector.

    Each page's acknowledgement is checked: the firmware returns a 1-byte error
    (0x01) if a bootloader-region write is attempted without the unlock flag set.
    This gives an immediate, actionable error rather than a silent failure.

    Returns True on success, False on communication loss or firmware rejection.
    """
    bin_size  = len(bin_data)
    num_pages = bin_size // FLASH_PAGE_SIZE

    print(f"[*] Writing {num_pages} pages to 0x{start_address:08X}...")

    for page_idx in range(num_pages):
        offset  = page_idx * FLASH_PAGE_SIZE
        address = start_address + offset
        chunk   = bin_data[offset : offset + FLASH_PAGE_SIZE]

        while True:
            status = get_bootloader_status(sock, ip, port)
            if status is None:
                print("\n[!] Lost communication with target. Aborting.")
                return False
            if status == 1:
                break
            time.sleep(0.010)

        header = struct.pack("<B I H", PROGRAM_COMMAND, address, FLASH_PAGE_SIZE)
        sock.sendto(header + chunk, (ip, port))

        try:
            ack, _ = sock.recvfrom(16)
            if len(ack) > 0 and ack[0] == 0x01:
                print(f"\n[!] Firmware rejected write at 0x{address:08X}.")
                if start_address == 0:
                    print("[!] Run --unlockbootloader first, then immediately run -f file.bin -b.")
                return False
        except socket.timeout:
            pass   # empty ack (success) or lost ack — ready-poll handles pacing

        print("|", end="", flush=True)
        time.sleep(0.006)

    print()
    return True


# ==================================================================================
def unlock_bootloader(sock, ip, port):
    """
    Send BOOTLOADER_UNLOCK_COMMAND with the 4-byte magic payload.

    The firmware sets an unlock flag that permits subsequent PROGRAM and ERASE
    commands to target the bootloader flash region (address < 0x00020000).
    The flag is cleared by any command other than READY_BUSY_COMMAND or a
    bootloader-region PROGRAM_COMMAND, so the -b programming session must
    follow immediately after --unlockbootloader.

    Returns True if the firmware responds with 0x01 (unlock accepted),
    False on magic mismatch or timeout.
    """
    packet = struct.pack("<B I", BOOTLOADER_UNLOCK_COMMAND, BOOTLOADER_UNLOCK_MAGIC)
    sock.sendto(packet, (ip, port))
    try:
        data, _ = sock.recvfrom(4)
        return len(data) >= 1 and data[0] == 0x01
    except socket.timeout:
        return False


# ==================================================================================
def set_network(sock, ip, port, new_ip, node, mask, gw, max_nodes):
    """
    Send SET_NETWORK_COMMAND. The board answers 0x01 (accepted) or 0x00 (rejected)
    from its current address, then switches to the new settings. They are kept in
    RAM only: a carrier reset or power cycle returns the board to its EEPROM settings.
    Returns True if the board accepted and then answers on the new address.
    """
    try:
        packet = (struct.pack("<B", SET_NETWORK_COMMAND) + socket.inet_aton(new_ip) +
                  socket.inet_aton(mask) + socket.inet_aton(gw) + struct.pack("<BB", node, max_nodes))
    except OSError:
        print("[!] Invalid IP, mask or gateway.")
        return False
    sock.sendto(packet, (ip, port))
    try:
        data, _ = sock.recvfrom(4)
    except socket.timeout:
        print("[-] Timeout waiting for set-network response.")
        return False
    if not data or data[0] != 0x01:
        print("[!] Board rejected the settings (node ID 1-254 and below max nodes, valid mask, "
              "host address not 0/broadcast, gateway in the subnet).")
        return False
    print(f"[+] Accepted. Board switching to {new_ip} (node {node}/{max_nodes}).")
    time.sleep(1.0)
    for _ in range(5):
        sock.sendto(struct.pack("<B", ACTIVATE_COMMAND), (new_ip, port))
        try:
            data, _ = sock.recvfrom(1024)
            print(f"[+] Board answers on {new_ip}: {data.rstrip(bytes([0])).decode(errors='ignore')}")
            return True
        except socket.timeout:
            continue
    print(f"[!] Board accepted but does not answer on {new_ip}.")
    return False


# ==================================================================================
def main():
    parser = argparse.ArgumentParser(
        description="""MicroLab picoNetboot3 10BASE-T1S UDP bootloader client.
                        Communicates with the picoNetboot3 bootloader on the Coprocessor
                        to flash firmware, query status, run self-tests, and update the
                        bootloader itself."""
    )
    parser.add_argument(
        "-f", "--file", required=False,
        help="Path to the .bin file to program"
    )
    parser.add_argument(
        "-i", "--ip", required=True,
        help="Target IP address of the RP2350 Coprocessor board"
    )
    parser.add_argument(
        "-p", "--port", type=int, default=8888,
        help="Target UDP port number (default: 8888)"
    )
    parser.add_argument(
        "-b", "--bootloader", action="store_true",
        help=("Program -f file.bin into the bootloader flash region (address 0x00000000). "
              "Requires --unlockbootloader to have been run immediately beforehand.")
    )
    parser.add_argument(
        "--unlockbootloader", action="store_true",
        help=("Unlock the bootloader flash region for programming. "
              "Must be used alone (only -i and -p allowed). "
              "Run -f file.bin -b immediately after.")
    )
    parser.add_argument(
        "--setnet", metavar="NEW_IP",
        help=("Give the board a temporary IP address (RAM only; a carrier reset or power cycle "
              "restores the EEPROM settings). Use with --node. Must be used alone.")
    )
    parser.add_argument("--node", type=int, help="PLCA node ID for --setnet (1-254)")
    parser.add_argument("--mask", default="255.255.255.0", help="Netmask for --setnet")
    parser.add_argument("--gw", default="192.168.0.100", help="Gateway for --setnet")
    parser.add_argument("--maxnodes", type=int, default=25, help="PLCA max nodes for --setnet")
    parser.add_argument(
        "--crct", action="store_true",
        help="Query the transfer CRC accumulated over the last programming session"
    )
    parser.add_argument(
        "--crc-application", action="store_true",
        help="Query the flash readback CRC for the application region"
    )
    parser.add_argument(
        "--crc-bootloader", action="store_true",
        help="Query the flash readback CRC for the bootloader region"
    )
    parser.add_argument(
        "--go", action="store_true",
        help="Exit the bootloader and jump to the application code"
    )
    parser.add_argument(
        "-v", "--ver", action="store_true",
        help="Query and display the bootloader version"
    )
    parser.add_argument(
        "--id", action="store_true",
        help="Query the unit identity: MicroLab ID, chip ID, board, version, MAC (v1.3.1+)"
    )
    parser.add_argument(
        "--id-short", action="store_true",
        help="Print only the 6-character MicroLab ID (e.g. 847954) and nothing else. Must be used alone"
    )
    parser.add_argument(
        "--epboot", action="store_true",
        help="Power on the Experiment Processor and boot it into UF2 mode"
    )
    parser.add_argument(
        "--selftest", action="store_true",
        help="Run the full hardware self-test suite and display results"
    )

    args = parser.parse_args()

    # --unlockbootloader is exclusive — no other action flags allowed
    if args.unlockbootloader:
        other_actions = [args.file, args.bootloader, args.crct, args.crc_application,
                         args.crc_bootloader, args.go, args.ver, args.id, args.epboot, args.selftest]
        if any(other_actions):
            parser.error("--unlockbootloader must be used alone (only -i and -p are allowed with it).")

    # -b requires -f
    if args.bootloader and not args.file:
        parser.error("-b/--bootloader requires -f/--file.")

    # At least one action must be specified
    if args.setnet:
        if args.node is None:
            parser.error("--setnet requires --node.")
        if any([args.file, args.unlockbootloader, args.crct, args.crc_application,
                args.crc_bootloader, args.go, args.ver, args.id, args.epboot, args.selftest]):
            parser.error("--setnet must be used alone (with --node, --mask, --gw, --maxnodes).")

    if args.id_short and any([args.file, args.bootloader, args.unlockbootloader, args.crct,
                              args.crc_application, args.crc_bootloader, args.go, args.ver,
                              args.id, args.epboot, args.selftest, args.setnet]):
        parser.error("--id-short must be used alone (only -i and -p are allowed with it).")

    if args.id_short:
        # Quiet mode for scripts: stdout gets only the ID; errors go to stderr, exit 1.
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.settimeout(1.5)
        try:
            sock.sendto(struct.pack("<B", ACTIVATE_COMMAND), (args.ip, args.port))
            sock.recvfrom(1024)
            sock.sendto(struct.pack("<B", ID_COMMAND), (args.ip, args.port))
            data, _ = sock.recvfrom(256)
        except socket.timeout:
            print("no reply from the bootloader", file=sys.stderr)
            sys.exit(1)
        fields = dict(kv.split("=", 1) for kv in data.decode(errors="replace").split() if "=" in kv)
        if "id" not in fields:
            print("no ID in the reply (bootloader older than v1.3.1?)", file=sys.stderr)
            sys.exit(1)
        print(fields["id"])
        sys.exit(0)

    if not any([args.file, args.unlockbootloader, args.crct, args.crc_application,
                args.crc_bootloader, args.go, args.ver, args.id, args.epboot, args.selftest, args.setnet]):
        parser.error("Provide at least one action flag.")

    # ==========================================
    # File loading and padding
    # ==========================================
    bin_data = None
    bin_size = 0

    if args.file:
        if not os.path.exists(args.file):
            print(f"[!] Error: File '{args.file}' not found.")
            sys.exit(1)

        with open(args.file, "rb") as f:
            bin_data = f.read()

        bin_size = len(bin_data)
        print(f"[*] Loaded '{args.file}' ({bin_size} bytes).")

        remainder = bin_size % FLASH_PAGE_SIZE
        if remainder != 0:
            padding_needed = FLASH_PAGE_SIZE - remainder
            bin_data += b"\xFF" * padding_needed
            print(f"[*] Padded binary with {padding_needed} bytes to align with FLASH_PAGE_SIZE.")
            bin_size = len(bin_data)

        crc32 = calculate_crc32(bin_data)
        print(f"[*] CRC32 of padded binary: 0x{crc32:08X}")

    # ==========================================
    # Setup UDP socket (1.5 s default timeout)
    # ==========================================
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(1.5)

    # ==========================================
    # Activate bootloader session (always required)
    # ==========================================
    activate_packet = struct.pack("<B", ACTIVATE_COMMAND)
    sock.sendto(activate_packet, (args.ip, args.port))
    try:
        response, _ = sock.recvfrom(1024)
        print(f"[+] Activation response from target: {response.decode(errors='ignore')}")
    except socket.timeout:
        print("[!] Activation timeout. Target not responding. Aborting.")
        sys.exit(1)

    if args.setnet:
        ok = set_network(sock, args.ip, args.port, args.setnet, args.node,
                         args.mask, args.gw, args.maxnodes)
        sys.exit(0 if ok else 1)

    if args.ver:
        version = query_version(sock, args.ip, args.port)
        if version:
            print(f"[+] Bootloader version: {version}")

    if args.id:
        ident = query_id(sock, args.ip, args.port)
        if ident is None:
            sys.exit(1)
        print(f"[+] Unit: {ident}")

    # ==========================================
    # Bootloader unlock (step 1 of 2 for BL update)
    # ==========================================
    if args.unlockbootloader:
        print("[*] Sending bootloader unlock command...")
        if unlock_bootloader(sock, args.ip, args.port):
            print("[+] Bootloader region unlocked.")
            print("[*] Run '-f bootloader.bin -b' immediately to program the bootloader.")
        else:
            print("[!] Unlock failed (wrong magic or no response).")
            sys.exit(1)
        sys.exit(0)

    # ==========================================
    # Flash programming (-f, with optional -b for bootloader region)
    # ==========================================
    if args.file:
        if args.bootloader:
            start_address = 0
        else:
            start_address = PICONETBOOT3_APPCODE_OFFSET

        print(f"[*] Programming to 0x{start_address:08X}...")
        if not program_pages(sock, args.ip, args.port, bin_data, start_address):
            sys.exit(1)
        print(f"[+] Programming complete! {bin_size} bytes written.")
        if get_bootloader_status(sock, args.ip, args.port) != 1:
            print("[!] Warning: Programming finished but target state is abnormal.")

    # ==========================================
    # CRC queries
    # ==========================================
    if args.crct:
        crc = query_crc(sock, args.ip, args.port, READ_TRANSFER_CRC_COMMAND)
        if crc is not None:
            print(f"[*] Transfer CRC: 0x{crc:08X}")

    if args.crc_application:
        crc = query_crc(sock, args.ip, args.port, READ_FLASH_APP_CRC_COMMAND)
        if crc is not None:
            print(f"[*] Application flash CRC: 0x{crc:08X}")

    if args.crc_bootloader:
        crc = query_crc(sock, args.ip, args.port, READ_FLASH_BOOTLOADER_CRC_COMMAND)
        if crc is not None:
            print(f"[*] Bootloader flash CRC:  0x{crc:08X}")

    if args.epboot:
        print("[*] Putting EP into UF2 bootloader mode")
        put_experiment_processor_into_UF2_boot(sock, args.ip, args.port,
                                               PUT_EXPERIMENT_INTO_UF2_COMMAND)

    # ==========================================
    # Jump to application
    # ==========================================
    if args.go:
        print("[*] Starting Application Code...")
        sock.sendto(struct.pack("<B", GO_TO_APPCODE_COMMAND), (args.ip, args.port))

    # ==========================================
    # Self-test
    # ==========================================
    if args.selftest:
        print("[*] Running Self Test...")
        run_self_test(sock, args.ip, args.port)


if __name__ == "__main__":
    main()
