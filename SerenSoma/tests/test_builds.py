"""Firmware built with a body's chosen appendages (builds.py, 2 Dec 2026). The toolchain is mocked; git is real."""
import asyncio
import shutil
import subprocess
from pathlib import Path

import pytest

from seren_soma import builds, firmware as fw

pytestmark = pytest.mark.skipif(shutil.which("git") is None, reason="needs git")

IMAGE = bytes([0xE9]) + b"\0" * 4095


def _git(repo: Path, *args: str) -> str:
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True, text=True).stdout


def _kind(repo: Path, name: str, version: str) -> None:
    d = repo / "firmware" / "appendages" / f"appendage_{name}"
    d.mkdir(parents=True, exist_ok=True)
    (d / "idf_component.yml").write_text(f'version: "{version}"\ndescription: "the {name}"\n', encoding="utf-8")


@pytest.fixture
def repo(tmp_path):
    r = tmp_path / "SerenSoma"
    (r / "firmware").mkdir(parents=True)
    _git(r, "init", "-q")
    _git(r, "config", "user.email", "t@example.com")
    _git(r, "config", "user.name", "t")
    (r / "firmware" / "fetch_repos.py").write_text("print('fetched')\n", encoding="utf-8")
    _git(r, "add", ".")
    _git(r, "commit", "-qm", "before appendage builds")
    _git(r, "tag", "fw-v0.9.0")
    _kind(r, "core", "1.0.0")
    for k in ("flashlight", "fan", "button", "pixel"):
        _kind(r, k, "1.0.0")
    _git(r, "add", ".")
    _git(r, "commit", "-qm", "kinds as components")
    _git(r, "tag", "fw-v1.0.0")
    return r


class FakeToolchain:
    """Writes stack-chan.bin where the build would, says ninja's [n/total], and counts what ran."""

    def __init__(self, code: int = 0):
        self.code, self.ran = code, []

    async def __call__(self, cmd, cwd, env, on_line):
        self.ran.append((cmd[0], dict(env)))
        if cmd[0] == "build":
            on_line("[1/4] compiling")
            on_line("[3/4] linking")
            if self.code == 0:
                Path(cmd[1], "stack-chan.bin").write_bytes(IMAGE)
            else:
                on_line("fan.cpp:12: error: something")
            return self.code
        return 0                    # fetching the dependencies works


def _builder(tmp_path, repo, tool):
    idf = tmp_path / "idf"
    idf.mkdir(exist_ok=True)
    (idf / "export.sh").write_text("", encoding="utf-8")
    b = builds.Builder(tmp_path / "state", builds.BuildConfig(source=str(repo), toolchain="local", idf_path=str(idf)),
                       runner=tool)
    b._fetch_cmd = lambda src: ["fetch"]
    b._build_cmd = lambda src, work, job: ["build", str(work)]
    return b


def _wait(b):
    async def go():
        while b.job.state not in ("done", "failed"):
            await asyncio.sleep(0.01)
    return go()


def test_a_recipe_is_named_by_what_goes_into_it():
    base = {"commit": "a" * 40, "kinds": {"fan": "1.0.0"}, "toolchain": "docker:espressif/idf:v6.1"}
    h = builds.recipe_hash(base)
    assert len(h) == 8 and h == builds.recipe_hash(dict(base))
    assert h != builds.recipe_hash(dict(base, kinds={"fan": "1.0.1"}))          # a new kind version is a new image
    assert h != builds.recipe_hash(dict(base, kinds={"fan": "1.0.0", "pixel": "1.0.0"}))
    assert builds.version_for("1.0.0", h) == f"1.0.0+{h}"
    long = builds.version_for("1.0.0-a-very-long-prerelease-name", h)
    assert len(long) <= 32 and long.endswith(f"+{h}")                          # the base is cut, never the hash


def test_a_base_says_which_kinds_it_can_carry_and_refuses_the_rest(tmp_path, repo):
    b = _builder(tmp_path, repo, FakeToolchain())

    async def go():
        kinds = await b.kinds_at("fw-v1.0.0")
        assert set(kinds) == {"flashlight", "fan", "button", "pixel"} and kinds["fan"]["version"] == "1.0.0"
        assert [x["ref"] for x in await b.bases()] == ["fw-v1.0.0", "HEAD"]      # 0.9.0 predates the kinds
        with pytest.raises(builds.BuildError, match="before appendage builds"):
            await b.kinds_at("fw-v0.9.0")
        with pytest.raises(builds.BuildError, match="has no taser"):
            await b.plan("fw-v1.0.0", ["fan", "taser"])
        with pytest.raises(builds.BuildError, match="isn't a ref"):
            await b.plan("--upload-pack=evil", ["fan"])
        recipe = await b.plan("fw-v1.0.0", ["pixel", "fan", "fan"])
        assert recipe["kinds"] == {"fan": "1.0.0", "pixel": "1.0.0"} and recipe["version"].startswith("1.0.0+")
    asyncio.run(go())


