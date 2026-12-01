"""/robots/<name>/api/...: a robot's control API through Soma, its own token added here and never handed out."""
from __future__ import annotations

import asyncio
import json

from aiohttp import web
from aiohttp.test_utils import TestClient, TestServer

from seren_soma import voice
from seren_soma.config import load_config


crcs: list = []


def _fake_robot(seen: list):
    async def any_(request):
        body = await request.read()
        seen.append((request.method, request.path, request.query_string, request.headers.get("X-StackChan-Token"), body))
        crcs.append(request.headers.get("X-Face-Crc32"))
        if request.path == "/api/photo":
            return web.Response(body=b"\xff\xd8jpeg", content_type="image/jpeg")
        if request.path == "/api/config":      # as the firmware answers a saved appendage list
            return web.json_response({"ok": True, "changed": ["appendages"], "rebooting": True})
        return web.json_response({"ok": True, "path": request.path})
    app = web.Application()
    app.router.add_route("*", "/{tail:.*}", any_)
    return app


def test_each_robot_gets_its_own_token_and_the_caller_never_sees_one(tmp_path):
    seen: list = []

    async def go():
        main_srv, beta_srv = TestServer(_fake_robot(seen)), TestServer(_fake_robot(seen))
        await main_srv.start_server()
        await beta_srv.start_server()
        y = tmp_path / "soma.yaml"
        y.write_text(f"state_dir: {str(tmp_path / 'state').replace(chr(92), '/')}\nadvertise: 10.0.0.2\n"
                     f"robot:\n  url: http://127.0.0.1:{main_srv.port}\n  token: main-secret\n"
                     "lodestar:\n  url: http://lodestar:6361\n  token: lode-secret\n", encoding="utf-8")
        rt = load_config(str(y)).runtime()
        was = voice.STATE
        voice.use_state(tmp_path / "state")
        try:
            link = voice.Link(rt)
            app = voice.make_app(link, "<html></html>")
            async with TestClient(TestServer(app)) as c:
                auth = {"Authorization": f"Bearer {rt.api_token}"}
                await c.post("/bodies", headers=auth, json={"name": "beta", "url": f"http://127.0.0.1:{beta_srv.port}"})
                beta_token = (tmp_path / "state" / "bodies" / "beta" / "control_token").read_text().strip()
                nope = await c.get("/robots/driven/api/status")
                main = await c.get("/robots/driven/api/status?x=1", headers=auth)
                beta = await c.post("/robots/beta/api/emotion", headers=auth, json={"name": "happy"})
                photo = await c.get("/robots/beta/api/photo", headers=auth)
                face = await c.post("/robots/beta/api/face", data=b"bundle",
                                    headers={**auth, "X-Face-Crc32": "deadbeef", "X-StackChan-Token": "spoofed",
                                             "Content-Type": "application/octet-stream"})
                outside = await c.get("/robots/beta/ota/", headers=auth)
                climb = await c.get("/robots/beta/api/../secret", headers=auth)
                ghost = await c.get("/robots/nobody/api/status", headers=auth)
                return (nope.status, main.status, main.headers["X-Soma-Body"], beta.status, await photo.read(),
                        photo.headers["Content-Type"], outside.status, climb.status, ghost.status, beta_token)
        finally:
            voice.use_state(was)
            await main_srv.close()
            await beta_srv.close()

    nope, main, main_name, beta, photo, ctype, outside, climb, ghost, beta_token = asyncio.run(go())
    assert nope == 401
    assert main == 200 and main_name == "one" and beta == 200
    assert photo == b"\xff\xd8jpeg" and ctype == "image/jpeg"
    assert outside == 404 and climb in (404, 400) and ghost == 404
    by_path = {(m, p): (q, tok, body) for m, p, q, tok, body in seen}
    assert by_path[("GET", "/api/status")] == ("x=1", "main-secret", b"")
    q, tok, body = by_path[("POST", "/api/emotion")]
    assert tok == beta_token and tok != "main-secret" and json.loads(body) == {"name": "happy"}
    _, ftok, fbody = by_path[("POST", "/api/face")]
    assert "deadbeef" in crcs and fbody == b"bundle"
    assert ftok == beta_token                            # a token the caller sends never gets through


