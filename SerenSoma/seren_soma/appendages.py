"""Appendages: what's plugged into the body on top of the stock StackChan, and the plan for it.

firmware/docs/appendages.md is the design. This module holds the plan: which appendages the robot
should carry, on which pins, checked against the pins the base already uses. It passes the robot's
own GET /api/appendages through, sends the plan to the robot when asked (POST /appendages/apply),
and passes one appendage's actions on to it (POST /appendages/<name>). Against firmware from before
the registry, the page says plainly that the robot doesn't report any.

Kept: <state>/appendages.json, the plan.
"""
from __future__ import annotations

import asyncio
import json
import re
from pathlib import Path

from aiohttp import ClientError, ClientTimeout, web

# GPIOs the base firmware already uses (firmware/docs/appendages.md, "What the firmware already uses").
# An appendage can never claim these.
BASE_PINS: dict[int, str] = {
    0: "I2S MCLK / boot button", 3: "LCD CS", 4: "SD card CS", 5: "the body's infrared LED",
    6: "servo bus TX", 7: "servo bus RX", 10: "the body's infrared receiver",
    11: "internal I2C SCL", 12: "internal I2C SDA", 13: "I2S out", 14: "I2S in",
    15: "camera", 16: "camera", 19: "USB", 20: "USB", 33: "I2S WS", 34: "I2S BCLK",
    35: "LCD D/C + SD MISO", 36: "LCD/SD SCK", 37: "LCD/SD MOSI", 38: "camera", 39: "camera",
    40: "camera", 41: "camera", 42: "camera", 43: "console TX", 44: "console RX", 45: "camera",
    46: "camera", 47: "camera", 48: "camera",
}
# What's left, and where to reach it: the same six the firmware's registry allows (hal_appendages.cpp).
# G5 and G10 came off this list on 18 Nov 2026, when the body's schematic showed its infrared pair on them.
FREE_PINS: dict[int, str] = {1: "Port A", 2: "Port A", 8: "Port B", 9: "Port B"}
# Port C (G17, G18) came off on 30 Nov 2026: it's the LLM module's serial link, and a Unit Key in it would
# short that line to ground on a press. The firmware's registry refuses them too.
BASE_PINS.update({17: "the LLM module's serial link (Port C)", 18: "the LLM module's serial link (Port C)"})

# Which GPIO each wire of a port is, for a unit plugged into it. A Grove cable's signal wires are yellow
# and white; M5's pin tables list them in that order (yellow first). Port B was measured on 18 Nov 2026
# (yellow G9, white G8). Port A is from M5's CoreS3 table (yellow G2, white G1): a press shows which it is.
PORT_WIRES: dict[str, dict[str, int]] = {"A": {"yellow": 2, "white": 1}, "B": {"yellow": 9, "white": 8}}
# "Back": Chad's back-facing Grove socket on a Module13.2 Proto in the stack (6 Dec 2026, wrenbody-beta), jumpered
# to the M-Bus holes printed G26 and G36, which on a CoreS3 are G9 and G8. It is Port B by another door: the same
# two GPIOs, so the pin check refuses a unit in Back and another in the plate's Port B at once. Any unit that
# takes Port B takes Back too.
PORT_WIRES["Back"] = dict(PORT_WIRES["B"])

