"""A new robot over USB: plug it in, see it here, set it up (docs/bodies.md, "Over USB").

Chad, 25 Nov 2026: "the carpenter or the printer get themselves a stackchan. I want them to be able to
go: I connected it to my computer, saw it in soma, and now I got it set up." USB only: the robot is
plugged into the computer running Soma, and everything it needs goes down that cable in one flash.

- **Seeing it.** Any ESP32-S3 shows up with Espressif's USB id 303A (pyserial's list_ports), stock
  firmware or ours. That id is every S3, not a StackChan (Psycheion), so:
- **Checking it before wiping it.** esptool's flash-id reads the chip, its features, MAC and flash size
  and writes nothing. A CoreS3 is an ESP32-S3 with 16 MB of flash (and 8 MB of PSRAM, when the chip
  reports its embedded PSRAM). Anything else is "this doesn't look like a CoreS3", flashed only if the
  person says they're sure. A MAC that's already a body here is asked about before it's wiped.
- **Its identity, written with the firmware.** Everything that makes a robot yours is a few NVS keys:
  namespace "wifi" (ssid, password, ota_url: the voice server it checks in with), "soma" (token), and
  the launcher's first-run marker, "app_config" is_configed = 1.
  Soma builds that NVS partition already filled in (esp-idf-nvs-partition-gen) and writes it at 0x9000
  with the rest, so there's no SD card and no soma.yaml.
- **One flash:** bootloader, partition table, NVS, otadata, the app, the face assets, at the offsets in
  firmware/partitions.csv. Then it reboots, joins the Wi-Fi, and checks in with its own token.

Needs the optional extra: pip install "seren-soma[usb]" (esptool, pyserial, esp-idf-nvs-partition-gen).
"""
from __future__ import annotations

import asyncio
import csv
import io
import re
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Awaitable, Callable, Optional

ESPRESSIF_VID = 0x303A
NVS_OFFSET, NVS_SIZE = 0x9000, 0x4000
# firmware/partitions.csv and build/flash_args: where each piece goes.
BASE_FILES = {"bootloader.bin": 0x0, "partition-table.bin": 0x8000, "ota_data_initial.bin": 0xD000,
              "generated_assets.bin": 0xA00000}
APP_OFFSET = 0x20000
FLASH_ARGS = ["--flash-mode", "dio", "--flash-size", "16MB", "--flash-freq", "80m"]
LINUX_PERMISSION_FIX = ("Soma can't open the robot's USB port. On Linux that port belongs to root and the "
                        "'dialout' group. Starwright's Soma install adds a rule for Espressif's USB id (303A); "
                        "by hand: sudo usermod -aG dialout <the user Soma runs as>, then restart Soma.")


class UsbError(Exception):
    pass


def available() -> Optional[str]:
    """None if everything's here, else what's missing and how to get it."""
    missing = []
    for mod, dist in (("serial", "pyserial"), ("esptool", "esptool"),
                      ("esp_idf_nvs_partition_gen", "esp-idf-nvs-partition-gen")):
        try:
            __import__(mod)
        except ImportError:
            missing.append(dist)
    return None if not missing else f"missing {', '.join(missing)}: pip install \"seren-soma[usb]\""


def ports() -> list[dict]:
    """Every Espressif chip on USB. Its USB serial number is its MAC on an S3's own USB."""
    from serial.tools import list_ports
    out = []
    for p in list_ports.comports():
        if p.vid == ESPRESSIF_VID:
            out.append({"port": p.device, "vid": f"{p.vid:04X}", "pid": f"{p.pid:04X}" if p.pid else "",
                        "serial": p.serial_number or "", "description": p.description or ""})
    return out


# ── reading it without writing ──

@dataclass
class Probe:
    chip: str = ""
    features: list[str] = field(default_factory=list)
    mac: str = ""
    flash_mb: Optional[int] = None
    psram_mb: Optional[int] = None    # embedded PSRAM, if the chip reports any
    problems: list[str] = field(default_factory=list)

    @property
    def cores3(self) -> bool:
        return not self.problems

    def as_dict(self) -> dict:
        return {"chip": self.chip, "features": self.features, "mac": self.mac, "flash_mb": self.flash_mb,
                "psram_mb": self.psram_mb, "looks_like_cores3": self.cores3, "problems": self.problems}


