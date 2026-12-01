"""Bodies: the robots this Soma knows, and who is wearing each one.

docs/bodies.md is the design (25 Nov 2026). A body is a robot: its name, its address, whether it's a
bench body. Who is in it is the occupant, a mind's name ("wren"), or nobody (vacant). One mind can wear
several bodies, a body has at most one occupant, and "embody body 2" is moving that link. Soma keeps
the table; Psycheion keeps every occupied body wearing its occupant's face and every vacant one the
house's sleep face; build-ups stay per body and empty when the occupant changes.

Soma still drives one robot, the one in seren-soma.yaml (robot.url), seeded into the table on first
start as "one" with "wren" in it. Every other body is listed, not driven, and says so (``driven``).

Step 2 (25 Nov): every listed body has a control token of its own, kept in
<state>/bodies/<name>/control_token and never in the table; its card (soma.yaml) carries it; and a
robot that sends it at check-in (X-StackChan-Token, firmware of 25 Nov on) is known as that body, by
what it holds, not by its address. Soma learns its address and MAC then. It gets no voice channel yet:
the voice code holds one device, and a second would knock the first off. That's step 4.

GET  /bodies                     the table, each body with `driven` and the step it's at
POST /bodies                     {"name", "url"?, "bench"?, "occupant"?}: list a new body
POST /bodies/<name>              {"occupant"?, "bench"?, "url"?, "rename"?, "driven": true?}: change one;
                                 driven makes it the robot Soma talks to (its token becomes the robot token)
DELETE /bodies                   {"confirm": "wipe every body"}: forget every body and its token
DELETE /bodies/<name>            take a listed body off (never the driven one)
POST /bodies/<name>/soma.yaml    its card: soma.yaml's keys (wifi, voice, tailnet), its own token filled in
GET  /bodies/<name>/status       that robot's /api/status, asked with its own token

Kept: <state>/bodies.json, and <state>/bodies/<name>/control_token.
"""
from __future__ import annotations

import json
import re
import secrets
import shutil
import time
from pathlib import Path
from typing import Any, Optional

from aiohttp import ClientTimeout, web

NAME = re.compile(r"[a-z0-9][a-z0-9-]{0,23}")
URL = re.compile(r"https?://[A-Za-z0-9.\-]+(:\d{1,5})?/?")
FIRST_NAME = "one"         # what the robot Soma already drives is called until Chad names it
FIRST_OCCUPANT = "wren"    # who has been in it all along
NOTE = "Occupancy is kept, not acted on yet: every voice still goes to wren through the driven body until step 4."


class BodyError(ValueError):
    pass


def _name(v: Any, what: str) -> str:
    if not isinstance(v, str) or not NAME.fullmatch(v):
        raise BodyError(f"{what} is lower-case letters, digits and dashes, up to 24: not {v!r}")
    return v


def _occupant(v: Any) -> Optional[str]:
    return None if v is None else _name(v, "an occupant")


def _url(v: Any, *, blank: bool = False) -> Optional[str]:
    if blank and v in (None, ""):
        return None   # not on the network yet: its first check-in fills it in
    if not isinstance(v, str) or not URL.fullmatch(v):
        raise BodyError(f"a body's url is http://host[:port], not {v!r}")
    return v.rstrip("/")


def clean(rows: Any) -> list[dict]:
    """The table as saved: every row checked, names unique."""
    if not isinstance(rows, list):
        raise BodyError("the body table is a list")
    out, seen = [], set()
    for r in rows:
        if not isinstance(r, dict):
            raise BodyError("a body is an object")
        b = {"name": _name(r.get("name"), "a body's name"), "url": _url(r.get("url"), blank=True),
             "occupant": _occupant(r.get("occupant")), "bench": bool(r.get("bench", False)),
             "added": float(r.get("added") or time.time()),
             "mac": r.get("mac") if isinstance(r.get("mac"), str) else None,
             "seen": float(r["seen"]) if isinstance(r.get("seen"), (int, float)) else None,
             "driven": bool(r.get("driven", False)),
             "configured": r.get("configured") if isinstance(r.get("configured"), str) else None}
        if b["name"] in seen:
            raise BodyError(f"two bodies called {b['name']}")
        seen.add(b["name"])
        out.append(b)
    return out


