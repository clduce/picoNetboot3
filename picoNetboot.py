#!/usr/bin/env python3
import argparse
import binascii
import os
import socket
import struct
import sys
import time

# Command Codes matched to your firmware
READY_BUSY_COMMAND    = 0x01
VERSION_COMMAND       = 0x02
READ_COMMAND          = 0x10
PROGRAM_COMMAND       = 0x20
ERASE_COMMAND         = 0x30
GO_TO_APPCODE_COMMAND     = 0x40
FLASH_SIZE_COMMAND        = 0x50
READ_TRANSFER_CRC_COMMAND = 0x60
READ_FLASH_CRC_COMMAND    = 0x70
ACTIVATE_COMMAND          = 0xA5

FLASH_PAGE_SIZE = 256
# Hardcoded flash offset to match your bootloader configuration
PICONETBOOT3_APPCODE_OFFSET = 131072  # 0x00020000 (128 KB)

# ==================================================================================
def calculate_crc32(data):
    return binascii.crc32(data) & 0xFFFFFFFF


# ==================================================================================
def query_version(sock, ip, port):
    """Query the bootloader version and return it as a 'major.minor.patch' string."""
    packet = struct.pack("<B", VERSION_COMMAND)
    sock.sendto(packet, (ip, port))
    try:
        data, _ = sock.recvfrom(8)
        if len(data) < 3:
            print(f"[-] Version response too short: got {len(data)} byte(s), expected 3.")
            return None
        return f"{data[0]}.{data[1]}.{data[2]}"
    except socket.timeout:
        print("[-] Timeout waiting for version response.")
        return None


# ==================================================================================
def query_crc(sock, ip, port, command):
    """Send a CRC query command and return the 4-byte little-endian result."""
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
def get_bootloader_status(sock, ip, port):
    """
    Pings the target to check if it's ready or busy using little-endian formatting.
    Implements a 3-pass retry loop to absorb transient network drops while the 
    microcontroller is busy servicing high-priority flash routines.
    """
    packet = struct.pack("<B", READY_BUSY_COMMAND)
   
    
    for retry in range(3):
        try:
            sock.sendto(packet, (ip, port))
            data, _ = sock.recvfrom(10)
            if data:
                # print(f"[*] Busy Ready response received: {data[0]} ")
                return data[0]  # Returns 1 for ready, 0 for busy
        except socket.timeout:
            # Short wait to let network hardware buffers clear before retrying
            time.sleep(0.002)
            continue
    # print(f"[-] No response to READY_BUSY_COMMAND")       
    return None  # Return None only if the target is completely unresponsive