def parse_probe(text: str) -> Probe:
    """esptool's flash-id banner (v4 'Chip is ...' or v5 'Chip type: ...')."""
    p = Probe()
    m = re.search(r"^(?:Chip type:\s*|Chip is\s+)(.+)$", text, re.M)
    p.chip = m.group(1).strip() if m else ""
    m = re.search(r"^Features:\s*(.+)$", text, re.M)
    p.features = [f.strip() for f in m.group(1).split(",")] if m else []
    m = re.search(r"^MAC:\s*([0-9a-fA-F:]{17})", text, re.M)
    p.mac = m.group(1).lower() if m else ""
    m = re.search(r"Detected flash size:\s*(\d+)MB", text)
    p.flash_mb = int(m.group(1)) if m else None
    m = re.search(r"Embedded PSRAM (\d+)MB", text)
    p.psram_mb = int(m.group(1)) if m else None
    if not p.chip.startswith("ESP32-S3"):
        p.problems.append(f"it's {p.chip or 'a chip esptool could not name'}, not an ESP32-S3")
    if p.flash_mb != 16:
        p.problems.append(f"it has {p.flash_mb or 'an unknown amount of'} MB of flash; a CoreS3 has 16")
    if p.psram_mb is not None and p.psram_mb != 8:
        p.problems.append(f"it reports {p.psram_mb} MB of PSRAM; a CoreS3 has 8")
    if not p.mac:
        p.problems.append("it didn't give its MAC")
    return p


# ── its identity ──

def nvs_csv(ssid: str, password: str, ota_url: str, token: str) -> str:
    """The NVS keys the firmware reads: Wi-Fi (SsidManager's "wifi" ssid/password), the voice server
    ("wifi" ota_url, as soma_config saves it) and the control token ("soma" token)."""
    for name, v in (("ssid", ssid), ("password", password), ("ota_url", ota_url), ("token", token)):
        if any(c in v for c in "\r\n\0"):
            raise UsbError(f"{name} can't have a line break in it")
    if not ssid.strip() or len(ssid) > 32:
        raise UsbError("the Wi-Fi network is 1 to 32 characters")
    if len(password) > 64:
        raise UsbError("a Wi-Fi password is at most 64 characters")
    buf = io.StringIO()
    w = csv.writer(buf, lineterminator="\n")
    w.writerow(["key", "type", "encoding", "value"])
    w.writerow(["wifi", "namespace", "", ""])
    w.writerow(["ssid", "data", "string", ssid])
    w.writerow(["password", "data", "string", password])
    w.writerow(["ota_url", "data", "string", ota_url])
    w.writerow(["soma", "namespace", "", ""])
    w.writerow(["token", "data", "string", token])
    # The StackChan launcher's own first-run marker (Hal::isAppConfiged, NVS "app_config"/"is_configed", a
    # u8 through Settings::SetBool). Without it a robot set up here boots into the stock first-run setup and
    # never starts the voice app: the first real setup, 30 Nov 2026, sat there with good Wi-Fi in its NVS.
    w.writerow(["app_config", "namespace", "", ""])
    w.writerow(["is_configed", "data", "u8", "1"])
    # And straight into the voice app at boot (hal_bridge.cc: NVS "xiaozhi"/"boot_ai", the setup app's "start
    # AI agent on boot"). Without it the robot stops at the launcher's app grid, and in this firmware the Wi-Fi
    # only comes up with the agent: the beta, 30 Nov 2026, sat at "waiting for an IP" with good Wi-Fi saved.
    w.writerow(["xiaozhi", "namespace", "", ""])
    w.writerow(["boot_ai", "data", "u8", "1"])
    return buf.getvalue()


Runner = Callable[[list[str], Callable[[str], None]], Awaitable[int]]


async def run(args: list[str], line: Callable[[str], None]) -> int:
    """A Python module in this interpreter, every output line handed to `line`."""
    proc = await asyncio.create_subprocess_exec(sys.executable, "-m", *args, stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.STDOUT)
    buf = b""
    while True:
        chunk = await proc.stdout.read(256)
        if not chunk:
            break
        buf += chunk
        *done, buf = re.split(rb"[\r\n]", buf)
        for raw in done:
            if raw.strip():
                line(raw.decode(errors="replace"))
    if buf.strip():
        line(buf.decode(errors="replace"))
    return await proc.wait()


