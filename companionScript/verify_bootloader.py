#!/usr/bin/env python3
"""
verify_bootloader.py: release verification of the picoNetboot3 UDP protocol and
the picoNetboot.py companion script, on a MicroLab in a carrier slot.

Runs every UDP command against one board and records PASS / FAIL / INFO for each
check, then writes a JSON and a Markdown report.

Bench requirements (see setups/swd-uart/generated/summary.md):
  - route to the T1S network (192.168.0.0/24 via the carrier Pi)
  - setup scripts for carrier reset/NetBoot (PI_PORT) and UART capture (PROBE_SERIAL)
  - the board powered and recoverable over SWD (the bootloader self-update test
    rewrites the bootloader)

Usage:
  verify_bootloader.py --target p0|p1 --bl-release bl-1.3.0.bin --bl-test bl-1.3.1.bin \
                       --app-a iss-cp-230.bin --app-b iss-cp-231.bin [--skip ...]

Phases (in order): session, read, protect, app, erase, bootloader, robust, selftest.
"""

import argparse
import binascii
import datetime
import json
import os
import re
import socket
import struct
import subprocess
import sys
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
COMPANION = os.path.join(HERE, "picoNetboot.py")
SETUP_SCRIPTS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "setups", "swd-uart", "scripts"))
LOG_DIR = os.path.normpath(os.path.join(SETUP_SCRIPTS, "..", "logs"))

TARGETS = {
    "p0": {"ip": "192.168.0.104", "pi_port": "0", "probe": "E6647C740336382C", "pcb": 6019},
    "p1": {"ip": "192.168.0.105", "pi_port": "1", "probe": "9FB7FD5B9710C4B8", "pcb": 6049},
}

UDP_PORT = 8888
PAGE = 256
SECTOR = 4096
APP_OFFSET = 0x20000
MAX_READ = 4096          # firmware limit per READ_COMMAND
READ_CHUNK = 1024        # used for bulk reads: replies over 1472 bytes don't arrive (MTU bug)
UNLOCK_MAGIC = 0xB00710AD

READY, VERSION, READ, PROGRAM, ERASE, GO = 0x01, 0x02, 0x10, 0x20, 0x30, 0x40
FLASH_SIZE, CRC_T, CRC_APP, CRC_BL, SELFTEST, ACTIVATE, UNLOCK = 0x50, 0x60, 0x70, 0x71, 0x80, 0xA5, 0xB0
SET_NETWORK = 0x90
ID = 0x91                                      # unit identity text (v1.3.1+)
SPARE_IP, SPARE_NODE = "192.168.0.123", 23     # unused in the network plan (.101-.122, fallback .124)

# Scratch sector for program/erase tests: 1 MB into flash, inside both 2 MB and 4 MB parts,
# well past the end of the app image.
SCRATCH_ADDR = 0x100000


def crc32(b):
    return binascii.crc32(b) & 0xFFFFFFFF


def pad(b, n=PAGE):
    r = len(b) % n
    return b + b"\xFF" * (n - r) if r else b


# ---------------------------------------------------------------------------
class Results:
    def __init__(self, target, args):
        self.target = target
        self.items = []
        self.meta = {"target": target, "started": datetime.datetime.now().isoformat(timespec="seconds"),
                     "args": {k: v for k, v in vars(args).items()}}

    def add(self, phase, name, status, detail=""):
        self.items.append({"phase": phase, "name": name, "status": status, "detail": str(detail)})
        mark = {"PASS": "  PASS ", "FAIL": "**FAIL*", "INFO": "  INFO ", "SKIP": "  SKIP "}[status]
        print(f"[{mark}] {phase:10s} {name}: {detail}", flush=True)

    def check(self, phase, name, ok, detail=""):
        self.add(phase, name, "PASS" if ok else "FAIL", detail)
        return ok

    def save(self):
        os.makedirs(LOG_DIR, exist_ok=True)
        stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
        base = os.path.join(LOG_DIR, f"verify-{self.target['name']}-{stamp}")
        self.meta["finished"] = datetime.datetime.now().isoformat(timespec="seconds")
        with open(base + ".json", "w") as f:
            json.dump({"meta": self.meta, "results": self.items}, f, indent=2)
        counts = {s: sum(1 for i in self.items if i["status"] == s) for s in ("PASS", "FAIL", "INFO", "SKIP")}
        with open(base + ".md", "w") as f:
            t = self.target
            f.write(f"# picoNetboot3 verification: {t['name'].upper()} (PCB{t['pcb']}, {t['ip']})\n\n")
            f.write(f"{self.meta['started']} to {self.meta['finished']}. "
                    f"PASS {counts['PASS']}, FAIL {counts['FAIL']}, INFO {counts['INFO']}, SKIP {counts['SKIP']}.\n\n")
            f.write("| Phase | Check | Result | Detail |\n|---|---|---|---|\n")
            for i in self.items:
                d = i["detail"].replace("|", "\\|").replace("\n", " ")
                f.write(f"| {i['phase']} | {i['name']} | {i['status']} | {d} |\n")
        print(f"\nReport: {base}.md\nTotals: {counts}")
        return counts


