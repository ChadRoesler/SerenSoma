"""Step 2 (docs/bodies.md): every listed body its own token, its own card, and known at check-in by it."""
from __future__ import annotations

import asyncio
import json

from aiohttp.test_utils import TestClient, TestServer

from seren_soma import voice
from seren_soma.config import load_config


def _serve(tmp_path, coro, robot="127.0.0.1", token_file=False):
    y = tmp_path / "soma.yaml"
    if token_file:   # the robot's token in a file, as on the NUC: what "make it driven" writes to
        (tmp_path / "state").mkdir(parents=True, exist_ok=True)
        (tmp_path / "state" / "control_token").write_text("robot-secret\n", encoding="utf-8")
        robot_token = f"  token_file: {str(tmp_path / 'state' / 'control_token').replace(chr(92), '/')}\n"
    else:
        robot_token = "  token: robot-secret\n"
    y.write_text(f"state_dir: {str(tmp_path / 'state').replace(chr(92), '/')}\nadvertise: 10.0.0.2\n"
                 f"robot:\n  url: http://{robot}:8080\n{robot_token}"
                 "lodestar:\n  url: http://lodestar:6361\n  token: lode-secret\n", encoding="utf-8")

    async def go():
        rt = load_config(str(y)).runtime()
        was = voice.STATE
        voice.use_state(tmp_path / "state")
        try:
            link = voice.Link(rt)
            app = voice.make_app(link, "<html>the page</html>")
            async with TestClient(TestServer(app)) as client:
                return await coro(client, {"Authorization": f"Bearer {rt.api_token}"}, rt)
        finally:
            voice.use_state(was)
    return asyncio.run(go())


def _token(tmp_path, name):
    return (tmp_path / "state" / "bodies" / name / "control_token").read_text().strip()


def test_a_new_body_gets_its_own_token_kept_out_of_the_table(tmp_path):
    async def go(c, auth, rt):
        r = await c.post("/bodies", headers=auth, json={"name": "kitchen", "bench": True, "occupant": None})
        return await r.json(), rt
    t, rt = _serve(tmp_path, go)
    kitchen = next(b for b in t["bodies"] if b["name"] == "kitchen")
    assert kitchen["url"] is None and "waiting for its first check-in" in kitchen["step"]
    token = _token(tmp_path, "kitchen")
    assert len(token) >= 32 and token != "robot-secret" and token != rt.device_token
    assert token not in (tmp_path / "state" / "bodies.json").read_text()


def test_its_card_carries_its_own_token_and_the_wifi(tmp_path):
    async def go(c, auth, rt):
        await c.post("/bodies", headers=auth, json={"name": "kitchen"})
        r = await c.post("/bodies/kitchen/soma.yaml", headers=auth,
                         json={"wifi": {"ssid": "House", "password": "hunter2"}})
        driven = await c.post("/bodies/one/soma.yaml", headers=auth, json={})
        return r.status, await r.text(), driven.status
    status, card, driven = _serve(tmp_path, go)
    assert status == 200 and f'token: "{_token(tmp_path, "kitchen")}"' in card
    assert "ssid: " in card and "House" in card and "hunter2" in card and "robot-secret" not in card
    assert "voice: " in card and "10.0.0.2" in card
    assert driven == 409


def test_a_listed_body_checking_in_is_known_by_its_token_and_gets_no_voice(tmp_path):
    async def go(c, auth, rt):
        await c.post("/bodies", headers=auth, json={"name": "kitchen"})
        token = _token(tmp_path, "kitchen")
        r = await c.post("/ota/", headers={"X-StackChan-Token": token, "Device-Id": "aa:bb:cc:dd:ee:ff"})
        answer = await r.json()
        t = await (await c.get("/bodies", headers=auth)).json()
        return r.status, answer, t
    status, answer, t = _serve(tmp_path, go, robot="10.9.9.9")   # the driven robot is elsewhere
    assert status == 200 and "websocket" not in answer and "server_time" in answer
    kitchen = next(b for b in t["bodies"] if b["name"] == "kitchen")
    assert kitchen["url"] == "http://127.0.0.1:8080" and kitchen["mac"] == "aa:bb:cc:dd:ee:ff"
    assert kitchen["seen"] and "checked in" in kitchen["step"] and not kitchen["driven"]