class Bodies:
    def __init__(self, link, state: Path):
        self.link = link
        self.file = state / "bodies.json"
        self.secrets = state / "bodies"

    # ── the table ──

    def driven_url(self) -> str:
        return (getattr(self.link.args, "robot_url", "") or "").rstrip("/")

    # Which body is driven is a flag in the table, not an address (30 Nov 2026): the driven robot moved
    # from .201 to .154 on a new DHCP lease, checked in with its token, and Soma kept talking to .201.
    # Now its address follows its check-ins, and Soma's own idea of where the robot is follows the table.

    def is_driven(self, b: dict) -> bool:
        return bool(b.get("driven"))

    def load(self) -> list[dict]:
        try:
            raw = json.loads(self.file.read_text(encoding="utf-8"))
            rows = clean(raw)
        except (OSError, ValueError):
            raw, rows = None, None
        if rows is not None:
            # Only a table written before the flag existed (no row has the key at all) gets the body at robot.url
            # flagged. A table after a wipe has none driven on purpose: a fresh head that DHCP happens to put at
            # robot.url must not be promoted while holding its own token instead of the robot token.
            before_the_flag = rows and not any(isinstance(r, dict) and "driven" in r for r in raw)
            if before_the_flag:
                url = self.driven_url()
                for b in rows:
                    if url and b["url"] == url:
                        b["driven"] = True
                        self.save(rows)
                        break
            return rows
        url = self.driven_url()
        if not url:
            return []
        rows = clean([{"name": FIRST_NAME, "url": url, "occupant": FIRST_OCCUPANT, "bench": False, "driven": True,
                       "configured": url}])
        self.save(rows)
        return rows

    def follow(self, url: str) -> None:
        """Point everything that talks to the robot at this address: its control API, night, wake, and
        the check-in and firmware download that only answer its address."""
        from urllib.parse import urlparse
        host = urlparse(url).hostname or ""
        args = self.link.args
        args.robot_url = url
        args.device = host
        df = getattr(args, "device_from", None)
        if isinstance(df, set) and host:
            df.add(host)

    def adopt(self) -> None:
        """At startup: the driven robot where it last checked in with its token, unless robot.url in the
        config was changed since (`configured` remembers what it said): a config edited on purpose wins."""
        rows = self.load()
        b = next((r for r in rows if r["driven"]), None)
        if b is None:
            return
        config = self.driven_url()
        if b["configured"] is None:
            b["configured"] = config            # a table from before this: take the config as it is now
            self.save(rows)
        elif b["configured"] != config:
            b["url"], b["configured"] = config, config   # someone pointed the config elsewhere: go there
            self.save(rows)
            return
        if b["seen"] is not None and b["url"] and b["url"] != config:
            self.follow(b["url"])

    def save(self, rows: list[dict]) -> None:
        self.file.parent.mkdir(parents=True, exist_ok=True)
        tmp = self.file.with_suffix(".tmp")
        tmp.write_text(json.dumps(clean(rows), indent=1), encoding="utf-8")
        tmp.replace(self.file)

    def view(self, rows: list[dict]) -> dict:
        bodies = []
        for b in rows:
            on = self.is_driven(b)
            if on:
                step = "driven: this is the robot Soma talks to"
            elif b["seen"] is None:
                step = "waiting for its first check-in: flash it, put its card in, boot it"
            else:
                step = "checked in, known by its token; no voice channel until step 4 (docs/bodies.md)"
            bodies.append({**b, "driven": on, "vacant": b["occupant"] is None, "step": step})
        return {"bodies": bodies, "driven": next((b["name"] for b in bodies if b["driven"]), None), "note": NOTE}

    def _find(self, rows: list[dict], name: str) -> dict:
        for b in rows:
            if b["name"] == name:
                return b
        raise web.HTTPNotFound(text=f"no body called {name}")

    # ── each listed body's own token (the driven one's is the robot token Soma already holds) ──

    def _token_file(self, name: str) -> Path:
        return self.secrets / name / "control_token"

    def token_of(self, b: dict) -> str:
        if self.is_driven(b):
            return self.link.robot_token or ""
        try:
            return self._token_file(b["name"]).read_text(encoding="utf-8").strip()
        except OSError:
            return ""

    def _give_token(self, name: str) -> None:
        from . import robot_setup as rs
        path = self._token_file(name)
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists():
            rs.write_token(path, rs.new_token())

    def check_in(self, request) -> Optional[dict]:
        """At /ota/: the body whose token this robot sent, with its address and MAC written down, or
        None (no token, an old firmware, or nobody's)."""
        sent = request.headers.get("X-StackChan-Token", "")
        if not sent:
            return None
        rows = self.load()
        for b in rows:
            token = self.token_of(b)
            if token and secrets.compare_digest(sent, token):
                here = f"http://{request.remote}:8080"
                moved = b["url"] != here
                b["url"] = here
                b["mac"] = request.headers.get("Device-Id") or b.get("mac")
                b["seen"] = time.time()
                self.save(rows)
                if self.is_driven(b) and moved:
                    self.follow(here)      # the robot Soma drives is here now, by its token: go with it
                return {**b, "moved": moved}
        return None

    # ── the routes ──

    async def get(self, request):
        self.link.authorized(request)
        return web.json_response(self.view(self.load()))

    async def _body(self, request) -> dict:
        try:
            body = await request.json()
        except ValueError:
            raise web.HTTPBadRequest(text="expected JSON")
        if not isinstance(body, dict):
            raise web.HTTPBadRequest(text="expected a JSON object")
        return body

    async def add(self, request):
        """POST /bodies: list a body and give it a token of its own. Its address can wait for its first check-in."""
        self.link.authorized(request)
        body = await self._body(request)
        rows = self.load()
        try:
            new = clean([{"name": body.get("name"), "url": body.get("url"), "occupant": body.get("occupant"),
                          "bench": body.get("bench", False)}])[0]
            if any(b["name"] == new["name"] for b in rows):
                raise BodyError(f"there's already a body called {new['name']}")
            if new["url"] and any(b["url"] == new["url"] for b in rows):
                raise BodyError(f"{new['url']} is already listed")
            self._give_token(new["name"])
            self.save(rows + [new])
        except BodyError as e:
            raise web.HTTPBadRequest(text=str(e))
        return web.json_response(self.view(self.load()))

    async def change(self, request):
        """POST /bodies/<name>: move the occupant (null leaves it vacant), mark it bench, readdress or rename it."""
        self.link.authorized(request)
        body = await self._body(request)
        rows = self.load()
        b = self._find(rows, request.match_info["name"])
        unknown = set(body) - {"occupant", "bench", "url", "rename", "driven"}
        if unknown:
            raise web.HTTPBadRequest(text=f"a body has no {', '.join(sorted(unknown))}: occupant, bench, url, rename, driven")
        if body.get("driven") is True and not self.is_driven(b):
            self._make_driven(rows, b)
            return web.json_response(self.view(self.load()))
        if "driven" in body and body["driven"] is not True:
            raise web.HTTPBadRequest(text="a body is made the driven one (driven: true), never un-made: make another one driven")
        try:
            if "occupant" in body:
                b["occupant"] = _occupant(body["occupant"])
            if "bench" in body:
                if not isinstance(body["bench"], bool):
                    raise BodyError("bench is true or false")
                b["bench"] = body["bench"]
            if "url" in body:
                if self.is_driven(b):
                    raise BodyError("the driven body's address follows its check-ins (it's known by its token), not this page")
                b["url"] = _url(body["url"], blank=True)
            if "rename" in body:
                new = _name(body["rename"], "a body's name")
                if new != b["name"] and any(o["name"] == new for o in rows):
                    raise BodyError(f"there's already a body called {new}")
                old_dir, new_dir = self.secrets / b["name"], self.secrets / new
                if new != b["name"] and old_dir.exists():
                    old_dir.rename(new_dir)   # its token goes with it
                b["name"] = new
            self.save(rows)
        except BodyError as e:
            raise web.HTTPBadRequest(text=str(e))
        return web.json_response(self.view(self.load()))

    def _make_driven(self, rows: list[dict], b: dict) -> None:
        """This body becomes the robot Soma talks to (30 Nov 2026, Chad: wipe them all, set each head up fresh).
        Its own token becomes Soma's robot token (the file keeps the old one as .previous), and whichever body
        was driven keeps its identity: the robot token it had goes into its own token file."""
        from . import robot_setup as rs
        path = self.link.robot_token_path()
        if path is None:
            raise web.HTTPConflict(text="the robot's token here doesn't come from a file, so Soma can't switch it: "
                                        "point robot.token_file at a file")
        token = self.token_of(b)
        if not token:
            raise web.HTTPConflict(text=f"{b['name']} has no token of its own yet: set it up first")
        old = next((o for o in rows if o["driven"]), None)
        if old is not None and self.link.robot_token:
            self._token_file(old["name"]).parent.mkdir(parents=True, exist_ok=True)
            rs.write_token(self._token_file(old["name"]), self.link.robot_token)
            old["driven"] = False
        rs.write_token(path, token)
        self.link.robot_token = token
        self.link.robot_headers()
        shutil.rmtree(self.secrets / b["name"], ignore_errors=True)   # its token lives in the robot token file now
        b["driven"], b["configured"] = True, self.driven_url()
        self.save(rows)
        if b["url"]:
            self.follow(b["url"])

    async def wipe(self, request):
        """DELETE /bodies {"confirm": "wipe every body"}: an empty table and every body's token gone, to set
        each head up again from scratch. Firmware and base images stay. Nothing reseeds by itself: the next
        body is the next one set up. The robot token file is left as it is until a body is made driven."""
        self.link.authorized(request)
        body = await self._body(request)
        if body.get("confirm") != "wipe every body":
            raise web.HTTPBadRequest(text='say {"confirm": "wipe every body"}: this forgets every body and its token')
        usb = getattr(self.link, "usb", None)
        if usb is not None and usb.job is not None and usb.job.state == "writing":
            raise web.HTTPConflict(text="a robot is being written over USB; wait for it")
        self.save([])
        shutil.rmtree(self.secrets, ignore_errors=True)
        return web.json_response(self.view(self.load()))

    async def remove(self, request):
        self.link.authorized(request)
        rows = self.load()
        b = self._find(rows, request.match_info["name"])
        if self.is_driven(b):
            raise web.HTTPConflict(text="that's the body Soma drives; make another one driven first")
        self.save([o for o in rows if o is not b])
        shutil.rmtree(self.secrets / b["name"], ignore_errors=True)
        return web.json_response(self.view(self.load()))

    async def card(self, request):
        """POST /bodies/<name>/soma.yaml: the card for a new robot, its own token filled in. Same keys
        as /robot/soma.yaml (wifi, voice, tailnet); Wi-Fi passwords pass through and aren't kept."""
        from . import robot_setup as rs
        self.link.authorized(request)
        b = self._find(self.load(), request.match_info["name"])
        if self.is_driven(b):
            raise web.HTTPConflict(text="the driven body's card is /robot/soma.yaml")
        body = await self._body(request)
        try:
            keys = rs.keys_from(body, advertise=self.link.args.advertise, port=self.link.args.port)
            self._give_token(b["name"])
            text = rs.card_text(keys, self.token_of(b))
        except rs.SetupError as e:
            raise web.HTTPBadRequest(text=str(e))
        return web.Response(text=text, content_type="text/yaml",
                            headers={"Content-Disposition": 'attachment; filename="soma.yaml"',
                                     "Cache-Control": "no-store"})

    async def status(self, request):
        """GET /bodies/<name>/status: that robot's own /api/status, asked with its own token."""
        self.link.authorized(request)
        b = self._find(self.load(), request.match_info["name"])
        if not b["url"]:
            raise web.HTTPConflict(text=f"{b['name']} hasn't checked in yet, so there's no address to ask")
        try:
            async with self.link.http.get(f"{b['url']}/api/status", headers={"X-StackChan-Token": self.token_of(b)},
                                          timeout=ClientTimeout(total=6)) as r:
                return web.json_response(await r.json(content_type=None), status=r.status)
        except Exception as e:  # noqa: BLE001
            raise web.HTTPBadGateway(text=f"couldn't reach {b['name']} at {b['url']}: {e}")

    async def proxy(self, request):
        """ANY /robots/<name>/api/<path>: that robot's control API, with its own token added here, so tokens
        never leave Soma (Psycheion, 30 Nov 2026: a new head gets a token of its own, and copying tokens
        around is how they drift). <name> "driven" is whichever body Soma drives now. Only /api/ passes:
        it's the robot's control API, nothing else on it. Asked with Soma's API token, like every route here."""
        self.link.authorized(request)
        name, path = request.match_info["name"], request.match_info["path"]
        rows = self.load()
        b = next((r for r in rows if r["driven"]), None) if name == "driven" else None
        b = b or self._find(rows, name)
        if not path.startswith("api/") or ".." in path.split("/"):
            raise web.HTTPNotFound(text="only the robot's control API passes through: /robots/<name>/api/...")
        if not b["url"]:
            raise web.HTTPConflict(text=f"{b['name']} hasn't checked in yet, so there's no address to send to")
        # The caller's own X- headers ride along (a face push carries X-Face-Crc32; 30 Nov 2026 it didn't, and
        # the robot said "expected a bundle and an X-Face-Crc32 header"), never a token: the robot's is added here.
        headers = {k: v for k, v in request.headers.items()
                   if k.lower().startswith("x-") and k.lower() not in ("x-stackchan-token", "x-forwarded-for")}
        headers["X-StackChan-Token"] = self.token_of(b)
        if request.content_type and request.can_read_body:
            headers["Content-Type"] = request.headers.get("Content-Type", "")
        data = await request.read() if request.can_read_body else None
        try:
            async with self.link.http.request(request.method, f"{b['url']}/{path}", params=request.query,
                                              data=data, headers=headers, timeout=ClientTimeout(total=60)) as r:
                body = await r.read()
                back = {k: v for k, v in r.headers.items() if k.lower().startswith("x-")}
                back.update({"Content-Type": r.headers.get("Content-Type", "application/octet-stream"),
                             "X-Soma-Body": b["name"]})
                return web.Response(body=body, status=r.status, headers=back)
        except Exception as e:  # noqa: BLE001
            raise web.HTTPBadGateway(text=f"couldn't reach {b['name']} at {b['url']}: {e}")

    def add_routes(self, app: web.Application) -> None:
        app.router.add_route("*", "/robots/{name}/{path:.*}", self.proxy)
        app.router.add_get("/bodies", self.get)
        app.router.add_post("/bodies", self.add)
        app.router.add_delete("/bodies", self.wipe)
        app.router.add_post("/bodies/{name}", self.change)
        app.router.add_delete("/bodies/{name}", self.remove)
        app.router.add_post("/bodies/{name}/soma.yaml", self.card)
        app.router.add_get("/bodies/{name}/status", self.status)