# ---------------------------------------------------------------------------
class Board:
    """Raw UDP client for picoNetboot3, plus bench helpers for one carrier slot."""

    def __init__(self, t):
        self.t = t
        self.ip = t["ip"]
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(1.5)
        self.env = dict(os.environ, PI_PORT=t["pi_port"], PROBE_SERIAL=t["probe"])

    # --- UDP ---------------------------------------------------------------
    def drain(self):
        self.sock.settimeout(0.05)
        try:
            while True:
                self.sock.recvfrom(8192)
        except (socket.timeout, BlockingIOError):
            pass
        finally:
            self.sock.settimeout(1.5)

    def send(self, payload):
        self.sock.sendto(payload, (self.ip, UDP_PORT))

    def xfer(self, payload, timeout=1.5, retries=3):
        """Send and wait for one reply. Returns bytes (possibly empty) or None on timeout.
        Only retries commands that are safe to repeat."""
        for _ in range(retries):
            self.drain()
            self.send(payload)
            self.sock.settimeout(timeout)
            try:
                data, _ = self.sock.recvfrom(8192)
                return data
            except socket.timeout:
                continue
            finally:
                self.sock.settimeout(1.5)
        return None

    def once(self, payload, timeout=1.5):
        return self.xfer(payload, timeout=timeout, retries=1)

    def activate(self):
        return self.xfer(bytes([ACTIVATE]))

    def version(self):
        v = self.xfer(bytes([VERSION]))
        return v

    def ready(self):
        r = self.xfer(bytes([READY]))
        return r[0] if r else None

    def wait_ready(self, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            r = self.ready()
            if r == 1:
                return True
            time.sleep(0.01)
        return False

    def read(self, addr, n):
        return self.xfer(struct.pack("<BIH", READ, addr, n))

    def read_range(self, addr, n):
        out = bytearray()
        while len(out) < n:
            k = min(READ_CHUNK, n - len(out))
            d = self.read(addr + len(out), k)
            if d is None or len(d) != k:
                raise IOError(f"read 0x{addr + len(out):08X}+{k} returned {None if d is None else len(d)} bytes")
            out += d
        return bytes(out)

    def crc(self, cmd):
        d = self.xfer(bytes([cmd]))
        return struct.unpack("<I", d[:4])[0] if d and len(d) >= 4 else None

    def program_page(self, addr, data):
        """One PROGRAM command. Returns the ack bytes (b'' = accepted) or None on timeout."""
        assert len(data) == PAGE
        if not self.wait_ready():
            return None
        return self.once(struct.pack("<BIH", PROGRAM, addr, PAGE) + data, timeout=0.5)

    def erase_sector(self, sector):
        if not self.wait_ready():
            return None
        return self.once(struct.pack("<BH", ERASE, sector), timeout=0.5)

    def unlock(self, magic=UNLOCK_MAGIC, raw=None):
        d = self.once(raw if raw is not None else struct.pack("<BI", UNLOCK, magic))
        return d[0] if d else None

    def ping(self, timeout_s=20):
        end = time.time() + timeout_s
        while time.time() < end:
            if subprocess.run(["ping", "-c1", "-W1", self.ip], capture_output=True).returncode == 0:
                return True
        return False

    # --- bench scripts -----------------------------------------------------
    def script(self, name, *args, timeout=120):
        p = subprocess.run([os.path.join(SETUP_SCRIPTS, name), *args], env=self.env,
                           capture_output=True, text=True, timeout=timeout)
        return p.returncode, p.stdout + p.stderr

    def uart_start(self, seconds):
        """Start a UART capture in the background. Returns the Popen; call uart_log() after."""
        return subprocess.Popen([os.path.join(SETUP_SCRIPTS, "uart-capture.sh"), str(seconds)],
                                env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    @staticmethod
    def uart_log(proc):
        out, _ = proc.communicate()
        m = re.search(r"-> (\S+\.log)", out)
        if m and os.path.exists(m.group(1)):
            with open(m.group(1), errors="replace") as f:
                return f.read()
        return out

    def to_bootloader(self):
        """NetBoot on + reset, then wait until the bootloader answers activation."""
        rc, out = self.script("bootloader-mode.sh")
        if rc != 0:
            return False, out
        if not self.ping(20):
            return False, "no ping after reset"
        return self.activate() is not None, "activation"

    def companion(self, *args, timeout=300):
        t0 = time.time()
        p = subprocess.run([sys.executable, COMPANION, "-i", self.ip, *args],
                           capture_output=True, text=True, timeout=timeout)
        return p.returncode, p.stdout + p.stderr, time.time() - t0

    def app_info(self):
        try:
            with urllib.request.urlopen(f"http://{self.ip}/api/getInfo.json", timeout=5) as r:
                return json.loads(r.read().decode(errors="replace"))
        except Exception as e:
            return {"error": str(e)}


def mac_from_uid(uid_hex):
    """The app's (and from v1.3.1 the bootloader's) MAC: chip ID bytes 2..7,
    unicast, locally administered, last bit flipped."""
    b = bytes.fromhex(uid_hex)
    m = bytearray(b[2:8])
    m[0] = (m[0] & ~0x01 & 0xFF) | 0x02
    m[5] ^= 0x01
    return ":".join(f"{x:02X}" for x in m)


def parse_id(text):
    """'id=847954 uid=... board=PCB6019 ...' -> dict"""
    return dict(kv.split("=", 1) for kv in text.split() if "=" in kv)


def parse_hex(label, text):
    m = re.search(label + r"\s*0x([0-9A-Fa-f]{8})", text)
    return int(m.group(1), 16) if m else None


# ---------------------------------------------------------------------------
def phase_session(b, R, exp_ver, pcb):
    P = "session"
    ok, why = b.to_bootloader()  # activates as the last step; re-test pre-activation below
    if not R.check(P, "reset into bootloader (carrier NetBoot + reset)", ok, why):
        return False
    # Pre-activation: reset again, then send VERSION before ACTIVATE.
    b.script("reset.sh")
    if b.ping(20):
        time.sleep(0.5)
        v = b.xfer(bytes([VERSION]), retries=2)
        R.check(P, "commands ignored before ACTIVATE", v is None,
                "no reply" if v is None else f"replied {v.hex()}")
    else:
        R.add(P, "commands ignored before ACTIVATE", "FAIL", "no ping after reset")
    a = b.activate()
    R.check(P, "ACTIVATE reply", a is not None and a.rstrip(b"\x00") == b"picoNetboot3",
            repr(a))
    if a is not None and a.endswith(b"\x00"):
        R.add(P, "ACTIVATE reply format", "INFO", "reply includes the C string terminator (13 bytes)")
    R.check(P, "READY_BUSY = 1 (idle)", b.ready() == 1)
    v = b.version()
    ok = v is not None and len(v) >= 5 and tuple(v[:3]) == exp_ver and (v[3] | v[4] << 8) == pcb
    R.check(P, "VERSION reply", ok,
            f"{v.hex() if v else None} -> {'.'.join(map(str, v[:3])) if v else '?'}"
            f" PCB{(v[3] | v[4] << 8) if v and len(v) >= 5 else '?'}")
    fs = b.xfer(bytes([FLASH_SIZE]))
    size = struct.unpack("<I", fs[:4])[0] if fs and len(fs) >= 4 else None
    R.check(P, "FLASH_SIZE reply = 2 MB (RP2354)", size == 2 * 1024 * 1024,
            f"{size} bytes (compile-time PICO_FLASH_SIZE_BYTES)")
    # Companion script -v
    rc, out, _ = b.companion("-v")
    R.check(P, "picoNetboot.py -v", rc == 0 and f"PCB{pcb}" in out and ".".join(map(str, exp_ver)) in out,
            " / ".join(l for l in out.splitlines() if "version" in l.lower()) or out.strip()[-120:])
    # Unit identity (ID_COMMAND 0x91, v1.3.1+)
    raw = b.xfer(bytes([ID]))
    text = raw.decode(errors="replace") if raw else ""
    f = parse_id(text)
    R.add(P, "ID reply", "INFO", text or repr(raw))
    uid = f.get("uid", "")
    R.check(P, "ID: uid is 16 hex digits", re.fullmatch(r"[0-9A-F]{16}", uid) is not None, uid)
    R.check(P, "ID: id == last 6 hex digits of the chip ID (simulator microlabId)",
            len(uid) == 16 and f.get("id") == uid[-6:], f"{f.get('id')} vs {uid[-6:]}")
    R.check(P, f"ID: board == PCB{pcb}", f.get("board") == f"PCB{pcb}", f.get("board"))
    R.check(P, "ID: bl == release version", f.get("bl") == ".".join(map(str, exp_ver)), f.get("bl"))
    R.check(P, "ID: mac == app formula from the chip ID",
            len(uid) == 16 and f.get("mac") == mac_from_uid(uid),
            f"{f.get('mac')} vs {mac_from_uid(uid) if len(uid) == 16 else '?'}")
    R.check(P, "ID: jedec == EF4015 (2 MB)", f.get("jedec") == "EF4015", f.get("jedec"))
    b.uid = uid if len(uid) == 16 else None
    rc, out, _ = b.companion("--id")
    R.check(P, "picoNetboot.py --id", rc == 0 and text != "" and text in out,
            next((l for l in out.splitlines() if "Unit:" in l), out.strip()[-120:]))
    return True


def phase_read(b, R, bl_release):
    P = "read"
    d = b.read(0, 1)
    R.check(P, "READ 1 byte", d is not None and len(d) == 1 and d == bl_release[:1], d.hex() if d else d)
    d = b.read(0, MAX_READ)
    R.check(P, "READ 4096 bytes (max)", d is not None and d == bl_release[:MAX_READ],
            f"{len(d) if d else None} bytes")
    largest = 0
    for n in (1024, 1400, 1472, 1473, 1500, 2048):
        d = b.read(0, n)
        if d is not None and len(d) == n:
            largest = n
    R.add(P, "largest READ reply received", "INFO",
          f"{largest} bytes (1472 = UDP payload in one 1500-byte frame)")
    for n in (0, MAX_READ + 1):
        d = b.read(0, n)
        R.check(P, f"READ length {n} rejected", not d, "no data" if not d else f"{len(d)} bytes")
    d = b.once(bytes([READ, 0, 0]))
    R.check(P, "READ truncated packet ignored", not d, "no data" if not d else f"{len(d)} bytes")
    try:
        bl = b.read_range(0, len(bl_release))
        same = bl == bl_release
        R.check(P, "bootloader flash == release build", same,
                f"{len(bl)} bytes, CRC 0x{crc32(bl):08X} vs build 0x{crc32(bl_release):08X}")
        lo, hi = b.read(0, 256), b.read(0x200000, 256)
        R.check(P, "no flash alias readable at 0x200000 (2 MB part)", lo != hi,
                "0x200000 mirrors 0x000000: a PROGRAM at 0x200000 would overwrite the bootloader "
                "without unlock" if lo == hi else "different")
        across = b.read(APP_OFFSET - 128, 256)
        chunks = b.read_range(APP_OFFSET - 128, 128) + b.read_range(APP_OFFSET, 128)
        R.check(P, "READ across 0x20000 boundary consistent", across == chunks)
        s31 = b.read_range(0x1F000, SECTOR)
        R.add(P, "bootloader sector 31 (0x1F000)", "INFO",
              "blank" if s31 == b"\xFF" * SECTOR else
              "holds bootloader code (the image reaches past 0x1F000); the erase-protection test "
              "restores it if an erase gets through")
        return same, True
    except IOError as e:
        R.add(P, "bulk READ", "FAIL", e)
        return False, False


def phase_crc_initial(b, R):
    P = "read"
    vals = {n: b.crc(c) for n, c in (("transfer", CRC_T), ("app", CRC_APP), ("bootloader", CRC_BL))}
    R.add(P, "CRC commands before any PROGRAM", "INFO",
          ", ".join(f"{k}=0x{v:08X}" if v is not None else f"{k}=no reply" for k, v in vals.items())
          + " (CRCs cover only the last image programmed this session)")


def phase_backup(b, R, apps, n):
    P = "read"
    try:
        data = b.read_range(APP_OFFSET, n)
    except IOError as e:
        R.add(P, "app region backup", "FAIL", e)
        return None
    path = os.path.join(LOG_DIR, f"app-backup-{b.t['name']}-{datetime.datetime.now():%Y%m%d-%H%M%S}.bin")
    with open(path, "wb") as f:
        f.write(data)
    which = [name for name, img in apps.items() if data[:len(img)] == img]
    R.add(P, "app region backup", "INFO", f"{n} bytes -> {path}; matches: {which or 'neither test image'}")
    return which[0] if which else None


def phase_protect(b, R, bl_release, s31_blank):
    P = "protect"
    uart = b.uart_start(25)
    time.sleep(1.0)
    page1 = bl_release[0x100:0x200]          # identical bytes: a protection failure changes nothing
    ack = b.program_page(0x100, page1)
    R.check(P, "PROGRAM in bootloader region without unlock -> 0x01", ack == b"\x01",
            ack.hex() if ack else ack)
    # ERASE a bootloader sector without the unlock. Sector 31 is the last one; from v1.3.1
    # it holds bootloader code. The bootloader runs from RAM, so even if the erase got
    # through it keeps running, and the sector is rewritten below.
    s31_expected = (pad(bl_release) + b"\xFF" * SECTOR)[0x1F000:0x20000] if len(bl_release) > 0x1F000 \
        else b"\xFF" * SECTOR
    b.erase_sector(31)
    b.wait_ready()
    R.add(P, "ERASE bootloader sector 31 without unlock (sent)", "INFO", "see UART check below")
    R.check(P, "UNLOCK wrong magic -> 0x00", b.unlock(magic=0x12345678) == 0)
    R.check(P, "UNLOCK short packet -> 0x00", b.unlock(raw=bytes([UNLOCK, 0xAD])) == 0)
    R.check(P, "UNLOCK correct magic -> 0x01", b.unlock() == 1)
    b.version()                                # any other command must clear the unlock
    ack = b.program_page(0x100, page1)
    R.check(P, "unlock cleared by another command", ack == b"\x01", ack.hex() if ack else ack)
    # Out-of-range writes. Aimed at SCRATCH_ADDR + 2 MB, which on a 2 MB part aliases to the
    # scratch sector, never to the bootloader. A pattern placed in the scratch sector first
    # proves the write/erase was really refused: it must still be there afterwards.
    fs = b.xfer(bytes([FLASH_SIZE]))
    size = struct.unpack("<I", fs[:4])[0]
    pattern = bytes((i * 13 + 5) & 0xFF for i in range(PAGE))
    b.program_page(SCRATCH_ADDR, pattern)
    b.wait_ready()
    if b.read(SCRATCH_ADDR, PAGE) != pattern:
        R.add(P, "scratch pattern for out-of-range tests", "FAIL", "could not write the pattern")
    else:
        alias = SCRATCH_ADDR + 0x200000          # = 0x300000
        b.program_page(alias, b"\xFF" * PAGE)   # sector-aligned: would auto-erase the alias
        R.check(P, f"PROGRAM at 0x{alias:06X} (beyond 2 MB) refused",
                b.wait_ready() and b.read(SCRATCH_ADDR, PAGE) == pattern,
                f"flash size reply {size}")
        b.erase_sector(alias // SECTOR)
        R.check(P, f"ERASE sector {alias // SECTOR} (beyond 2 MB) refused",
                b.wait_ready() and b.read(SCRATCH_ADDR, PAGE) == pattern)
        b.erase_sector(SCRATCH_ADDR // SECTOR)  # clean up
        b.wait_ready()
    d = b.read(0x200000, 16)
    R.check(P, "READ at 0x200000 (beyond 2 MB) refused", not d,
            "no data" if not d else f"{len(d)} bytes (aliases 0x000000)")
    b.program_page(APP_OFFSET + 0x80, b"\xFF" * PAGE)
    R.check(P, "PROGRAM misaligned handled (board still ready)", b.wait_ready())
    log = Board.uart_log(uart)
    R.check(P, "UART: PROGRAM rejections logged", log.count("Bootloader write rejected") >= 2,
            f"{log.count('Bootloader write rejected')} x 'Bootloader write rejected'")
    R.check(P, "UART: bootloader ERASE rejected", "Bootloader sector erase rejected" in log)
    s31_now = b.read_range(0x1F000, SECTOR)
    if R.check(P, "bootloader sector 31 unchanged after the unprotected ERASE", s31_now == s31_expected):
        pass
    else:
        # Protection failed: put the sector back while the bootloader still runs from RAM.
        ok = b.unlock() == 1
        for off in range(0, SECTOR, PAGE):
            ok = ok and b.program_page(0x1F000 + off, s31_expected[off:off + PAGE]) == b"\x01" \
                and b.wait_ready()
        R.add(P, "sector 31 restored after failed protection", "INFO" if ok else "FAIL",
              "restored from the release image" if ok else "RESTORE FAILED: reflash over SWD")
    R.check(P, "UART: out-of-bounds/misaligned PROGRAM rejected",
            log.count("Out-of-bounds, misaligned") >= 2, f"{log.count('Out-of-bounds, misaligned')} x")
    R.check(P, "UART: ERASE out of range rejected", "Sector out of range" in log)
    if not log.strip() or "already open" in log:
        R.add(P, "UART capture", "FAIL", "capture did not run: " + log.strip()[:120])
    bl = b.read_range(0, len(bl_release))
    R.check(P, "bootloader unchanged after protection tests", bl == bl_release)


def program_app_with_companion(b, R, P, name, img, extra_label=""):
    file_crc = crc32(pad(img))
    rc, out, secs = b.companion("-f", img_path(name), "--crct", "--crc-application")
    t = parse_hex("Transfer CRC:", out)
    a = parse_hex("Application flash CRC:", out)
    R.check(P, f"picoNetboot.py -f {name}{extra_label}", rc == 0 and "Programming complete" in out,
            f"{secs:.1f} s, {len(pad(img)) // PAGE} pages, {len(pad(img)) / secs / 1024:.1f} KB/s")
    R.check(P, "transfer CRC == file CRC", t == file_crc,
            f"0x{t:08X} vs 0x{file_crc:08X}" if t is not None else "no CRC in output")
    R.check(P, "app flash CRC == file CRC", a == file_crc,
            f"0x{a:08X} vs 0x{file_crc:08X}" if a is not None else "no CRC in output")
    rb = b.read_range(APP_OFFSET, len(pad(img)))
    R.check(P, "app read-back == file", rb == pad(img))
    blc = b.crc(CRC_BL)
    R.add(P, "BOOTLOADER CRC after an app transfer", "INFO",
          f"0x{blc:08X} = CRC of flash 0..{len(pad(img))} (uses the last transfer's length)" if blc is not None
          else "no reply")
    return rc == 0 and t == file_crc and a == file_crc and rb == pad(img)


IMG_PATHS = {}


def img_path(name):
    return IMG_PATHS[name]


def go_and_check_app(b, R, P, expect_ver):
    uart = b.uart_start(20)
    time.sleep(1.0)
    rc, out, _ = b.companion("--go")
    R.check(P, "picoNetboot.py --go", rc == 0 and "Starting Application" in out)
    pinged = b.ping(20)
    R.check(P, "app answers ping after GO", pinged)
    info = b.app_info() if pinged else {}
    ver = info.get("version")
    R.check(P, f"app /api/getInfo.json version == {expect_ver}", ver == expect_ver, json.dumps(info)[:160])
    if pinged and getattr(b, "uid", None):
        try:
            with urllib.request.urlopen(f"http://{b.ip}/api/getBoardID.json", timeout=5) as resp:
                app_uid = "".join(f"{x:02X}" for x in json.loads(resp.read().decode()))
        except Exception as e:
            app_uid = f"error: {e}"
        R.check(P, "app chip ID == bootloader chip ID (same MicroLab ID and MAC)",
                app_uid == b.uid, f"app {app_uid} / bootloader {b.uid}")
    log = Board.uart_log(uart)
    if b.t["pcb"] == 6019:
        R.check(P, f"UART shows app version {expect_ver}", expect_ver in log,
                "found" if expect_ver in log else log[-200:])
    else:
        R.add(P, "UART app version", "INFO",
              "found" if expect_ver in log else "not on GPIO44 (app v2.3.x still prints on GPIO0)")
    return pinged and ver == expect_ver


def phase_app(b, R, apps, current):
    P = "app"
    first = "2.3.1" if current != "2.3.1" else "2.3.0"
    second = "2.3.0" if first == "2.3.1" else "2.3.1"
    for ver in (first, second):
        ok, why = b.to_bootloader()
        if not R.check(P, f"bootloader mode before {ver}", ok, why):
            return
        if program_app_with_companion(b, R, P, ver, apps[ver]):
            go_and_check_app(b, R, P, ver)


def phase_erase(b, R):
    P = "erase"
    ok, why = b.to_bootloader()
    if not R.check(P, "bootloader mode", ok, why):
        return
    pattern = bytes((i * 7 + 3) & 0xFF for i in range(PAGE))
    ack = b.program_page(SCRATCH_ADDR, pattern)
    b.wait_ready()
    d = b.read(SCRATCH_ADDR, PAGE)
    R.check(P, f"PROGRAM pattern at 0x{SCRATCH_ADDR:06X} (sector auto-erase)", d == pattern,
            f"ack={ack.hex() if ack else ack}")
    b.erase_sector(SCRATCH_ADDR // SECTOR)
    b.wait_ready()
    d = b.read_range(SCRATCH_ADDR, SECTOR)
    R.check(P, "ERASE sector -> all 0xFF", d == b"\xFF" * SECTOR)


def phase_bootloader(b, R, bl_release, bl_test, pcb, rel_ver, test_ver):
    P = "bl-update"
    for name, img, ver in (("bl-test", bl_test, test_ver), ("bl-release", bl_release, rel_ver)):
        ok, why = b.to_bootloader()
        if not R.check(P, f"bootloader mode before {name}", ok, why):
            return False
        rc, out, _ = b.companion("--unlockbootloader")
        R.check(P, "picoNetboot.py --unlockbootloader", rc == 0 and "unlocked" in out, out.strip()[-80:])
        file_crc = crc32(pad(img))
        rc, out, secs = b.companion("-f", IMG_PATHS[name], "-b", "--crct", "--crc-bootloader")
        t = parse_hex("Transfer CRC:", out)
        c = parse_hex("Bootloader flash CRC:", out)
        R.check(P, f"picoNetboot.py -f {name} -b", rc == 0 and "Programming complete" in out,
                f"{secs:.1f} s")
        R.check(P, "transfer CRC == file CRC", t == file_crc,
                f"0x{t:08X} vs 0x{file_crc:08X}" if t is not None else "none")
        R.check(P, "bootloader flash CRC == file CRC", c == file_crc,
                f"0x{c:08X} vs 0x{file_crc:08X}" if c is not None else "none")
        rb = b.read_range(0, len(pad(img)))
        R.check(P, "bootloader read-back == file", rb == pad(img))
        uart = b.uart_start(15)
        time.sleep(1.0)
        ok, why = b.to_bootloader()
        log = Board.uart_log(uart)
        vs = "v%d.%d.%d" % ver
        R.check(P, f"reboots into new bootloader (UART banner {vs})", vs in log and ok,
                "banner found" if vs in log else log[-200:])
        v = b.version()
        R.check(P, f"VERSION reports {'.'.join(map(str, ver))}",
                v is not None and tuple(v[:3]) == ver and (v[3] | v[4] << 8) == pcb,
                v.hex() if v else None)
    return True


def setnet_packet(ip, mask, gw, node, mx):
    return (bytes([SET_NETWORK]) + socket.inet_aton(ip) + socket.inet_aton(mask) +
            socket.inet_aton(gw) + bytes([node, mx]))


def answers(ip):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(1.0)
    for _ in range(3):
        s.sendto(bytes([ACTIVATE]), (ip, UDP_PORT))
        try:
            return s.recvfrom(64)[0].rstrip(b"\x00") == b"picoNetboot3"
        except socket.timeout:
            continue
    return False


def phase_setnet(b, R):
    P = "setnet"
    ok, why = b.to_bootloader()
    if not R.check(P, "bootloader mode", ok, why):
        return
    bad = [("node 0 (coordinator)", (SPARE_IP, "255.255.255.0", "192.168.0.100", 0, 25)),
           ("node = max nodes", (SPARE_IP, "255.255.255.0", "192.168.0.100", 25, 25)),
           ("non-contiguous mask", (SPARE_IP, "255.0.255.0", "192.168.0.100", SPARE_NODE, 25)),
           ("gateway outside subnet", (SPARE_IP, "255.255.255.0", "10.0.4.1", SPARE_NODE, 25)),
           ("broadcast address", ("192.168.0.255", "255.255.255.0", "192.168.0.100", SPARE_NODE, 25)),
           ("IP = gateway", ("192.168.0.100", "255.255.255.0", "192.168.0.100", SPARE_NODE, 25))]
    for name, a in bad:
        d = b.once(setnet_packet(*a))
        R.check(P, f"SET_NETWORK rejects {name}", d == b"\x00", d.hex() if d else d)
    d = b.once(bytes([SET_NETWORK, 192, 168, 0, 123]))
    R.check(P, "SET_NETWORK rejects short packet", d == b"\x00", d.hex() if d else d)
    R.check(P, "still on own address after rejections", b.version() is not None)

    rc, out, _ = b.companion("--setnet", SPARE_IP, "--node", str(SPARE_NODE))
    R.check(P, f"picoNetboot.py --setnet {SPARE_IP} --node {SPARE_NODE}",
            rc == 0 and f"answers on {SPARE_IP}" in out, out.strip().splitlines()[-1] if out.strip() else "")
    R.check(P, "own address silent after the switch", not answers(b.ip))

    uart = b.uart_start(14)
    time.sleep(1.5)
    rc, _ = b.script("reset.sh", "--swd")
    time.sleep(8)
    log = Board.uart_log(uart)
    R.check(P, "software (SWD) reset keeps the temporary address", answers(SPARE_IP) and not answers(b.ip),
            "UART: " + ("'from SET_NETWORK'" if "SET_NETWORK (temporary" in log else "source line not seen"))

    ok, why = b.to_bootloader()     # carrier reset: clears the hand-off block
    R.check(P, "carrier reset returns to the EEPROM address", ok and not answers(SPARE_IP), why)


def phase_robust(b, R, other_ip):
    P = "robust"
    ok, why = b.to_bootloader()
    if not R.check(P, "bootloader mode", ok, why):
        return
    b.drain()
    b.send(b"")
    time.sleep(0.2)
    R.check(P, "empty datagram: board still responds", b.ready() == 1)
    d = b.once(bytes([0x99]))
    R.add(P, "unknown command 0x99", "INFO", f"reply {d!r}")
    R.check(P, "unknown command: board still responds", b.ready() == 1)
    b.drain()
    b.send(bytes([VERSION]) + b"\x00" * 4300)
    time.sleep(0.3)
    R.check(P, "oversized datagram (4301 bytes): board still responds", b.version() is not None)
    # Lost/late replies: 200 version queries, count misses and RTT
    lost, rtts = 0, []
    for _ in range(200):
        t0 = time.time()
        if b.once(bytes([VERSION]), timeout=0.5) is None:
            lost += 1
        else:
            rtts.append((time.time() - t0) * 1000)
    R.check(P, "200 x VERSION over Wi-Fi -> Pi -> T1S", lost <= 2,
            f"lost {lost}, RTT median {sorted(rtts)[len(rtts) // 2]:.1f} ms, max {max(rtts):.1f} ms" if rtts else "all lost")
    rc, out, secs = subprocess_companion_bad_ip()
    R.check(P, "picoNetboot.py with no target: clean timeout", rc != 0 and "timeout" in out.lower(),
            f"exit {rc} after {secs:.1f} s")
    if other_ip:
        o = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        o.settimeout(1.5)
        misses = 0
        for i in range(50):
            for ip, s in ((b.ip, b.sock), (other_ip, o)):
                s.sendto(bytes([ACTIVATE if i == 0 else VERSION]), (ip, UDP_PORT))
                try:
                    s.recvfrom(64)
                except socket.timeout:
                    misses += 1
        R.check(P, f"alternate queries to both boards ({other_ip})", misses <= 2, f"{misses}/100 missed")


def subprocess_companion_bad_ip():
    t0 = time.time()
    p = subprocess.run([sys.executable, COMPANION, "-i", "192.168.0.199", "-v"],
                       capture_output=True, text=True, timeout=30)
    return p.returncode, p.stdout + p.stderr, time.time() - t0


def phase_selftest(b, R, pcb):
    P = "selftest"
    ok, why = b.to_bootloader()
    if not R.check(P, "bootloader mode", ok, why):
        return
    rc, out, secs = b.companion("--selftest", timeout=90)
    passes = out.count("[  PASS  ]")
    fails = [l.strip() for l in out.splitlines() if "[**FAIL**]" in l]
    R.check(P, "picoNetboot.py --selftest returned the log", rc == 0 and f"Board: PCB{pcb}" in out,
            f"{secs:.1f} s, {passes} PASS, {len(fails)} FAIL")
    uid = getattr(b, "uid", None)
    if uid:
        R.check(P, "self-test header shows the MicroLab ID", f"MicroLab ID {uid[-6:]}" in out, uid[-6:])
    has_new = "BMP585" in out or "PSRAM" in out
    if pcb == 6049:
        R.check(P, "PCB6049: BMP585 and PSRAM reported", "BMP585 reading" in out and "PSRAM detect" in out)
    else:
        R.check(P, "PCB6019: no BMP585/PSRAM lines", not has_new)
    for f in fails:
        R.add(P, "self-test FAIL line", "INFO", f)
    R.add(P, "self-test log", "INFO", " / ".join(l.strip() for l in out.splitlines() if l.startswith("[  ")))


# ---------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--target", choices=TARGETS, required=True)
    ap.add_argument("--bl-release", required=True, help="bootloader image the board should run at the end")
    ap.add_argument("--bl-test", required=True, help="temporary bootloader image for the self-update test")
    ap.add_argument("--release-version", default="1.3.1")
    ap.add_argument("--test-version", default=None,
                    help="version of the --bl-test image (default: release patch + 1)")
    ap.add_argument("--app-a", required=True, help="app image v2.3.0")
    ap.add_argument("--app-b", required=True, help="app image v2.3.1")
    ap.add_argument("--other-ip", default=None, help="second board for the alternating-traffic test")
    ap.add_argument("--skip", nargs="*", default=[],
                    choices=["protect", "app", "erase", "bootloader", "setnet", "robust", "selftest"])
    args = ap.parse_args()

    t = dict(TARGETS[args.target], name=args.target)
    b = Board(t)
    R = Results(t, args)
    rd = lambda p: open(p, "rb").read()
    bl_release, bl_test = rd(args.bl_release), rd(args.bl_test)
    apps = {"2.3.0": rd(args.app_a), "2.3.1": rd(args.app_b)}
    IMG_PATHS.update({"bl-release": args.bl_release, "bl-test": args.bl_test,
                      "2.3.0": args.app_a, "2.3.1": args.app_b})
    exp_ver = tuple(int(x) for x in args.release_version.split("."))
    test_ver = (tuple(int(x) for x in args.test_version.split(".")) if args.test_version
                else (exp_ver[0], exp_ver[1], exp_ver[2] + 1))

    try:
        if phase_session(b, R, exp_ver, t["pcb"]):
            bl_ok, s31_blank = phase_read(b, R, bl_release)
            phase_crc_initial(b, R)
            current = phase_backup(b, R, apps, 256 * 1024)
            if not bl_ok:
                R.add("read", "STOP", "FAIL", "bootloader on the board is not the release build; "
                      "write tests skipped")
            else:
                if "protect" not in args.skip:
                    phase_protect(b, R, bl_release, s31_blank)
                if "app" not in args.skip:
                    phase_app(b, R, apps, current)
                if "erase" not in args.skip:
                    phase_erase(b, R)
                if "bootloader" not in args.skip:
                    phase_bootloader(b, R, bl_release, bl_test, t["pcb"], exp_ver, test_ver)
                if "setnet" not in args.skip:
                    phase_setnet(b, R)
                if "robust" not in args.skip:
                    phase_robust(b, R, args.other_ip)
                if "selftest" not in args.skip:
                    phase_selftest(b, R, t["pcb"])
    except Exception as e:
        R.add("run", "unexpected error", "FAIL", repr(e))
    finally:
        # Leave the board in the bootloader, idle
        try:
            b.to_bootloader()
        except Exception:
            pass
        counts = R.save()
    sys.exit(1 if counts["FAIL"] else 0)


if __name__ == "__main__":
    main()