# The kinds. "described": wired by a line of config, built from primitives the firmware carries.
# "compiled": a driver with its own protocol, built in from the Firmware tab. "built": the firmware
# has it today; the rest are the plan, and the robot refuses a line of a kind it doesn't know.
KINDS: dict[str, dict] = {
    "flashlight": {
        "title": "Flashlight (M5 Unit FlashLight, AW3641E), stock, switch on torch", "how": "described", "built": True,
        "pins": {"en": "on, off and dimming: the yellow wire"},
        "required": ["en"], "shareable": [],
        "power": "torch ~214 mA at level 100 (5 V), in proportion below it",
        "actions": ["on", "off", "level", "chop"],
        "test": "none yet. Switch it on at a level and look. A level is a share of torch's light: 1 is 0.6%, "
                "1 to 32 (3%) is comfortable in a dark room, 43 (5%) is already too bright there, 100 is plain "
                "torch. Every on ends by itself.",
    },
    "fan": {
        "title": "Fan (M5 Module Fan v1.1, in the stack, on the internal bus)", "how": "compiled", "built": True,
        "pins": {}, "required": [], "shareable": [],
        "power": "5 V: 14 mA at 20%, 56 mA at 60%, 125 mA at 100% (M5's sheet)",
        "actions": ["on", "off", "level", "read"],
        "test": "On at a level for a few seconds and read its RPM (20% gave 3,720 RPM on 19 Nov 2026). Every on "
                "ends by itself, five minutes by default; night holds it to its own ceiling.",
    },
    "button": {
        "title": "Button (a switch to ground, M5's units: Key, Dual Button)", "how": "described", "built": True,
        "pins": {"pin": "the button's wire"}, "required": ["pin"], "shareable": [],
        "power": "negligible", "actions": [],
        "test": "Press it: GET /api/appendages/events shows each press, release and hold, timestamped. "
                "Debounced 30 ms; a press held 600 ms is a hold.",
    },
    "pixel": {
        "title": "Pixel (SK6812, like the Unit Key's own light)", "how": "described", "built": True,
        "pins": {"din": "the LED's data wire"}, "required": ["din"], "shareable": [],
        "power": "about 60 mA a pixel at full white",
        "actions": ["on", "off"],
        "test": "On with a colour for a few seconds, then off by itself. Every on ends by itself.",
    },
    "switch": {
        "title": "Switch", "how": "described", "built": False,
        "pins": {"in": "switch"}, "required": ["in"], "shareable": [],
        "power": "negligible", "actions": ["bind"],
        "test": "Live: each flip, timestamped.",
    },
    "ears": {
        "title": "LLM Module as ears (AX630C: wake word, VAD, streaming speech-to-text)", "how": "compiled", "built": False,
        "pins": {"rx": "UART from the module", "tx": "UART to the module"}, "required": ["rx", "tx"], "shareable": [],
        "power": "~1.5 W, runs warm",
        "actions": ["listen", "stop", "hwinfo"],
        "test": "sys.ping, sys.hwinfo (load, memory, temperature), sys.lsmode, then 5 s of listening.",
    },
}

# The plan a fresh install starts from: what is really plugged in. 19 Nov 2026: one stock flashlight
# on Port B, its enable on G9 (found on the bench the day before). The placeholders this list held
# until then (two lights sharing a dimming line on G5, ears, fan, buttons) are gone with it.
DEFAULT_PLAN: list[dict] = [
    {"name": "light", "kind": "flashlight", "on": True, "pins": {"en": 9}, "opts": {}},
]
# POST /appendages/<name> is an appendage's actions, so no appendage can carry a route's own name.
RESERVED_NAMES = {"apply", "catalogue"}

NAME = re.compile(r"^[a-z][a-z0-9_]{0,23}$")
OPT_VALUE = re.compile(r"^[A-Za-z0-9_.\-]{1,32}$")
MAX_APPENDAGES = 16
MAX_OPTS = 6
CARD_LINE_MAX = 192           # soma_config.cpp's kMaxLine


class PlanError(ValueError):
    """What was sent isn't an appendage plan; the message says which part."""


def clean_one(a) -> dict:
    if not isinstance(a, dict):
        raise PlanError("each appendage must be an object")
    name, kind = a.get("name"), a.get("kind")
    if not isinstance(name, str) or not NAME.match(name):
        raise PlanError("a name is lowercase letters, digits and _, starting with a letter, at most 24")
    if name in RESERVED_NAMES:
        raise PlanError(f"{name!r} is a route's name here; call it something else")
    if kind not in KINDS:
        raise PlanError(f"{name}: kind must be one of {', '.join(KINDS)}")
    spec = KINDS[kind]
    pins = a.get("pins", {})
    if not isinstance(pins, dict):
        raise PlanError(f"{name}: pins must be an object")
    out_pins = {}
    for role, pin in pins.items():
        if role not in spec["pins"]:
            raise PlanError(f"{name}: a {kind} has no pin called {role!r} (it has {', '.join(spec['pins'])})")
        if isinstance(pin, bool) or not isinstance(pin, int) or not 0 <= pin <= 48:
            raise PlanError(f"{name}.{role}: a pin is a GPIO number from 0 to 48")
        out_pins[role] = pin
    for role in spec["required"]:
        if role not in out_pins:
            raise PlanError(f"{name}: a {kind} needs a pin for {role}")
    opts = a.get("opts", {})
    if not isinstance(opts, dict) or len(opts) > MAX_OPTS:
        raise PlanError(f"{name}: opts is an object of at most {MAX_OPTS} settings")
    for k, v in opts.items():
        if not NAME.match(str(k)) or not isinstance(v, str) or not OPT_VALUE.match(v):
            raise PlanError(f"{name}: an option is a short name and a value without spaces")
    on = a.get("on", False)
    if not isinstance(on, bool):
        raise PlanError(f"{name}: on is true or false")
    return {"name": name, "kind": kind, "on": on, "pins": out_pins, "opts": dict(opts)}