def test_a_stranger_is_still_refused_and_the_driven_robots_token_lets_it_in_from_anywhere(tmp_path):
    async def go(c, auth, rt):
        stranger = await c.post("/ota/")
        wrong = await c.post("/ota/", headers={"X-StackChan-Token": "not-anyones"})
        driven = await c.post("/ota/", headers={"X-StackChan-Token": "robot-secret"})
        return stranger.status, wrong.status, driven.status, await driven.json(), rt
    stranger, wrong, driven, answer, rt = _serve(tmp_path, go, robot="10.9.9.9")
    assert stranger == 403 and wrong == 403
    assert driven == 200 and answer["websocket"]["token"] == rt.device_token


def test_renaming_takes_the_token_along_and_removing_takes_it_away(tmp_path):
    async def go(c, auth, rt):
        await c.post("/bodies", headers=auth, json={"name": "kitchen"})
        before = _token(tmp_path, "kitchen")
        await c.post("/bodies/kitchen", headers=auth, json={"rename": "pantry"})
        after = _token(tmp_path, "pantry")
        gone = await c.delete("/bodies/pantry", headers=auth)
        return before, after, gone.status
    before, after, gone = _serve(tmp_path, go)
    assert before == after and gone == 200
    assert not (tmp_path / "state" / "bodies" / "pantry").exists()


def test_asking_a_body_that_hasnt_checked_in_for_its_status_says_so(tmp_path):
    async def go(c, auth, rt):
        await c.post("/bodies", headers=auth, json={"name": "kitchen"})
        r = await c.get("/bodies/kitchen/status", headers=auth)
        return r.status, await r.text()
    status, why = _serve(tmp_path, go)
    assert status == 409 and "hasn't checked in" in why


def test_the_driven_robot_that_moves_is_followed_by_its_token_and_still_after_a_restart(tmp_path):
    """30 Nov 2026: a new DHCP lease moved the robot from .201 to .154; it checked in with its token and
    Soma kept talking to .201. Now the check-in moves Soma with it, and a restart remembers."""
    async def go(c, auth, rt):
        r = await c.post("/ota/", headers={"X-StackChan-Token": "robot-secret", "Device-Id": "68:ee:8f:d7:46:2c"})
        t = await (await c.get("/bodies", headers=auth)).json()
        return r.status, (await r.json())["websocket"]["token"] == rt.device_token, t, rt
    status, voice_ok, t, rt = _serve(tmp_path, go, robot="10.9.9.9")
    one = t["bodies"][0]
    assert status == 200 and voice_ok and one["driven"] and one["url"] == "http://127.0.0.1:8080"
    assert rt.robot_url == "http://127.0.0.1:8080" and rt.device == "127.0.0.1" and "127.0.0.1" in rt.device_from

    async def after(c, auth, rt):                                # same config (still .9), same table
        return rt
    rt2 = _serve(tmp_path, after, robot="10.9.9.9")
    assert rt2.robot_url == "http://127.0.0.1:8080" and rt2.device == "127.0.0.1"


def test_a_config_pointed_elsewhere_on_purpose_wins_over_the_table(tmp_path):
    async def go(c, auth, rt):
        await c.post("/ota/", headers={"X-StackChan-Token": "robot-secret"})
        return rt
    _serve(tmp_path, go, robot="10.9.9.9")
    rt = _serve(tmp_path, lambda c, auth, rt: asyncio.sleep(0, rt), robot="10.7.7.7")
    assert rt.robot_url == "http://10.7.7.7:8080"
    table = json.loads((tmp_path / "state" / "bodies.json").read_text())
    assert table[0]["url"] == "http://10.7.7.7:8080" and table[0]["configured"] == "http://10.7.7.7:8080"


