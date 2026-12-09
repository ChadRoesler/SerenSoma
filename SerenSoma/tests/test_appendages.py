"""Appendages: the plan kept in the state folder, checked against the pins the base uses, and the
robot's own list passed through once firmware has one."""
from __future__ import annotations

import asyncio
import json

import pytest
from aiohttp import web
from aiohttp.test_utils import TestClient, TestServer

from seren_soma import appendages as ap, voice
from seren_soma.config import load_config


def _light(name, en, flash=None, on=True):
    pins = {"en": en} | ({"flash": flash} if flash is not None else {})
    return {"name": name, "kind": "flashlight", "on": on, "pins": pins, "opts": {}}


# -- the plan ------------------------------------------------------------------------------------

def test_the_default_plan_is_clean_and_fits_the_budget():
    plan = ap.clean_plan({"appendages": ap.DEFAULT_PLAN})
    c = ap.check(plan)
    assert c["problems"] == [] and all(a["ok"] for a in c["appendages"].values())
    assert c["budget"]["used"] <= c["budget"]["free"]


@pytest.mark.parametrize("bad, says", [
    ({"name": "Left", "kind": "flashlight", "pins": {"en": 8}}, "lowercase"),
    ({"name": "x", "kind": "taser", "pins": {}}, "kind must be"),
    ({"name": "x", "kind": "flashlight", "pins": {}}, "needs a pin for en"),
    ({"name": "x", "kind": "flashlight", "pins": {"en": 8, "beam": 9}}, "no pin called 'beam'"),
    ({"name": "x", "kind": "flashlight", "pins": {"en": 49}}, "GPIO number"),
    ({"name": "x", "kind": "flashlight", "pins": {"en": True}}, "GPIO number"),
    ({"name": "x", "kind": "switch", "pins": {"in": 10}, "opts": {"follows": "a b"}}, "without spaces"),
])
def test_a_plan_that_isnt_one_is_refused_and_says_why(bad, says):
    with pytest.raises(ap.PlanError, match=says):
        ap.clean_plan({"appendages": [bad]})


def test_two_with_one_name_are_refused():
    with pytest.raises(ap.PlanError, match="share a name"):
        ap.clean_plan({"appendages": [_light("l", 8), _light("l", 9)]})


def test_two_lights_cant_share_an_enable():
    clash = ap.check(ap.clean_plan({"appendages": [_light("a", 8), _light("b", 8)]}))
    assert clash["problems"] == ["GPIO 8 is claimed by a.en and b.en"]
    assert not clash["appendages"]["a"]["ok"] and not clash["appendages"]["b"]["ok"]


def test_a_stock_flashlight_has_no_dimming_line():
    # the white-wire mod isn't built, and the firmware refuses a line with flash= in it
    with pytest.raises(ap.PlanError, match="no pin called 'flash'"):
        ap.clean_plan({"appendages": [_light("a", 8, 5)]})


def test_the_bodys_infrared_pins_are_not_free():
    plan = [{"name": "sw2", "kind": "switch", "on": True, "pins": {"in": 10}, "opts": {}},
            {"name": "sw", "kind": "switch", "on": True, "pins": {"in": 5}, "opts": {}}]
    assert ap.check(ap.clean_plan({"appendages": plan}))["problems"] == [
        "the base uses GPIO 5 (the body's infrared LED)", "the base uses GPIO 10 (the body's infrared receiver)"]
    assert set(ap.FREE_PINS) == {1, 2, 8, 9}             # Port C is the LLM module's serial link (30 Nov 2026)


def test_the_default_plan_is_what_is_plugged_in():
    assert ap.robot_list(ap.clean_plan({"appendages": ap.DEFAULT_PLAN})) == {"light": "flashlight en=9"}


def test_what_goes_to_the_robot_is_the_ticked_ones_and_only_if_they_can_work():
    off = {"name": "sw", "kind": "switch", "on": False, "pins": {"in": 1}, "opts": {}}
    assert ap.robot_list(ap.clean_plan({"appendages": [_light("light", 9), off]})) == {"light": "flashlight en=9"}
    with pytest.raises(ap.PlanError, match="the firmware has no switch yet"):
        ap.robot_list(ap.clean_plan({"appendages": [_light("light", 9), dict(off, on=True)]}))
    with pytest.raises(ap.PlanError, match="a: GPIO 8 is claimed by a.en and b.en"):
        ap.robot_list(ap.clean_plan({"appendages": [_light("a", 8), _light("b", 8)]}))
    assert ap.robot_list(ap.clean_plan({"appendages": [_light("light", 9, on=False)]})) == {}
    with pytest.raises(ap.PlanError, match="route's name"):
        ap.clean_plan({"appendages": [_light("apply", 9)]})


