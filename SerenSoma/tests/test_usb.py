"""A new robot over USB: seen, checked before it's wiped, given its settings, flashed in one go."""
from __future__ import annotations

import asyncio
import json
import sys

import pytest
from aiohttp.test_utils import TestClient, TestServer

from seren_soma import firmware as fw
from seren_soma import usb, voice
from seren_soma.config import load_config

V5 = """esptool v5.6.0
Connected to ESP32-S3 on /dev/ttyACM0:
Chip type:          ESP32-S3 (QFN56) (revision v0.2)
Features:           Wi-Fi, BT 5 (LE), Dual Core + LP Core, 240MHz, Embedded PSRAM 8MB (AP_3v3)
Crystal frequency:  40MHz
USB mode:           USB-Serial/JTAG
MAC:                dc:54:75:aa:bb:cc

Manufacturer: c8
Device: 4018
Detected flash size: 16MB
Hard resetting via RTS pin..."""

V4 = """Chip is ESP32-S3 (QFN56) (revision v0.2)
Features: WiFi, BLE, Embedded PSRAM 8MB (AP_3v3)
MAC: dc:54:75:aa:bb:cc
Detected flash size: 16MB"""


def test_a_cores3_reads_as_one_in_either_esptools_words():
    for text in (V5, V4):
        p = usb.parse_probe(text)
        assert p.cores3, p.problems
        assert p.chip.startswith("ESP32-S3") and p.mac == "dc:54:75:aa:bb:cc" and p.flash_mb == 16 and p.psram_mb == 8


def test_anything_else_says_why_it_doesnt_look_like_a_cores3():
    small = usb.parse_probe(V5.replace("16MB", "4MB"))
    assert not small.cores3 and "4 MB of flash" in small.problems[0]
    other = usb.parse_probe(V5.replace("ESP32-S3 (QFN56)", "ESP32-C3 (QFN32)"))
    assert any("not an ESP32-S3" in p for p in other.problems)
    psram = usb.parse_probe(V5.replace("Embedded PSRAM 8MB", "Embedded PSRAM 2MB"))
    assert any("2 MB of PSRAM" in p for p in psram.problems)
    quiet = usb.parse_probe(V5.replace(", Embedded PSRAM 8MB (AP_3v3)", ""))
    assert quiet.cores3 and quiet.psram_mb is None       # a chip that doesn't report PSRAM isn't refused for it


def test_the_settings_image_holds_the_wifi_the_voice_server_and_the_token():
    pytest.importorskip("esp_idf_nvs_partition_gen")
    csv_text = usb.nvs_csv("House", "hunter2", "http://10.0.0.2:7480/ota/", "t" * 43)
    data = asyncio.run(usb.nvs_image(csv_text))
    assert len(data) == usb.NVS_SIZE
    for needle in (b"wifi", b"ssid", b"House", b"password", b"hunter2", b"ota_url",
                   b"http://10.0.0.2:7480/ota/", b"soma", b"token", b"t" * 43, b"app_config", b"is_configed", b"xiaozhi", b"boot_ai"):
        assert needle in data, needle


def test_bad_wifi_is_refused_before_anything_is_built():
    for ssid, pw in (("", "x"), ("a" * 33, "x"), ("House", "x" * 65), ("Ho\nuse", "x")):
        with pytest.raises(usb.UsbError):
            usb.nvs_csv(ssid, pw, "http://h/ota/", "t")


def test_a_port_that_refuses_says_how_to_fix_it():
    why = usb._port_trouble(["could not open port /dev/ttyACM0: [Errno 13] Permission denied"])
    assert why and ("dialout" in why or "something else has it open" in why)
    assert "plug" in usb._port_trouble(["A fatal error occurred: Failed to connect to ESP32-S3"])


# ── the routes, with esptool faked and the settings built for real ──

class FakeEsptool:
    def __init__(self, banner=V5):
        self.banner, self.flashed = banner, None

    async def __call__(self, args, line):
        if args[0] == "esptool" and "flash-id" in args:
            for ln in self.banner.splitlines():
                line(ln)
            return 0
        if args[0] == "esptool" and "write-flash" in args:
            self.flashed = args
            from pathlib import Path
            self.nvs = Path(args[args.index("0x9000") + 1]).read_bytes()   # before the job deletes it
            for pct in (10, 50, 100):
                line(f"Writing at 0x00020000 [====] {pct}%")
            line("Hard resetting via RTS pin...")
            return 0
        return await usb.run(args, line)       # the NVS generator, for real