def clean_plan(body) -> list[dict]:
    if not isinstance(body, dict) or not isinstance(body.get("appendages"), list):
        raise PlanError('expected {"appendages": [...]}')
    if len(body["appendages"]) > MAX_APPENDAGES:
        raise PlanError(f"at most {MAX_APPENDAGES} appendages")
    out = [clean_one(a) for a in body["appendages"]]
    names = [a["name"] for a in out]
    if len(set(names)) != len(names):
        raise PlanError("two appendages share a name")
    return out


def card_value(a: dict) -> str:
    """What follows the appendage's name on its line: the kind, then its wiring and options."""
    return " ".join([a["kind"]] + [f"{k}={v}" for k, v in a["pins"].items()] + [f"{k}={v}" for k, v in a["opts"].items()])


def card_line(a: dict) -> str:
    """The appendage as one soma.yaml line, the way the firmware reads it."""
    return f"  {a['name']}: {card_value(a)}"


def robot_list(plan: list[dict]) -> dict:
    """The ticked appendages as the robot's /api/config takes them: {"name": "kind key=value ..."}.
    Raises PlanError with every reason the plan can't go as it stands."""
    chk, wrong = check(plan), []
    for a in plan:
        if not a["on"]:
            continue
        if not KINDS[a["kind"]].get("built"):
            wrong.append(f"{a['name']}: the firmware has no {a['kind']} yet, so untick it")
        wrong += [f"{a['name']}: {p}" for p in chk["appendages"][a["name"]]["problems"]]
    if wrong:
        raise PlanError("; ".join(wrong))
    return {a["name"]: card_value(a) for a in plan if a["on"]}


def missing_kinds(plan: list[dict], built_in) -> list[str]:
    """The ticked kinds a robot's build doesn't carry, by its own builtIn list ([{"kind", "version"}]).
    None (firmware from before 2 Dec 2026 doesn't say) checks nothing: the robot still refuses at boot."""
    if not isinstance(built_in, list):
        return []
    have = {b.get("kind") for b in built_in if isinstance(b, dict)}
    return sorted({a["kind"] for a in plan if a["on"]} - have)


def check(plan: list[dict]) -> dict:
    """What the registry would say about this plan at boot, for the appendages switched on: who holds
    each pin, which claims it would refuse, and how much of the free pin budget is used."""
    # pin -> [(who, shareable)]. A pin may be shared only when every claim on it is the same kind's
    # shareable role (both lights' FLASH lines on one PWM: they dim together, switch separately).
    claims: dict[int, list[tuple[str, str]]] = {}
    for a in plan:
        if not a["on"]:
            continue
        shareable = KINDS[a["kind"]]["shareable"]
        for role, pin in a["pins"].items():
            claims.setdefault(pin, []).append((f"{a['name']}.{role}", f"{a['kind']}.{role}" if role in shareable else ""))
    problems = {}
    for pin, who in claims.items():
        shared_as = {s for _, s in who}
        if pin in BASE_PINS:
            problems[pin] = f"the base uses GPIO {pin} ({BASE_PINS[pin]})"
        elif len(who) > 1 and (len(shared_as) != 1 or "" in shared_as):
            problems[pin] = f"GPIO {pin} is claimed by {' and '.join(w for w, _ in who)}"
        elif pin not in FREE_PINS:
            problems[pin] = f"GPIO {pin} isn't one this board brings out"
    by_appendage = {}
    for a in plan:
        bad = [problems[p] for p in a["pins"].values() if a["on"] and p in problems]
        line = card_line(a)
        if len(line) > CARD_LINE_MAX:
            bad.append(f"its card line is {len(line)} characters; the firmware reads at most {CARD_LINE_MAX}")
        by_appendage[a["name"]] = {"ok": not bad, "problems": bad, "card": line}
    used = sorted(p for p in claims if p in FREE_PINS)
    return {
        "pins": {str(p): [w for w, _ in who] for p, who in sorted(claims.items())},
        "problems": [problems[p] for p in sorted(problems)],
        "budget": {"free": len(FREE_PINS), "used": len(used), "left": sorted(set(FREE_PINS) - set(claims))},
        "appendages": by_appendage,
    }