def test_base_pins_and_pins_the_board_doesnt_bring_out_are_refused():
    c = ap.check(ap.clean_plan({"appendages": [_light("a", 6), _light("b", 21)]}))
    assert c["problems"] == ["the base uses GPIO 6 (servo bus TX)", "GPIO 21 isn't one this board brings out"]


def test_an_appendage_switched_off_claims_nothing():
    c = ap.check(ap.clean_plan({"appendages": [_light("a", 8), _light("b", 8, on=False)]}))
    assert c["problems"] == [] and c["pins"] == {"8": ["a.en"]} and c["appendages"]["b"]["ok"]


def test_the_card_line_is_what_the_firmware_will_read():
    a = ap.clean_one({"name": "sw", "kind": "switch", "on": True, "pins": {"in": 10}, "opts": {"follows": "ears.temp"}})
    assert ap.card_line(a) == "  sw: switch in=10 follows=ears.temp"
    fan = ap.clean_one({"name": "fan", "kind": "fan", "on": True, "pins": {}, "opts": {"addr": "0x18"}})
    assert ap.card_line(fan) == "  fan: fan addr=0x18"          # in the stack: no pins, its address


# -- the routes ----------------------------------------------------------------------------------

def _serve(tmp_path, go, robot_has_appendages=False, seen=None):
    """seen: a list the stand-in robot appends (path, token header, body) to, for every POST it gets."""
    async def listing(request):
        return web.json_response({"appendages": [{"name": "light_left", "kind": "flashlight", "ok": True}]})

    async def config(request):
        body = await request.json()
        seen.append((request.path, request.headers.get("X-StackChan-Token"), body))
        return web.json_response({"ok": True, "changed": ["appendages"] if "appendages" in body else [], "rebooting": True})

    async def act(request):
        body = await request.json()
        seen.append((request.path, request.headers.get("X-StackChan-Token"), body))
        if request.match_info["name"] != "light":
            return web.json_response({"ok": False, "error": "no appendage is called that"}, status=404)
        if body.get("level", 1) > 100:
            return web.json_response({"ok": False, "error": "level is 1 to 100"}, status=400)
        return web.json_response({"ok": True, "name": "light", "state": {"on": body["action"] != "off"}})

    async def run():
        robot = web.Application()
        if robot_has_appendages:
            robot.router.add_get("/api/appendages", listing)
            robot.router.add_post("/api/config", config)
            robot.router.add_post("/api/appendages/{name}", act)
        async with TestServer(robot) as robot_server:
            state = tmp_path / "state"
            y = tmp_path / "soma.yaml"
            y.write_text(f"state_dir: {str(state).replace(chr(92), '/')}\nadvertise: 10.0.0.2\n"
                         f"robot:\n  url: {str(robot_server.make_url('')).rstrip('/')}\n  token: robot-secret\n"
                         "lodestar:\n  url: http://lodestar:6361\n  token: t\n", encoding="utf-8")
            link = voice.Link(load_config(str(y)).runtime())
            async with TestClient(TestServer(voice.make_app(link))) as client:
                return await go(client, {"Authorization": f"Bearer {link.token}"}, state)
    return asyncio.run(run())


def test_the_plan_is_kept_and_the_robot_without_a_registry_is_said_plainly(tmp_path):
    async def go(client, auth, state):
        first = await (await client.get("/appendages", headers=auth)).json()
        bad = await client.put("/appendages", headers=auth, json={"appendages": [{"name": "x", "kind": "taser"}]})
        put = await client.put("/appendages", headers=auth, json={"appendages": [_light("a", 8), _light("b", 8)]})
        again = await (await client.get("/appendages", headers=auth)).json()
        unasked = await client.get("/appendages")
        return first, bad.status, put.status, again, unasked.status, state
    first, bad, put, again, unasked, state = _serve(tmp_path, go)
    assert [a["name"] for a in first["plan"]] == [a["name"] for a in ap.DEFAULT_PLAN]
    assert first["robot"] == {"reported": False, "why": "this firmware has no appendages yet: it needs a build with the registry"}
    assert (bad, put, unasked) == (400, 200, 401)
    assert again["check"]["problems"] == ["GPIO 8 is claimed by a.en and b.en"]     # kept anyway: that's the point
    assert len(json.loads((state / "appendages.json").read_text(encoding="utf-8"))["appendages"]) == 2