async def nvs_image(csv_text: str, runner: Runner = run) -> bytes:
    with tempfile.TemporaryDirectory() as d:
        src, out = Path(d) / "nvs.csv", Path(d) / "nvs.bin"
        src.write_text(csv_text, encoding="utf-8")
        said: list[str] = []
        code = await runner(["esp_idf_nvs_partition_gen", "generate", str(src), str(out), hex(NVS_SIZE),
                             "--outdir", d], said.append)
        if code != 0 or not out.exists():
            raise UsbError("couldn't build the robot's settings: " + " ".join(said[-3:]))
        data = out.read_bytes()
    if len(data) != NVS_SIZE:
        raise UsbError(f"the settings came out {len(data)} bytes, not {NVS_SIZE}")
    return data


def _port_trouble(lines: list[str]) -> Optional[str]:
    text = "\n".join(lines)
    if re.search(r"Permission denied|PermissionError|Access is denied", text, re.I):
        return LINUX_PERMISSION_FIX if sys.platform.startswith("linux") else (
            "Soma can't open the robot's USB port: something else has it open (a serial monitor, another "
            "flash). Close it and try again.")
    if re.search(r"could not open port|No such file|FileNotFoundError", text, re.I):
        return "the robot's USB port went away: is it still plugged in?"
    if re.search(r"Failed to connect|No serial data received|Wrong boot mode", text, re.I):
        return ("the robot didn't answer on USB. Unplug it and plug it back in; if that doesn't do it, hold "
                "its reset button until the green light flickers, then try again.")
    return None


async def probe(port: str, runner: Runner = run) -> Probe:
    lines: list[str] = []
    code = await runner(["esptool", "--chip", "esp32s3", "-p", port, "flash-id"], lines.append)
    if code != 0:
        raise UsbError(_port_trouble(lines) or "esptool couldn't read it: " + " ".join(lines[-3:]))
    return parse_probe("\n".join(lines))


# ── the flash, as a job the page can watch ──

@dataclass
class Job:
    port: str
    body: str
    started: float = field(default_factory=time.time)
    state: str = "writing"      # writing, done, failed
    percent: float = 0.0
    log: list[str] = field(default_factory=list)
    error: Optional[str] = None

    def as_dict(self) -> dict:
        return {"port": self.port, "body": self.body, "started": self.started, "state": self.state,
                "percent": round(self.percent, 1), "log": self.log[-12:], "error": self.error}


def flash_command(port: str, images: list[tuple[int, Path]]) -> list[str]:
    cmd = ["esptool", "--chip", "esp32s3", "-p", port, "-b", "460800", "--before", "default-reset",
           "--after", "hard-reset", "write-flash", *FLASH_ARGS]
    for offset, path in sorted(images):
        cmd += [hex(offset), str(path)]
    return cmd


async def flash(job: Job, images: list[tuple[int, Path]], runner: Runner = run) -> None:
    """Write every image, keeping the job's percent and log current. Never raises: the job says how it went."""
    total = sum(p.stat().st_size for _, p in images) or 1
    done_before = {off: sum(p.stat().st_size for o, p in images if o < off) for off, _ in images}
    current = [0]

    def line(text: str) -> None:
        job.log.append(text)
        m = re.search(r"Writing at 0x([0-9a-fA-F]+)", text)
        if m:
            at = int(m.group(1), 16)
            current[0] = max((o for o, _ in images if o <= at), default=0)
        m = re.search(r"(\d{1,3}(?:\.\d+)?)\s*%", text)
        if m and current[0] in done_before:
            size = next(p.stat().st_size for o, p in images if o == current[0])
            job.percent = min(100.0, 100.0 * (done_before[current[0]] + size * float(m.group(1)) / 100) / total)

    try:
        code = await runner(flash_command(job.port, images), line)
    except Exception as e:  # noqa: BLE001
        job.state, job.error = "failed", f"couldn't start esptool: {e}"
        return
    if code == 0:
        job.state, job.percent = "done", 100.0
    else:
        job.state = "failed"
        job.error = _port_trouble(job.log) or "the flash stopped: " + " ".join(job.log[-3:])