CATALOGUE = Path(__file__).parent / "catalogue"


def catalogue() -> dict[str, dict]:
    """The units Soma knows by name: every catalogue file with `parts` (30 Nov 2026: the Key and the Dual
    Button). A file is one physical unit; its parts are what the firmware drives, each on one wire."""
    import yaml
    out = {}
    for f in sorted(CATALOGUE.glob("*.appendage.yaml")):
        try:
            d = yaml.safe_load(f.read_text(encoding="utf-8")) or {}
        except (OSError, yaml.YAMLError):
            continue
        parts = d.get("parts") if isinstance(d.get("parts"), list) else []
        ports = list(d.get("ports", list(PORT_WIRES)))
        if "B" in ports and "Back" not in ports:
            ports.append("Back")                 # the Proto's back door is Port B's wires (see PORT_WIRES)
        # Every unit is listed, so the list of what a robot can carry is whole (Chad, 30 Nov 2026: LLM module,
        # fan, flashlight, Dual Button, Key). Only one with parts the firmware drives can be added; the rest say why.
        out[f.name.removesuffix(".appendage.yaml")] = {
            "title": d.get("title", f.name), "name": d.get("name", "unit"),
            "attach": d.get("attach", "port"),
            "ports": (ports if d.get("attach", "port") == "port" else []) if parts else [],
            "addable": bool(parts) and not d.get("needs"), "why": d.get("needs"),
            "provides": d.get("provides", []),
            "parts": [{"name": p["name"], "kind": p["kind"], "wire": p.get("wire"), "opts": p.get("opts", {}),
                       "provides": p.get("provides", [])} for p in parts]}
    return out


def from_catalogue(unit: str, port: str, name: str) -> list[dict]:
    """A unit on a port as plan entries, each part's wire turned into that port's GPIO, ticked."""
    units = catalogue()
    if unit not in units:
        raise PlanError(f"there's no unit called {unit!r} in the catalogue: {', '.join(units) or 'none'}")
    u = units[unit]
    if not u["addable"]:
        raise PlanError(f"a {u['title']} can't be added to the list: {u['why'] or 'it has no parts the firmware drives'}")
    stacked = u["attach"] == "stack"     # a module in the stack (the fan): found on the bus, no port
    if not stacked:
        if port not in PORT_WIRES:
            raise PlanError(f"port is one of {', '.join(PORT_WIRES)}: C is the LLM module's serial link")
        if port not in u["ports"]:
            raise PlanError(f"a {u['title']} doesn't go on Port {port} (it takes {', '.join(u['ports'])})")
    name = name or u["name"]
    entries = []
    for part in u["parts"]:
        pins = {}
        if not stacked:
            role = next(iter(KINDS[part["kind"]]["pins"]))
            pins = {role: PORT_WIRES[port][part["wire"]]}
        entries.append(clean_one({"name": part["name"].replace("{name}", name), "kind": part["kind"], "on": True,
                                  "pins": pins, "opts": {k: str(v) for k, v in part["opts"].items()}}))
    return entries