def _serve(tmp_path, coro, fake, base=True):
    y = tmp_path / "soma.yaml"
    y.write_text(f"state_dir: {str(tmp_path / 'state').replace(chr(92), '/')}\nadvertise: 10.0.0.2\n"
                 "robot:\n  url: http://10.9.9.9:8080\n  token: robot-secret\n"
                 "lodestar:\n  url: http://lodestar:6361\n  token: lode-secret\n", encoding="utf-8")

    async def go():
        rt = load_config(str(y)).runtime()
        was = voice.STATE
        state = tmp_path / "state"
        voice.use_state(state)
        try:
            if base:
                b = state / "firmware" / "base"
                b.mkdir(parents=True, exist_ok=True)
                for f in usb.BASE_FILES:
                    (b / f).write_bytes(b"\xe9" + b"\0" * 63)
            fw.stage_bytes(state, "0.0.0-dev.1125.1440", b"\xe9" + b"\0" * 4095, "uploaded")
            link = voice.Link(rt)
            app = voice.make_app(link, "<html></html>")
            link.usb.runner = fake
            link.usb.lister = lambda: [{"port": "/dev/ttyACM0", "vid": "303A", "pid": "1001",
                                        "serial": "DC:54:75:AA:BB:CC", "description": "USB JTAG/serial"}]
            async with TestClient(TestServer(app)) as client:
                return await coro(client, {"Authorization": f"Bearer {rt.api_token}"}, state)
        finally:
            voice.use_state(was)
    return asyncio.run(go())


async def _until_done(c, auth):
    for _ in range(100):
        job = (await (await c.get("/usb", headers=auth)).json())["job"]
        if job and job["state"] != "writing":
            return job
        await asyncio.sleep(0.05)
    raise AssertionError("the flash never finished")


def test_plugged_in_checked_set_up_and_flashed_in_one_go(tmp_path):
    pytest.importorskip("esp_idf_nvs_partition_gen")
    fake = FakeEsptool()

    async def go(c, auth, state):
        seen = await (await c.get("/usb", headers=auth)).json()
        probed = await (await c.post("/usb/probe", headers=auth, json={"port": "/dev/ttyACM0"})).json()
        r = await c.post("/usb/setup", headers=auth, json={"port": "/dev/ttyACM0", "name": "kitchen",
                                                          "wifi": {"ssid": "House", "password": "hunter2"}})
        started = r.status, await r.json()
        job = await _until_done(c, auth)
        table = await (await c.get("/bodies", headers=auth)).json()
        again = await (await c.get("/usb", headers=auth)).json()
        leftovers = list(state.glob("**/nvs.bin"))
        return seen, probed, started, job, table, again, leftovers

    seen, probed, (status, start), job, table, again, leftovers = _serve(tmp_path, go, fake)
    assert seen["ports"][0]["port"] == "/dev/ttyACM0" and seen["ports"][0]["body"] is None
    assert probed["looks_like_cores3"] and probed["mac"] == "dc:54:75:aa:bb:cc"
    assert status == 202 and start["body"] == "kitchen" and start["firmware"] == "0.0.0-dev.1125.1440"
    assert job["state"] == "done" and job["percent"] == 100.0
    offsets = [a for a in fake.flashed if a.startswith("0x")]
    assert offsets == ["0x0", "0x8000", "0x9000", "0xd000", "0x20000", "0xa00000"]
    assert "write-flash" in fake.flashed and "16MB" in fake.flashed
    kitchen = next(b for b in table["bodies"] if b["name"] == "kitchen")
    assert kitchen["mac"] == "dc:54:75:aa:bb:cc" and "waiting for its first check-in" in kitchen["step"]
    assert again["ports"][0]["body"] == "kitchen"          # now it's known by its MAC
    assert leftovers == []                                  # the settings with the password in them are gone


def test_not_a_cores3_isnt_wiped_unless_youre_sure(tmp_path):
    fake = FakeEsptool(V5.replace("16MB", "4MB"))

    async def go(c, auth, state):
        body = {"port": "/dev/ttyACM0", "name": "thing", "wifi": {"ssid": "House", "password": "x"}}
        no = await c.post("/usb/setup", headers=auth, json=body)
        return no.status, await no.text(), fake.flashed
    status, why, flashed = _serve(tmp_path, go, fake)
    assert status == 409 and "doesn't look like a CoreS3" in why and flashed is None