def test_night_reaches_every_body_that_has_checked_in_each_with_its_own_token(tmp_path):
    """Psycheion, 30 Nov 2026: night is the house's, and until then only the driven robot dimmed."""
    seen: list = []

    async def go():
        beta_srv = TestServer(_fake_robot(seen))
        await beta_srv.start_server()
        y = tmp_path / "soma.yaml"
        y.write_text(f"state_dir: {str(tmp_path / 'state').replace(chr(92), '/')}\nadvertise: 10.0.0.2\n"
                     "robot:\n  url: http://10.9.9.9:8080\n  token: main-secret\n"
                     "lodestar:\n  url: http://lodestar:6361\n  token: lode-secret\n", encoding="utf-8")
        rt = load_config(str(y)).runtime()
        was = voice.STATE
        voice.use_state(tmp_path / "state")
        try:
            link = voice.Link(rt)
            app = voice.make_app(link, "<html></html>")
            async with TestClient(TestServer(app)) as c:
                auth = {"Authorization": f"Bearer {rt.api_token}"}
                await c.post("/bodies", headers=auth, json={"name": "beta", "url": f"http://127.0.0.1:{beta_srv.port}"})
                await c.post("/bodies", headers=auth, json={"name": "never", "url": "http://127.0.0.1:9"})
                table = json.loads((tmp_path / "state" / "bodies.json").read_text())
                for b in table:
                    if b["name"] == "beta":
                        b["seen"] = 1.0        # it has checked in; "never" hasn't, so it's not sent anything
                (tmp_path / "state" / "bodies.json").write_text(json.dumps(table))
                beta_token = (tmp_path / "state" / "bodies" / "beta" / "control_token").read_text().strip()
                await link._night_to_bodies({"night": {"dimmer": 15, "volume": 30, "brightness": 20}})
                return beta_token
        finally:
            voice.use_state(was)
            await beta_srv.close()

    beta_token = asyncio.run(go())
    posts = [(p, tok, json.loads(body)) for m, p, q, tok, body in seen if m == "POST"]
    assert posts == [("/api/settings", beta_token, {"night": {"dimmer": 15, "volume": 30, "brightness": 20}})]


def test_each_body_has_its_own_parts_list_sent_to_it_with_its_own_token(tmp_path):
    """1 Dec 2026, Chad: every body's status shows its own appendages. ?body= picks the body on every route."""
    seen: list = []

    async def go():
        beta_srv = TestServer(_fake_robot(seen))
        await beta_srv.start_server()
        y = tmp_path / "soma.yaml"
        y.write_text(f"state_dir: {str(tmp_path / 'state').replace(chr(92), '/')}\nadvertise: 10.0.0.2\n"
                     "robot:\n  url: http://10.9.9.9:8080\n  token: main-secret\n"
                     "lodestar:\n  url: http://lodestar:6361\n  token: lode-secret\n", encoding="utf-8")
        rt = load_config(str(y)).runtime()
        was = voice.STATE
        voice.use_state(tmp_path / "state")
        try:
            link = voice.Link(rt)
            app = voice.make_app(link, "<html></html>")
            async with TestClient(TestServer(app)) as c:
                auth = {"Authorization": f"Bearer {rt.api_token}"}
                await c.post("/bodies", headers=auth, json={"name": "beta", "url": f"http://127.0.0.1:{beta_srv.port}"})
                beta_token = (tmp_path / "state" / "bodies" / "beta" / "control_token").read_text().strip()
                fresh = await (await c.get("/appendages?body=beta", headers=auth)).json()
                added = await (await c.post("/appendages/catalogue?body=beta", headers=auth,
                                            json={"unit": "m5-unit-key", "port": "A", "name": "key"})).json()
                main = await (await c.get("/appendages", headers=auth)).json()
                sent = await c.post("/appendages/apply?body=beta", headers=auth)
                ghost = await c.get("/appendages?body=nope", headers=auth)
                return fresh, added, main, sent.status, await sent.json(), ghost.status, beta_token
        finally:
            voice.use_state(was)
            await beta_srv.close()

    fresh, added, main, status, sent, ghost, beta_token = asyncio.run(go())
    assert fresh["body"] == "beta" and fresh["plan"] == [] and not fresh["driven"]   # a new body starts bare
    assert [a["name"] for a in added["plan"]] == ["key", "key_light"]
    assert all(a["name"] not in ("key", "key_light") for a in main["plan"])         # the main's list is untouched
    assert ghost == 404
    posts = [(p, tok, json.loads(body)) for m, p, q, tok, body in seen if m == "POST"]
    assert posts[0][0] == "/api/config" and posts[0][1] == beta_token
    assert posts[0][2]["appendages"] == {"key": "button pin=1", "key_light": "pixel din=2 count=1"}