class Appendages:
    """Each body's own parts list (1 Dec 2026, Chad: every body's status shows its own appendages). ?body=<name>
    on every route picks the body; with none it's the driven robot, whose list is the original appendages.json."""

    def __init__(self, link, state: Path):
        self.link = link
        self.state = Path(state)
        self.file = self.state / "appendages.json"

    def target(self, request) -> dict:
        """The body a request is about: its plan file, its address and its token."""
        name = request.query.get("body", "")
        bodies = getattr(self.link, "bodies", None)
        b = None
        if name and bodies is not None:
            b = next((r for r in bodies.load() if r["name"] == name), None)
            if b is None:
                raise web.HTTPNotFound(text=f"no body called {name}")
        if b is None or b["driven"]:
            driven = b["name"] if b else next((r["name"] for r in bodies.load() if r["driven"]), None) if bodies else None
            return {"name": driven, "driven": True, "file": self.file, "url": self.link.args.robot_url,
                    "headers": dict(self.link.robot_headers())}
        return {"name": b["name"], "driven": False, "file": self.state / f"appendages-{b['name']}.json",
                "url": b["url"], "headers": {"X-StackChan-Token": bodies.token_of(b)}}

    def load(self, t: dict) -> list[dict]:
        try:
            return clean_plan(json.loads(t["file"].read_text(encoding="utf-8")))
        except (OSError, ValueError):
            if not t["driven"]:
                return []      # a body Soma doesn't drive starts with nothing on it
            return [dict(a, pins=dict(a["pins"]), opts=dict(a["opts"])) for a in DEFAULT_PLAN]

    async def robot(self, t: dict) -> dict:
        """What the robot itself says it carries. Firmware without the registry has no such route."""
        if not t["url"]:
            return {"reported": False, "why": f"{t['name']} hasn't checked in yet, so there's no address to ask"}
        url = f"{t['url'].rstrip('/')}/api/appendages"
        try:
            async with self.link.http.get(url, headers=t["headers"], timeout=ClientTimeout(total=4)) as r:
                if r.status == 404:
                    return {"reported": False, "why": "this firmware has no appendages yet: it needs a build with the registry"}
                if r.status != 200:
                    return {"reported": False, "why": f"the robot answered {r.status}"}
                got = await r.json()
                # builtIn (2 Dec 2026): the kinds this robot's build carries, with their versions. Older
                # firmware doesn't say, and then nothing is checked against it.
                return {"reported": True, "appendages": got.get("appendages", []), "builtIn": got.get("builtIn")}
        except (ClientError, asyncio.TimeoutError, ValueError) as e:
            return {"reported": False, "why": f"the robot didn't answer: {e or type(e).__name__}"}

    def answer(self, t: dict, plan: list[dict], robot: dict) -> dict:
        return {"body": t["name"], "driven": t["driven"], "plan": plan, "check": check(plan), "kinds": KINDS,
                "free_pins": {str(k): v for k, v in FREE_PINS.items()},
                "robot": robot, "catalogue": catalogue(), "ports": PORT_WIRES}

    async def get(self, request):
        self.link.authorized(request)
        t = self.target(request)
        return web.json_response(self.answer(t, self.load(t), await self.robot(t)))

    async def put(self, request):
        """PUT /appendages: the whole plan, replacing what was kept. A plan with pin problems is still
        kept; they're the point of looking at it. The robot only gets it once the firmware reads it."""
        self.link.authorized(request)
        t = self.target(request)
        try:
            plan = clean_plan(await request.json())
        except PlanError as e:
            raise web.HTTPBadRequest(text=str(e))
        except ValueError:
            raise web.HTTPBadRequest(text="expected JSON")
        self._save(t, plan)
        return web.json_response(self.answer(t, plan, await self.robot(t)))

    def _save(self, t: dict, plan: list[dict]) -> None:
        f = t["file"]
        f.parent.mkdir(parents=True, exist_ok=True)
        tmp = f.with_suffix(".tmp")
        tmp.write_text(json.dumps({"appendages": plan}, indent=1), encoding="utf-8")
        tmp.replace(f)

    async def add_unit(self, request):
        """POST /appendages/catalogue {"unit", "port", "name"?}: a catalogue unit plugged into a port, added to
        the plan ticked, each part on its wire's pin. Parts already in the plan by the same name are replaced.
        Nothing goes to the robot until Send."""
        self.link.authorized(request)
        t = self.target(request)
        try:
            body = await request.json()
            entries = from_catalogue(str(body.get("unit", "")), str(body.get("port", "")), str(body.get("name") or ""))
        except PlanError as e:
            raise web.HTTPBadRequest(text=str(e))
        except (ValueError, AttributeError):
            raise web.HTTPBadRequest(text='expected {"unit", "port", "name"?}')
        names = {e["name"] for e in entries}
        plan = [a for a in self.load(t) if a["name"] not in names] + entries
        try:
            plan = clean_plan({"appendages": plan})
        except PlanError as e:
            raise web.HTTPBadRequest(text=str(e))
        self._save(t, plan)
        return web.json_response(self.answer(t, plan, await self.robot(t)))

    async def _to_robot(self, t: dict, path: str, body: dict):
        """POST to the robot and hand back (status, its JSON). The robot's own refusals come back as
        they are: its reasons are written for a person."""
        if not t["url"]:
            raise web.HTTPConflict(text=f"{t['name']} hasn't checked in yet, so there's no address to send to")
        url = f"{t['url'].rstrip('/')}{path}"
        try:
            async with self.link.http.post(url, headers=t["headers"], json=body, timeout=ClientTimeout(total=8)) as r:
                try:
                    return r.status, await r.json(content_type=None)
                except ValueError:
                    return r.status, None       # not JSON: firmware with no such route answers in plain text
        except (ClientError, asyncio.TimeoutError) as e:
            raise web.HTTPBadGateway(text=f"the robot didn't answer: {e or type(e).__name__}")

    async def apply(self, request):
        """POST /appendages/apply: save the ticked appendages on the robot as its whole list, and restart
        it, since the registry reads the list at boot. Refused, with the reasons, while a ticked one has a
        pin problem or is of a kind the firmware doesn't have: the robot would only refuse it at boot."""
        self.link.authorized(request)
        t = self.target(request)
        plan = self.load(t)
        try:
            lines = robot_list(plan)
        except PlanError as e:
            raise web.HTTPBadRequest(text=str(e))
        missing = missing_kinds(plan, (await self.robot(t)).get("builtIn"))
        if missing:
            raise web.HTTPBadRequest(text=f"{t['name']}'s firmware doesn't carry {', '.join(missing)}: build one "
                                          "with it on the Firmware tab, or untick it")
        status, answer = await self._to_robot(t, "/api/config", {"appendages": lines, "reboot": True})
        if status == 404:
            raise web.HTTPBadGateway(text="this robot's firmware has no /api/config: update it first")
        if status != 200 or "appendages" not in (answer or {}).get("changed", []):
            raise web.HTTPBadGateway(text="the robot didn't take the list: its firmware is from before the "
                                          "appendage registry, or it answered " + str(status))
        return web.json_response({"ok": True, "body": t["name"], "sent": lines, "rebooting": bool(answer.get("rebooting"))})

    async def act(self, request):
        """POST /appendages/<name> {"action": "on", "level": 24, "ms": 5000}: one of that appendage's own
        actions, passed to the robot as it is. The robot's answer and status come back unchanged."""
        self.link.authorized(request)
        name = request.match_info["name"]
        if not NAME.match(name):
            raise web.HTTPBadRequest(text="no appendage has a name like that")
        try:
            body = await request.json()
        except ValueError:
            raise web.HTTPBadRequest(text="expected JSON")
        if not isinstance(body, dict) or not isinstance(body.get("action"), str):
            raise web.HTTPBadRequest(text='expected {"action": "..."}')
        status, answer = await self._to_robot(self.target(request), f"/api/appendages/{name}", body)
        if answer is None:
            raise web.HTTPBadGateway(text="this firmware has no appendages yet: it needs a build with the registry"
                                     if status == 404 else f"the robot answered {status} with something that isn't JSON")
        return web.json_response(answer, status=status)

    def add_routes(self, app: web.Application) -> None:
        app.router.add_get("/appendages", self.get)
        app.router.add_put("/appendages", self.put)
        app.router.add_post("/appendages/apply", self.apply)
        app.router.add_post("/appendages/catalogue", self.add_unit)
        app.router.add_post("/appendages/{name}", self.act)