def test_a_known_body_is_asked_about_before_its_wiped_again(tmp_path):
    pytest.importorskip("esp_idf_nvs_partition_gen")
    fake = FakeEsptool()

    async def go(c, auth, state):
        body = {"port": "/dev/ttyACM0", "name": "kitchen", "wifi": {"ssid": "House", "password": "x"}}
        await c.post("/usb/setup", headers=auth, json=body)
        await _until_done(c, auth)
        first = (state / "bodies" / "kitchen" / "control_token").read_text()
        again = await c.post("/usb/setup", headers=auth, json=body)
        sure = await c.post("/usb/setup", headers=auth, json={**body, "rewipe": True})
        await _until_done(c, auth)
        second = (state / "bodies" / "kitchen" / "control_token").read_text()
        return again.status, await again.text(), sure.status, first, second
    status, why, sure, first, second = _serve(tmp_path, go, fake)
    assert status == 409 and "already a body" in why
    assert sure == 202 and first != second                 # wiped again, with a fresh token


def test_no_base_images_no_wifi_says_so(tmp_path):
    fake = FakeEsptool()

    async def go(c, auth, state):
        a = await c.post("/usb/setup", headers=auth, json={"port": "/dev/ttyACM0", "name": "k",
                                                          "wifi": {"ssid": "House"}})
        return a.status, await a.text()
    status, why = _serve(tmp_path, go, fake, base=False)
    assert status == 409 and "base images" in why and "bootloader.bin" in why

    async def go2(c, auth, state):
        b = await c.post("/usb/setup", headers=auth, json={"port": "/dev/ttyACM0", "name": "k"})
        return b.status, await b.text()
    second = tmp_path / "with-base"
    second.mkdir()
    status, why = _serve(second, go2, fake)
    assert status == 400 and "Wi-Fi" in why


def test_the_base_images_go_up_one_at_a_time(tmp_path):
    async def go(c, auth, state):
        ok = await c.put("/firmware/base/bootloader.bin", headers=auth, data=b"\xe9" + b"\0" * 100)
        bad = await c.put("/firmware/base/bootloader.bin", headers=auth, data=b"\x00" * 100)
        nope = await c.put("/firmware/base/evil.bin", headers=auth, data=b"\xe9")
        listing = await (await c.get("/firmware/base", headers=auth)).json()
        return ok.status, bad.status, nope.status, listing
    ok, bad, nope, listing = _serve(tmp_path, go, FakeEsptool(), base=False)
    assert ok == 200 and bad == 400 and nope == 404
    assert listing["files"]["bootloader.bin"]["size"] == 101 and "generated_assets.bin" in listing["missing"]


def test_the_driven_robot_on_usb_can_be_set_up_again_and_keeps_its_token(tmp_path):
    """30 Nov 2026: the robot Soma drives was the one plugged in, stuck in first-run setup. Setting it up
    again rewrites it with the token Soma already holds, and the launcher's first-run marker."""
    pytest.importorskip("esp_idf_nvs_partition_gen")
    fake = FakeEsptool()

    async def go(c, auth, state):
        await c.post("/ota/", headers={"X-StackChan-Token": "robot-secret", "Device-Id": "dc:54:75:aa:bb:cc"})
        body = {"port": "/dev/ttyACM0", "name": "ignored", "wifi": {"ssid": "House", "password": "x"}}
        ask = await c.post("/usb/setup", headers=auth, json=body)
        go_ = await c.post("/usb/setup", headers=auth, json={**body, "rewipe": True})
        await _until_done(c, auth)
        table = await (await c.get("/bodies", headers=auth)).json()
        return ask.status, await ask.text(), go_.status, await go_.json(), table, list((state / "bodies").glob("*"))
    ask, why, status, started, table, stray = _serve(tmp_path, go, fake)
    assert ask == 409 and "keeps its token" in why
    assert status == 202 and started["body"] == "one"
    assert b"robot-secret" in fake.nvs and b"is_configed" in fake.nvs
    assert len(table["bodies"]) == 1 and table["bodies"][0]["driven"]
    assert stray == []                                   # no second token made for the driven robot
