"""The routes for a robot over USB (usb.py): see it, check it, set it up, watch it go.

GET  /usb                     what's plugged in (Espressif chips), which are bodies already, the job
POST /usb/probe               {"port"}: read the chip without writing anything
POST /usb/setup               {"port", "name", "wifi": {"ssid", "password"}, "bench"?, "occupant"?,
                               "version"?, "sure"?, "rewipe"?}: list the body (or reuse the one with that
                               MAC), build its settings, and flash it all. 202 and the job to watch.
GET  /firmware/base           the base images a first flash needs, and which are missing
PUT  /firmware/base/<file>    one of them (bootloader.bin, partition-table.bin, ota_data_initial.bin,
                               generated_assets.bin), from a build or a release
"""
from __future__ import annotations

import asyncio
import hashlib
import tempfile
from pathlib import Path
from typing import Optional

from aiohttp import web

from . import firmware as fw
from . import usb

MAX_BASE = {"bootloader.bin": 64 * 1024, "partition-table.bin": 4096, "ota_data_initial.bin": 8192,
            "generated_assets.bin": 4 * 1024 * 1024}


class UsbSetup:
    def __init__(self, link, state: Path, *, runner: usb.Runner = usb.run, lister=None):
        self.link, self.state = link, Path(state)
        self.base_dir = self.state / "firmware" / "base"
        self.runner = runner
        self.lister = lister or usb.ports
        self.job: Optional[usb.Job] = None
        self._task: Optional[asyncio.Task] = None

    # ── helpers ──

    def _missing(self) -> Optional[str]:
        return usb.available() if self.lister is usb.ports else None

    def _known(self, mac: str) -> Optional[dict]:
        mac = (mac or "").lower()
        if not mac:
            return None
        return next((b for b in self.link.bodies.load() if (b.get("mac") or "").lower() == mac), None)

    def _base(self) -> dict:
        have = {f: (self.base_dir / f).is_file() for f in usb.BASE_FILES}
        return {"have": have, "missing": [f for f, ok in have.items() if not ok]}

    def _app(self, version: Optional[str]) -> fw.Staged:
        rows = fw.staged(self.state)
        if version:
            s = fw.find(self.state, version)
            if s is None:
                raise web.HTTPConflict(text=f"firmware {version} isn't staged here")
            return s
        if not rows:
            raise web.HTTPConflict(text="no firmware is staged here: stage one on the Firmware tab first")
        return rows[0]

    async def _json(self, request) -> dict:
        try:
            body = await request.json()
        except ValueError:
            raise web.HTTPBadRequest(text="expected JSON")
        if not isinstance(body, dict):
            raise web.HTTPBadRequest(text="expected a JSON object")
        return body

    # ── routes ──

    async def get(self, request):
        self.link.authorized(request)
        missing = self._missing()
        found = []
        if missing is None:
            try:
                found = self.lister()
            except Exception as e:  # noqa: BLE001
                missing = f"couldn't list USB ports: {e}"
        for p in found:
            k = self._known(p.get("serial", ""))
            p["body"] = k["name"] if k else None
        return web.json_response({"available": missing is None, "why": missing, "ports": found,
                                  "base": self._base(), "job": self.job.as_dict() if self.job else None})

    async def probe(self, request):
        self.link.authorized(request)
        body = await self._json(request)
        port = str(body.get("port") or "")
        if not port:
            raise web.HTTPBadRequest(text="which port?")
        if self.job and self.job.state == "writing":
            raise web.HTTPConflict(text=f"{self.job.port} is being written; wait for it")
        try:
            p = await usb.probe(port, self.runner)
        except usb.UsbError as e:
            raise web.HTTPBadGateway(text=str(e))
        k = self._known(p.mac)
        return web.json_response({**p.as_dict(), "port": port, "body": k["name"] if k else None})

    async def setup(self, request):
        """Check it, list it, give it its settings, and flash everything in one go."""
        from . import robot_setup as rs
        from .bodies import BodyError, clean
        self.link.authorized(request)
        body = await self._json(request)
        port, name = str(body.get("port") or ""), body.get("name")
        wifi = body.get("wifi") or {}
        if not port:
            raise web.HTTPBadRequest(text="which port?")
        if self.job and self.job.state == "writing":
            raise web.HTTPConflict(text=f"{self.job.port} is being written; wait for it")
        base = self._base()
        if base["missing"]:
            raise web.HTTPConflict(text="a first flash needs the base images too, and these aren't here yet: " +
                                        ", ".join(base["missing"]) + " (PUT /firmware/base/<file>)")
        app = self._app(body.get("version"))
        if not isinstance(wifi, dict) or not str(wifi.get("ssid") or "").strip():
            raise web.HTTPBadRequest(text="which Wi-Fi should it join? A robot with no Wi-Fi can't reach Soma")

        # Read it before wiping it (Psycheion, 25 Nov): 303A is every ESP32-S3, not a StackChan.
        try:
            p = await usb.probe(port, self.runner)
        except usb.UsbError as e:
            raise web.HTTPBadGateway(text=str(e))
        if not p.cores3 and not body.get("sure"):
            raise web.HTTPConflict(text="this doesn't look like a CoreS3: " + "; ".join(p.problems) +
                                        ". Setting it up wipes it. Tick \"I'm sure\" to go ahead anyway.")
        known = self._known(p.mac)
        if known and not body.get("rewipe"):
            keeps = "keeps its token" if self.link.bodies.is_driven(known) else "gives it a new token"
            raise web.HTTPConflict(text=f"this is {known['name']}, already a body here. Setting it up again wipes "
                                        f"its settings and {keeps}; say so to go ahead.")

        bodies = self.link.bodies
        rows = bodies.load()
        try:
            if known:
                target = next(b for b in rows if b["name"] == known["name"])
                if not bodies.is_driven(target):
                    bodies._token_file(target["name"]).unlink(missing_ok=True)   # a wiped robot gets a fresh token
                # The robot Soma drives keeps its token: Soma already holds it, and so does everything else
                # that talks to it (30 Nov 2026: the driven robot itself was the one that needed setting up).
            else:
                target = clean([{"name": name, "url": None, "occupant": body.get("occupant"),
                                 "bench": bool(body.get("bench", False))}])[0]
                if any(b["name"] == target["name"] for b in rows):
                    raise BodyError(f"there's already a body called {target['name']}")
                rows.append(target)
            target["mac"] = p.mac
            if not bodies.is_driven(target):
                bodies._give_token(target["name"])
            bodies.save(rows)
            token = bodies.token_of(target)
            csv_text = usb.nvs_csv(str(wifi["ssid"]).strip(), str(wifi.get("password") or ""),
                                   rs.check_in_url(self.link.args.advertise, self.link.args.port), token)
            nvs = await usb.nvs_image(csv_text, self.runner)
        except BodyError as e:
            raise web.HTTPBadRequest(text=str(e))
        except usb.UsbError as e:
            raise web.HTTPBadRequest(text=str(e))

        work = Path(tempfile.mkdtemp(prefix="soma-usb-"))
        (work / "nvs.bin").write_bytes(nvs)      # holds the Wi-Fi password and the token: gone when the job ends
        images = [(off, self.base_dir / f) for f, off in usb.BASE_FILES.items()]
        images += [(usb.NVS_OFFSET, work / "nvs.bin"), (usb.APP_OFFSET, fw.firmware_dir(self.state) / app.file)]
        self.job = usb.Job(port=port, body=target["name"])

        async def go(job: usb.Job):
            try:
                await usb.flash(job, images, self.runner)
            finally:
                for f in work.glob("*"):
                    f.unlink(missing_ok=True)
                work.rmdir()
        self._task = asyncio.create_task(go(self.job))
        return web.json_response({"job": self.job.as_dict(), "body": target["name"], "firmware": app.version,
                                  "chip": p.as_dict()}, status=202)

    async def base_get(self, request):
        self.link.authorized(request)
        out = {}
        for f in usb.BASE_FILES:
            path = self.base_dir / f
            out[f] = ({"size": path.stat().st_size, "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
                      if path.is_file() else None)
        return web.json_response({"files": out, "missing": self._base()["missing"]})

    async def base_put(self, request):
        self.link.authorized(request)
        name = request.match_info["file"]
        if name not in usb.BASE_FILES:
            raise web.HTTPNotFound(text=f"the base images are {', '.join(usb.BASE_FILES)}")
        data = await request.read()
        if not data or len(data) > MAX_BASE[name]:
            raise web.HTTPBadRequest(text=f"{name} is 1 to {MAX_BASE[name]} bytes, not {len(data)}")
        if name == "bootloader.bin" and data[0] != 0xE9:
            raise web.HTTPBadRequest(text="that isn't an ESP32 bootloader image")
        self.base_dir.mkdir(parents=True, exist_ok=True)
        tmp = self.base_dir / (name + ".tmp")
        tmp.write_bytes(data)
        tmp.replace(self.base_dir / name)
        return web.json_response({"file": name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()})

    def add_routes(self, app: web.Application) -> None:
        app.router.add_get("/usb", self.get)
        app.router.add_post("/usb/probe", self.probe)
        app.router.add_post("/usb/setup", self.setup)
        app.router.add_get("/firmware/base", self.base_get)
        app.router.add_put("/firmware/base/{file}", self.base_put)