def test_wipe_every_body_then_set_two_up_and_make_one_driven(tmp_path):
    """30 Nov 2026, Chad: wipe every body, set each head up fresh, then pick which one Soma drives."""
    async def go(c, auth, rt):
        refused = await c.request("DELETE", "/bodies", headers=auth, json={})
        await c.post("/bodies", headers=auth, json={"name": "doomed"})
        wiped = await (await c.request("DELETE", "/bodies", headers=auth, json={"confirm": "wipe every body"})).json()
        still_empty = await (await c.get("/bodies", headers=auth)).json()       # nothing reseeds by itself
        gone = not (tmp_path / "state" / "bodies").exists()
        await c.post("/bodies", headers=auth, json={"name": "main"})
        await c.post("/bodies", headers=auth, json={"name": "beta", "bench": True})
        main_t, beta_t = _token(tmp_path, "main"), _token(tmp_path, "beta")
        # main checks in with its own token from wherever DHCP put it (here: 127.0.0.1, which is robot.url too)
        quiet = await (await c.post("/ota/", headers={"X-StackChan-Token": main_t})).json()
        made = await c.post("/bodies/main", headers=auth, json={"driven": True})
        voiced = await (await c.post("/ota/", headers={"X-StackChan-Token": main_t})).json()
        beta_quiet = await (await c.post("/ota/", headers={"X-StackChan-Token": beta_t})).json()
        file_t = (tmp_path / "state" / "control_token").read_text().strip()
        switched = await c.post("/bodies/beta", headers=auth, json={"driven": True})
        after = await (await c.get("/bodies", headers=auth)).json()
        main_kept = _token(tmp_path, "main")
        return (refused.status, wiped, still_empty, gone, quiet, made.status, voiced, beta_quiet, file_t,
                main_t, beta_t, switched.status, after, main_kept, rt)
    (refused, wiped, still_empty, gone, quiet, made, voiced, beta_quiet, file_t, main_t, beta_t, switched, after,
     main_kept, rt) = _serve(tmp_path, go, token_file=True)
    assert refused == 400 and wiped["bodies"] == [] and still_empty["bodies"] == [] and gone
    assert "websocket" not in quiet                      # at robot.url, but listed: not promoted by its address
    assert made == 200 and "websocket" in voiced and "websocket" not in beta_quiet
    assert file_t == main_t                              # its token is the robot token now
    assert switched == 200
    assert {b["name"]: b["driven"] for b in after["bodies"]} == {"main": False, "beta": True}
    assert main_kept == main_t                           # main keeps its identity as a listed body
    assert (tmp_path / "state" / "control_token").read_text().strip() == beta_t


def test_firmware_goes_to_the_body_it_was_armed_for(tmp_path):
    """30 Nov 2026, Chad: 'if i have both up who gets what?' Each install names its body; the offer goes out
    at that body's own check-in, known by its token, and nowhere else."""
    from seren_soma import firmware as fw

    async def go(c, auth, rt):
        fw.stage_bytes(tmp_path / "state", "0.0.0-dev.1130.1633", b"\xe9" + b"\0" * 4095, "uploaded")
        await c.post("/bodies", headers=auth, json={"name": "beta", "bench": True})
        beta_t = _token(tmp_path, "beta")
        await c.post("/ota/", headers={"X-StackChan-Token": beta_t})          # beta checks in once: Soma knows it
        armed = await c.post("/firmware/install", headers=auth,
                             json={"version": "0.0.0-dev.1130.1633", "body": "beta", "reboot": False})
        main = await (await c.post("/ota/", headers={"X-StackChan-Token": "robot-secret"})).json()
        beta = await (await c.post("/ota/", headers={"X-StackChan-Token": beta_t})).json()
        again = await (await c.post("/ota/", headers={"X-StackChan-Token": beta_t})).json()
        image = await c.get("/firmware/image/soma-0.0.0-dev.1130.1633.bin")   # from beta's address
        listing = await (await c.get("/firmware", headers=auth)).json()
        ghost = await c.post("/firmware/install", headers=auth, json={"version": "0.0.0-dev.1130.1633", "body": "nope"})
        return armed.status, main, beta, again, image.status, listing, ghost.status
    armed, main, beta, again, image, listing, ghost = _serve(tmp_path, go, robot="10.9.9.9")
    assert armed == 200
    assert "firmware" not in main                                    # the driven robot doesn't take beta's
    assert beta["firmware"]["version"] == "0.0.0-dev.1130.1633"      # beta does, at its own check-in
    assert "firmware" not in again                                   # once
    assert image == 200                                              # and may download it from where it is
    assert {b["name"] for b in listing["bodies"]} == {"one", "beta"} and ghost == 404