# ==================================================================================
def main():
    parser = argparse.ArgumentParser(
        description="picoNetboot3 10BASE-T1S UDP Flash Deployment Script"
    )
    parser.add_argument(
        "-f", "--file", required=False, help="Path to the application .bin file"
    )
    parser.add_argument(
        "-i", "--ip", required=True, help="Target IP address of the RP2350 board"
    )
    parser.add_argument(
        "-p",
        "--port",
        type=int,
        default=8888,
        help="Target UDP Port number (Default: 8888)",
    )
    parser.add_argument(
        "--crct", action="store_true",
        help="Query and display the transfer CRC from the last flash operation"
    )
    parser.add_argument(
        "--crcf", action="store_true",
        help="Query and display the flash readback CRC from the last flash operation"
    )
    parser.add_argument(
        "--go", action="store_true",
        help="Send GO_TO_APPCODE_COMMAND to jump to the application"
    )
    parser.add_argument(
        "-v", "--ver", action="store_true",
        help="Query and display the bootloader version"
    )

    args = parser.parse_args()

    if not args.file and not args.crct and not args.crcf and not args.go and not args.ver:
        parser.error("Provide -f/--file to flash, and/or --crct/--crcf to query CRCs.")

    # ==========================================
    # File loading and padding (only if -f)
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

        # Pad binary data to fit an exact multiple of FLASH_PAGE_SIZE (256 bytes)
        remainder = bin_size % FLASH_PAGE_SIZE
        if remainder != 0:
            padding_needed = FLASH_PAGE_SIZE - remainder
            bin_data += b"\xFF" * padding_needed    #add the padding to the data
            print(
                f"[*] Padded binary with {padding_needed} bytes to align with FLASH_PAGE_SIZE."
            )
            bin_size = len(bin_data)    #the updated size of the bin file

        crc32 = calculate_crc32(bin_data)
        print(f"[*] CRC32 of padded binary: 0x{crc32:08X}")

    # Setup standard UDP Socket with a 1.5-second timeout tracking responses
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(1.5)

    # ==========================================
    # Activate bootloader (always required)
    # ==========================================
    activate_packet = struct.pack("<B", ACTIVATE_COMMAND)
    sock.sendto(activate_packet, (args.ip, args.port))

    try:
        response, _ = sock.recvfrom(1024)
        print(f"[+] Activation response from target: {response.decode(errors='ignore')}")
    except socket.timeout:
        print("[!] Activation timeout. Target not responding. Aborting.")
        sys.exit(1)

    if args.ver:
        version = query_version(sock, args.ip, args.port)
        if version:
            print(f"[+] Bootloader version: {version}")

    # ==========================================
    # Step 1: Stream Data using PROGRAM_COMMAND
    # ==========================================
    if args.file:
        current_flash_address = PICONETBOOT3_APPCODE_OFFSET
        bytes_sent = 0

        print(f"[*] Programming bin file starting at address 0x{current_flash_address:08X}...")

        # Process binary data page-by-page (256-byte chunks)
        while bytes_sent < bin_size:
            # Check if the bootloader is ready to receive
            status = get_bootloader_status(sock, args.ip, args.port)

            if status is None:
                print("\n[!] Lost communication with target board. Aborting.")
                sys.exit(1)
            if status != 1:
                # Relax the polling rate slightly when the board reports busy
                time.sleep(0.010)
                continue

            # Cut out a 256-byte page frame
            chunk = bin_data[bytes_sent : bytes_sent + FLASH_PAGE_SIZE]
            chunk_len = len(chunk)

            # Pack header parameters using LITTLE-ENDIAN (<) to match RP2350 native alignment
            # Command (1 byte) + Address (4 bytes) + Length (2 bytes) + Payload Data
            header = struct.pack("<B I H", PROGRAM_COMMAND, current_flash_address, chunk_len)
            program_packet = header + chunk

            # print a progress bar
            print(f"|", end="")
            sys.stdout.flush()

            sock.sendto(program_packet, (args.ip, args.port))
            # Drain the empty acknowledgment the firmware sends back via endPacket(),
            # so it doesn't get picked up by the next get_bootloader_status() call.
            try:
                sock.recvfrom(16)
            except socket.timeout:
                pass  # lost ack is fine; ready-poll handles pacing

            bytes_sent += chunk_len
            current_flash_address += chunk_len
            

            # Pacing window: Gives the microcontroller enough time to safely complete
            # its high-priority flash write operation, exit its critical timing block,
            # restore core interrupts, and catch up on backlogged 10BASE-T1S network packets.
            # Writing a page of 256 bytes takes around 2-3ms, so give a bit extra
            time.sleep(0.006)

        
        print(f"\n[+] Programming complete! {bytes_sent} bytes sent.")
        
        if get_bootloader_status(sock, args.ip, args.port) != 1:
            print("[!] Warning: Programming finished but target state is abnormal.")

    # ==========================================
    # Step 2: CRC queries
    # ==========================================
    if args.crct:
        crc = query_crc(sock, args.ip, args.port, READ_TRANSFER_CRC_COMMAND)
        if crc is not None:
            print(f"[*] CRC on received data: 0x{crc:08X}")

    if args.crcf:
        crc = query_crc(sock, args.ip, args.port, READ_FLASH_CRC_COMMAND)
        if crc is not None:
            print(f"[*] CRC on FLASH memory : 0x{crc:08X}")

    # ==========================================
    # Step 3: Jump to application
    # ==========================================
    if args.go:
        print("[*] Starting Application Code...")
        sock.sendto(struct.pack("<B", GO_TO_APPCODE_COMMAND), (args.ip, args.port))


if __name__ == "__main__":
    main()