def test_the_robots_own_list_is_passed_through_once_it_has_one(tmp_path):
    async def go(client, auth, state):
        return await (await client.get("/appendages", headers=auth)).json()
    body = _serve(tmp_path, go, robot_has_appendages=True)
    assert body["robot"] == {"reported": True, "appendages": [{"name": "light_left", "kind": "flashlight", "ok": True}],
                             "builtIn": None}      # firmware from before 2 Dec 2026 doesn't list its kinds


def test_send_to_the_robot_saves_the_ticked_ones_and_restarts_it(tmp_path):
    seen = []

    async def go(client, auth, state):
        sent = await client.post("/appendages/apply", headers=auth)
        await client.put("/appendages", headers=auth, json={"appendages": [_light("a", 8), _light("b", 8)]})
        clash = await client.post("/appendages/apply", headers=auth)
        return sent.status, await sent.json(), clash.status, await clash.text(), (await client.post("/appendages/apply")).status
    status, body, clash, why, unasked = _serve(tmp_path, go, robot_has_appendages=True, seen=seen)
    assert (status, body) == (200, {"ok": True, "body": "one", "sent": {"light": "flashlight en=9"}, "rebooting": True})
    assert seen == [("/api/config", "robot-secret", {"appendages": {"light": "flashlight en=9"}, "reboot": True})]
    assert clash == 400 and "GPIO 8 is claimed" in why and unasked == 401      # a plan that can't work never reaches it


def test_an_action_goes_to_the_robot_and_its_answer_comes_back_as_it_is(tmp_path):
    seen = []

    async def go(client, auth, state):
        on = await client.post("/appendages/light", headers=auth, json={"action": "on", "level": 24, "ms": 5000})
        too = await client.post("/appendages/light", headers=auth, json={"action": "on", "level": 150})
        nobody = await client.post("/appendages/lamp", headers=auth, json={"action": "on"})
        shapeless = await client.post("/appendages/light", headers=auth, json={"level": 3})
        unasked = await client.post("/appendages/light", json={"action": "off"})
        return (on.status, await on.json(), too.status, await too.json(), nobody.status, await nobody.json(),
                shapeless.status, unasked.status)
    on, on_body, too, too_body, nobody, nobody_body, shapeless, unasked = _serve(
        tmp_path, go, robot_has_appendages=True, seen=seen)
    assert (on, on_body) == (200, {"ok": True, "name": "light", "state": {"on": True}})
    assert seen[0] == ("/api/appendages/light", "robot-secret", {"action": "on", "level": 24, "ms": 5000})
    assert (too, too_body["error"]) == (400, "level is 1 to 100")          # the robot's own reason, untouched
    assert (nobody, nobody_body["error"]) == (404, "no appendage is called that")
    assert (shapeless, unasked) == (400, 401) and len(seen) == 3            # neither of those reached the robot


def test_firmware_from_before_the_registry_is_said_plainly_for_actions_too(tmp_path):
    async def go(client, auth, state):
        r = await client.post("/appendages/light", headers=auth, json={"action": "on"})
        a = await client.post("/appendages/apply", headers=auth)
        return r.status, await r.text(), a.status
    status, text, apply_status = _serve(tmp_path, go)
    assert status == 502 and "needs a build with the registry" in text and apply_status == 502




# ── units from the catalogue (30 Nov 2026: Chad's Unit Key on Port A, Dual Button on Port B) ──

def test_the_catalogue_knows_the_key_and_the_dual_button():
    units = ap.catalogue()
    assert {"m5-unit-key", "m5-unit-dual-button"} <= set(units)
    assert {"m5-flashlight-u152", "m5-module-fan-v11", "m5-module-llm"} <= set(units)   # all five, Chad's list
    assert units["m5-flashlight-u152"]["addable"]
    assert units["m5-module-fan-v11"]["addable"] and units["m5-module-fan-v11"]["attach"] == "stack"
    assert not units["m5-module-llm"]["addable"] and units["m5-module-llm"]["attach"] == "stack"
    key = units["m5-unit-key"]
    assert [(p["kind"], p["wire"]) for p in key["parts"]] == [("button", "white"), ("pixel", "yellow")]
    assert key["parts"][1]["provides"] == ["indicator"]    # a pixel is never a lamp


