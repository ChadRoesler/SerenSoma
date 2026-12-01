"""The body table (docs/bodies.md, step 1): seeded with the robot Soma drives, everything else listed."""
from __future__ import annotations

import asyncio
import json

from aiohttp.test_utils import TestClient, TestServer

from seren_soma import voice
from seren_soma.config import load_config


def _cfg(tmp_path, robot="127.0.0.1"):
    y = tmp_path / "soma.yaml"
    y.write_text(f"state_dir: {str(tmp_path / 'state').replace(chr(92), '/')}\nadvertise: 10.0.0.2\n"
                 f"robot:\n  url: http://{robot}:8080\n  token: robot-secret\n"
                 "lodestar:\n  url: http://lodestar:6361\n  token: lode-secret\n", encoding="utf-8")
    return load_config(str(y))


def _serve(tmp_path, coro):
    async def go():
        rt = _cfg(tmp_path).runtime()
        was = voice.STATE
        voice.use_state(tmp_path / "state")
        try:
            link = voice.Link(rt)
            app = voice.make_app(link, "<html>the page</html>")
            async with TestClient(TestServer(app)) as client:
                return await coro(client, {"Authorization": f"Bearer {rt.api_token}"})
        finally:
            voice.use_state(was)
    return asyncio.run(go())


def test_the_driven_robot_is_body_one_with_wren_in_it(tmp_path):
    async def go(c, auth):
        assert (await c.get("/bodies")).status == 401
        return await (await c.get("/bodies", headers=auth)).json()
    t = _serve(tmp_path, go)
    assert t["driven"] == "one"
    one = t["bodies"][0]
    assert one["url"] == "http://127.0.0.1:8080" and one["occupant"] == "wren" and one["driven"]
    assert not one["bench"] and not one["vacant"]
    assert json.loads((tmp_path / "state" / "bodies.json").read_text())[0]["name"] == "one"


def test_a_second_body_is_listed_not_driven_and_can_be_a_bench(tmp_path):
    async def go(c, auth):
        r = await c.post("/bodies", headers=auth, json={"name": "bench", "url": "http://192.168.0.202:8080",
                                                         "bench": True, "occupant": None})
        assert r.status == 200, await r.text()
        dup = await c.post("/bodies", headers=auth, json={"name": "bench", "url": "http://192.168.0.203:8080"})
        same = await c.post("/bodies", headers=auth, json={"name": "two", "url": "http://192.168.0.202:8080"})
        return await r.json(), dup.status, same.status
    t, dup, same = _serve(tmp_path, go)
    bench = next(b for b in t["bodies"] if b["name"] == "bench")
    assert bench["bench"] and bench["vacant"] and not bench["driven"] and "waiting for its first check-in" in bench["step"]
    assert dup == 400 and same == 400


def test_embodying_moves_the_occupant_and_vacating_leaves_it_empty(tmp_path):
    async def go(c, auth):
        await c.post("/bodies", headers=auth, json={"name": "kitchen", "url": "http://192.168.0.202:8080"})
        await c.post("/bodies/kitchen", headers=auth, json={"occupant": "wren"})    # one wren, two bodies
        both = await (await c.get("/bodies", headers=auth)).json()
        await c.post("/bodies/one", headers=auth, json={"occupant": None})          # she moved to the kitchen
        moved = await (await c.get("/bodies", headers=auth)).json()
        return both, moved
    both, moved = _serve(tmp_path, go)
    assert [b["occupant"] for b in both["bodies"]] == ["wren", "wren"]
    assert {b["name"]: b["occupant"] for b in moved["bodies"]} == {"one": None, "kitchen": "wren"}
    assert "not acted on yet" in moved["note"]


def test_renaming_works_and_the_driven_body_keeps_its_address_and_place(tmp_path):
    async def go(c, auth):
        r = await c.post("/bodies/one", headers=auth, json={"rename": "desk"})
        readdress = await c.post("/bodies/desk", headers=auth, json={"url": "http://10.0.0.9:8080"})
        drop = await c.delete("/bodies/desk", headers=auth)
        return await r.json(), readdress.status, await readdress.text(), drop.status
    t, readdress, why, drop = _serve(tmp_path, go)
    assert t["driven"] == "desk" and t["bodies"][0]["occupant"] == "wren"
    assert readdress == 400 and "follows its check-ins" in why
    assert drop == 409


def test_bad_names_urls_and_keys_are_refused_plainly(tmp_path):
    async def go(c, auth):
        out = []
        for body in ({"name": "Kitchen Bot", "url": "http://x:8080"}, {"name": "ok", "url": "ftp://x"},
                     {"name": "../x", "url": "http://x:8080"}):
            out.append((await c.post("/bodies", headers=auth, json=body)).status)
        out.append((await c.post("/bodies/one", headers=auth, json={"occupant": "Wren!"})).status)
        out.append((await c.post("/bodies/one", headers=auth, json={"colour": "teal"})).status)
        out.append((await c.post("/bodies/nobody", headers=auth, json={"bench": True})).status)
        return out
    assert _serve(tmp_path, go) == [400, 400, 400, 400, 400, 404]