def test_a_build_is_staged_with_its_recipe_and_the_same_recipe_comes_from_the_cache(tmp_path, repo):
    tool = FakeToolchain()
    b = _builder(tmp_path, repo, tool)

    async def go():
        first = await b.start("fw-v1.0.0", ["flashlight", "fan", "button", "pixel"])
        assert first["cached"] is False
        await _wait(b)
        assert b.job.state == "done" and b.job.progress == 100, b.job.error
        assert [c for c, _ in tool.ran] == ["fetch", "build"]
        env = tool.ran[1][1]
        assert env == {"SOMA_APPENDAGES": "button,fan,flashlight,pixel", "SOMA_FW_VERSION": b.job.version}
        staged = fw.find(tmp_path / "state", b.job.version)
        assert staged is not None and staged.recipe["kinds"]["fan"] == "1.0.0"
        assert staged.source.startswith("built: fw-v1.0.0 + button 1.0.0")

        again = await b.start("fw-v1.0.0", ["pixel", "button", "fan", "flashlight"])   # same recipe, any order
        assert again["cached"] is True and again["staged"]["version"] == b.job.version
        assert len(tool.ran) == 2                                                       # nothing built twice

        other = await b.start("fw-v1.0.0", [])                                          # a build with none
        assert other["cached"] is False
        await _wait(b)
        assert [c for c, _ in tool.ran] == ["fetch", "build", "build"]                 # the source is fetched once
        assert tool.ran[2][1]["SOMA_APPENDAGES"] == "none"
        assert len(b.cached()) == 2
    asyncio.run(go())


def test_a_failed_build_says_so_and_stages_nothing(tmp_path, repo):
    b = _builder(tmp_path, repo, FakeToolchain(code=2))

    async def go():
        await b.start("fw-v1.0.0", ["fan"])
        await _wait(b)
        view = b.job.view()
        assert view["state"] == "failed" and "exit 2" in view["error"]
        assert view["progress"] == 75 and "fan.cpp:12: error: something" in view["log"]
        assert fw.staged(tmp_path / "state") == [] and b.cached() == []
        assert (tmp_path / "state" / "builds" / "logs" / f"{b.job.hash}.log").is_file()
    asyncio.run(go())


def test_one_build_at_a_time(tmp_path, repo):
    gate = asyncio.Event

    class Slow(FakeToolchain):
        async def __call__(self, cmd, cwd, env, on_line):
            if cmd[0] == "build":
                await self.release.wait()
            return await super().__call__(cmd, cwd, env, on_line)

    async def go():
        tool = Slow()
        tool.release = gate()
        b = _builder(tmp_path, repo, tool)
        await b.start("fw-v1.0.0", ["fan"])
        with pytest.raises(builds.BuildError, match="one at a time"):
            await b.start("fw-v1.0.0", ["pixel"])
        tool.release.set()
        await _wait(b)
        assert b.job.state == "done"
    asyncio.run(go())


def test_a_box_that_cant_build_says_why(tmp_path):
    b = builds.Builder(tmp_path, builds.BuildConfig())
    assert "build.source" in b.why_not()
    b = builds.Builder(tmp_path, builds.BuildConfig(source=str(tmp_path)))
    assert "isn't a git checkout" in b.why_not()


def test_docker_builds_run_as_this_user_at_the_lowest_share(tmp_path, repo):
    b = builds.Builder(tmp_path, builds.BuildConfig(source=str(repo), toolchain="docker"))
    job = builds.Job(hash="abcd1234", version="1.0.0+abcd1234", recipe={"kinds": {"fan": "1.0.0"}})
    cmd = b._build_cmd(Path("/s"), Path("/w"), job)
    assert cmd[:5] == ["docker", "run", "--rm", "--cpu-shares", "2"]
    assert "SOMA_APPENDAGES=fan" in cmd and "SOMA_FW_VERSION=1.0.0+abcd1234" in cmd
    assert cmd[-6:] == ["idf.py", "-B", "/build", "-D", "SDKCONFIG=/build/sdkconfig", "build"]
    assert "espressif/idf:v6.1" in cmd