def test_a_unit_on_a_port_becomes_its_parts_on_that_ports_pins():
    key = ap.from_catalogue("m5-unit-key", "A", "key")
    assert ap.robot_list(key) == {"key": "button pin=1", "key_light": "pixel din=2 count=1"}
    duo = ap.from_catalogue("m5-unit-dual-button", "B", "buttons")
    assert ap.robot_list(duo) == {"buttons_red": "button pin=9", "buttons_blue": "button pin=8"}
    both = ap.clean_plan({"appendages": key + duo})
    assert ap.check(both)["problems"] == [] and len(ap.robot_list(both)) == 4


def test_port_c_and_strangers_are_refused_plainly():
    with pytest.raises(ap.PlanError, match="LLM module"):
        ap.from_catalogue("m5-unit-key", "C", "key")
    with pytest.raises(ap.PlanError, match="no unit called"):
        ap.from_catalogue("m5-unit-toaster", "A", "toast")
    bad = [{"name": "k", "kind": "button", "on": True, "pins": {"pin": 17}, "opts": {}}]
    assert "LLM module" in ap.check(ap.clean_plan({"appendages": bad}))["problems"][0]


def test_the_flashlight_and_the_fan_come_from_the_catalogue_and_the_module_says_why_not():
    assert ap.robot_list(ap.from_catalogue("m5-flashlight-u152", "B", "light")) == {"light": "flashlight en=9"}
    # the fan is in the stack (2 Dec 2026): no port, no pins, found at its bus address; the port is ignored
    assert ap.robot_list(ap.from_catalogue("m5-module-fan-v11", "", "fan")) == {"fan": "fan addr=0x18"}
    assert ap.robot_list(ap.from_catalogue("m5-module-fan-v11", "C", "fan")) == {"fan": "fan addr=0x18"}
    with pytest.raises(ap.PlanError, match="SerenGanglion"):
        ap.from_catalogue("m5-module-llm", "A", "llm")


def test_three_grove_units_on_two_ports_is_caught_before_it_reaches_the_robot():
    plan = ap.clean_plan({"appendages": ap.from_catalogue("m5-unit-key", "A", "key")
                          + ap.from_catalogue("m5-unit-dual-button", "B", "buttons")
                          + ap.from_catalogue("m5-flashlight-u152", "B", "light")})
    assert any("9" in p for p in ap.check(plan)["problems"])     # the flashlight and the red button both want G9
    with pytest.raises(ap.PlanError):
        ap.robot_list(plan)


def test_a_kind_the_robots_build_doesnt_carry_is_named_before_it_goes():
    plan = ap.clean_plan({"appendages": ap.from_catalogue("m5-module-fan-v11", "", "fan")
                          + ap.from_catalogue("m5-flashlight-u152", "B", "light")})
    built = [{"kind": "flashlight", "version": "1.0.0"}, {"kind": "button", "version": "1.0.0"}]
    assert ap.missing_kinds(plan, built) == ["fan"]
    assert ap.missing_kinds(plan, None) == []          # older firmware doesn't say: the robot refuses at boot
    assert ap.missing_kinds(plan, built + [{"kind": "fan", "version": "1.0.0"}]) == []


def test_the_proto_back_port_is_port_b_by_another_door():
    # Chad's back-facing Grove socket on a Proto 13.2 (6 Dec 2026): jumpered to the holes printed G26/G36,
    # which on a CoreS3 are G9/G8. A headlight there is on G9, and a second unit in the plate's Port B clashes.
    assert ap.robot_list(ap.from_catalogue("m5-flashlight-u152", "Back", "headlight")) == {"headlight": "flashlight en=9"}
    assert "Back" in ap.catalogue()["m5-unit-key"]["ports"]
    both = ap.clean_plan({"appendages": ap.from_catalogue("m5-flashlight-u152", "Back", "headlight")
                          + ap.from_catalogue("m5-unit-dual-button", "B", "buttons")})
    assert any("GPIO 9" in p for p in ap.check(both)["problems"])
