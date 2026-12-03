"""Firmware built here, with the appendage kinds a body is chosen to carry (2 Dec 2026).

Chad's drawing (docs/ui/appendage-build.txt): the main firmware plus the checked appendage list makes
the image, "recompiled ... on the fly". Each kind is a component of the firmware tree with its own
version (firmware/appendages/appendage_<kind>/idf_component.yml), and the build carries only the kinds
in SOMA_APPENDAGES.

A recipe is (the base: a commit of the SerenSoma repo, the kinds and their versions, the toolchain).
Its hash names everything: the image is staged as ``<base>+<hash>`` (that is also the version the
robot reports, so a body's Status line can be read back to its recipe), and the built image is kept
in <state>/builds/cache/<hash>.bin, so asking again for the same recipe stages it without building.

Where the source comes from: ``build.source`` in seren-soma.yaml, a git checkout of SerenSoma on this
box. A base is a ref in it (a fw-v* tag, or HEAD). Only committed source is built: a ref is exported
with ``git archive``, so a builder's own sdkconfig.defaults.local (their token, their tailnet key) can
never end up in an image this box hands to robots. Its fetched dependencies (fetch_repos.py) are got
once per base.

How it is built: ``build.toolchain``
  docker   the espressif/idf image (``build.image``), as this box's own user, with the lowest CPU
           share, so the voice never waits on a compile. The NUC's way: no ESP-IDF to install.
  local    an ESP-IDF on this box (``build.idf_path``, its export.sh), under nice 19.
One build at a time; it runs in the background, and its progress and log are read from GET
/firmware/builds/job.

Kept: <state>/builds/{src/<commit>/, work/<hash>/, cache/<hash>.bin|json, logs/<hash>.log}.
"""
from __future__ import annotations

import asyncio
import hashlib
import io
import json
import os
import re
import shutil
import sys
import tarfile
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Awaitable, Callable, Optional

from aiohttp import web

from . import firmware as fw

# A git ref we pass to git: a tag, a branch, HEAD. Never anything git could read as an option.
REF_RE = re.compile(r"^(?!-)[A-Za-z0-9._/+-]{1,80}$")
KIND_RE = re.compile(r"^[a-z][a-z0-9_]{0,23}$")
PROGRESS_RE = re.compile(r"^\[(\d+)/(\d+)\]")
LOG_KEEP = 400            # lines of the running build's log kept in memory for the page
DEFAULT_IMAGE = "espressif/idf:v6.1"
FIRMWARE_DIR = "firmware"
APPENDAGES_DIR = "firmware/appendages"
APP_BIN = "stack-chan.bin"

# A step's command and where it runs; it hands back (exit code). Lines of output go to on_line.
Runner = Callable[[list, Path, dict, Callable[[str], None]], Awaitable[int]]


class BuildError(ValueError):
    """Something about a build someone can fix, said so they can."""


@dataclass
class BuildConfig:
    source: str = ""                 # a git checkout of SerenSoma on this box; blank: no building here
    toolchain: str = "docker"        # "docker" or "local"
    image: str = DEFAULT_IMAGE       # for docker
    idf_path: str = ""               # for local: an ESP-IDF 6.1 (its export.sh)

    @classmethod
    def from_dict(cls, d) -> "BuildConfig":
        d = d if isinstance(d, dict) else {}
        tc = str(d.get("toolchain") or "docker").strip().lower()
        return cls(source=os.path.expanduser(str(d.get("source") or "")),
                   toolchain=tc if tc in ("docker", "local") else "docker",
                   image=str(d.get("image") or DEFAULT_IMAGE), idf_path=os.path.expanduser(str(d.get("idf_path") or "")))

    def toolchain_id(self) -> str:
        """What the recipe hash knows about the compiler: the image, or the IDF folder."""
        return f"docker:{self.image}" if self.toolchain == "docker" else f"local:{self.idf_path}"


async def run_process(cmd: list, cwd: Path, env: dict, on_line: Callable[[str], None]) -> int:
    """The real runner: the command's stdout and stderr, line by line, as it goes."""
    proc = await asyncio.create_subprocess_exec(*cmd, cwd=str(cwd), env={**os.environ, **env},
                                                stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.STDOUT)
    assert proc.stdout is not None
    async for raw in proc.stdout:
        on_line(raw.decode("utf-8", "replace").rstrip("\r\n"))
    return await proc.wait()


async def _git(source: str, *args: str) -> bytes:
    proc = await asyncio.create_subprocess_exec("git", "-C", source, *args, stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.PIPE)
    out, err = await proc.communicate()
    if proc.returncode != 0:
        raise BuildError(f"git {args[0]}: {err.decode('utf-8', 'replace').strip() or 'failed'}")
    return out


def check_ref(ref: str) -> str:
    ref = (ref or "").strip()
    if not REF_RE.match(ref) or ".." in ref:
        raise BuildError(f"{ref!r} isn't a ref like fw-v1.0.0 or HEAD")
    return ref


def recipe_hash(recipe: dict) -> str:
    """Eight hex characters naming a recipe: the same base, kinds, versions and toolchain, the same hash."""
    blob = json.dumps({"commit": recipe["commit"], "kinds": recipe["kinds"], "toolchain": recipe["toolchain"]},
                      sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(blob.encode()).hexdigest()[:8]


def version_for(base_version: str, h: str) -> str:
    """``<base>+<hash>``, as the robot reports it and the Firmware tab lists it (at most 32 characters,
    the firmware's own limit). A long base is cut, never the hash."""
    room = 32 - len(h) - 1
    return fw.check_version(f"{base_version[:room]}+{h}")


def parse_manifest(text: str) -> dict:
    """The version and description from a kind's idf_component.yml."""
    import yaml
    try:
        d = yaml.safe_load(text) or {}
    except yaml.YAMLError:
        return {}
    return {"version": str(d.get("version", "")), "description": str(d.get("description", ""))}


@dataclass
class Job:
    hash: str
    version: str
    recipe: dict
    state: str = "queued"           # queued, preparing, building, staging, done, failed
    progress: int = 0               # 0 to 100, from ninja's [n/total]
    step: str = ""
    error: str = ""
    started: float = field(default_factory=time.time)
    finished: Optional[float] = None
    lines: list = field(default_factory=list)

    def say(self, line: str) -> None:
        self.lines.append(line)
        if len(self.lines) > LOG_KEEP:
            del self.lines[: len(self.lines) - LOG_KEEP]
        m = PROGRESS_RE.match(line)
        if m and self.state == "building":
            done, total = int(m.group(1)), int(m.group(2))
            if total:
                self.progress = max(self.progress, min(99, done * 100 // total))

    def view(self, tail: int = 80) -> dict:
        return {"hash": self.hash, "version": self.version, "recipe": self.recipe, "state": self.state,
                "progress": self.progress, "step": self.step, "error": self.error, "started": self.started,
                "finished": self.finished, "log": self.lines[-tail:] if tail else []}


class Builder:
    """The builds for one Soma: what a base can carry, a build at a time, and the cache."""

    def __init__(self, state: Path, config: BuildConfig, *, runner: Runner = run_process, git=_git):
        self.state = Path(state)
        self.config = config
        self.runner = runner
        self.git = git
        self.root = self.state / "builds"
        self.job: Optional[Job] = None
        self._task: Optional[asyncio.Task] = None

    # ── what there is ──

    def why_not(self) -> Optional[str]:
        """Why this box can't build, or None when it can."""
        if not self.config.source:
            return "no build.source in seren-soma.yaml: a git checkout of SerenSoma on this box"
        if not (Path(self.config.source) / ".git").exists():
            return f"build.source ({self.config.source}) isn't a git checkout"
        if self.config.toolchain == "docker" and shutil.which("docker") is None:
            return "build.toolchain is docker, and docker isn't on this box's PATH"
        if self.config.toolchain == "local" and not (Path(self.config.idf_path) / "export.sh").is_file():
            return f"build.toolchain is local, and build.idf_path ({self.config.idf_path or 'blank'}) has no export.sh"
        return None

    async def bases(self) -> list[dict]:
        """The refs that can be built: fw-v* tags whose tree has appendage kinds, newest first, then HEAD."""
        out = []
        tags = (await self.git(self.config.source, "tag", "--list", "fw-v*", "--sort=-v:refname")).decode().split()
        for tag in tags[:20]:
            if await self._has_kinds(tag):
                out.append({"ref": tag, "version": tag[4:]})
        if await self._has_kinds("HEAD"):
            commit = (await self.git(self.config.source, "rev-parse", "--short=7", "HEAD")).decode().strip()
            out.append({"ref": "HEAD", "version": f"dev.{commit}"})
        return out

    async def _has_kinds(self, ref: str) -> bool:
        try:
            await self.git(self.config.source, "rev-parse", "--verify", "--quiet", f"{ref}:{APPENDAGES_DIR}")
            return True
        except BuildError:
            return False

    async def base_version(self, ref: str) -> str:
        if ref.startswith("fw-v"):
            return fw.check_version(ref)
        commit = (await self.git(self.config.source, "rev-parse", "--short=7", f"{ref}^{{commit}}")).decode().strip()
        return f"dev.{commit}"

    async def kinds_at(self, ref: str) -> dict[str, dict]:
        """Every kind that base can carry, with its component's version: {"fan": {"version", "description"}}."""
        ref = check_ref(ref)
        try:
            listing = (await self.git(self.config.source, "ls-tree", "--name-only", f"{ref}:{APPENDAGES_DIR}")).decode()
        except BuildError:
            raise BuildError(f"{ref} has no {APPENDAGES_DIR}: it's from before appendage builds")
        out = {}
        for d in sorted(listing.split()):
            if not d.startswith("appendage_") or d == "appendage_core":
                continue
            try:
                text = (await self.git(self.config.source, "show", f"{ref}:{APPENDAGES_DIR}/{d}/idf_component.yml")).decode()
            except BuildError:
                continue
            m = parse_manifest(text)
            if m.get("version"):
                out[d.removeprefix("appendage_")] = m
        return out

    def cached(self) -> list[dict]:
        out = []
        for f in sorted((self.root / "cache").glob("*.json")):
            try:
                out.append(json.loads(f.read_text(encoding="utf-8")))
            except (OSError, ValueError):
                continue
        return sorted(out, key=lambda r: r.get("built_at", 0), reverse=True)

    # ── a build ──

    async def plan(self, ref: str, kinds: list) -> dict:
        """The recipe for a base and a list of kinds: refused, by name, for a kind the base doesn't have."""
        ref = check_ref(ref)
        if not isinstance(kinds, list) or not all(isinstance(k, str) and KIND_RE.match(k) for k in kinds):
            raise BuildError("kinds is a list of kind names, like [\"flashlight\", \"fan\"]")
        have = await self.kinds_at(ref)
        unknown = sorted(set(kinds) - set(have))
        if unknown:
            raise BuildError(f"{ref} has no {', '.join(unknown)}; it has: {', '.join(have) or 'none'}")
        commit = (await self.git(self.config.source, "rev-parse", f"{ref}^{{commit}}")).decode().strip()
        recipe = {"base": ref, "base_version": await self.base_version(ref), "commit": commit,
                  "kinds": {k: have[k]["version"] for k in sorted(set(kinds))},
                  "toolchain": self.config.toolchain_id()}
        recipe["hash"] = recipe_hash(recipe)
        recipe["version"] = version_for(recipe["base_version"], recipe["hash"])
        return recipe

    async def start(self, ref: str, kinds: list) -> dict:
        """Stage the recipe's image: from the cache straight away, or by building it in the background."""
        why = self.why_not()
        if why:
            raise BuildError(why)
        if self.job is not None and self.job.state not in ("done", "failed"):
            raise BuildError(f"a build is running ({self.job.version}); one at a time")
        recipe = await self.plan(ref, kinds)
        hit = self.root / "cache" / f"{recipe['hash']}.bin"
        if hit.is_file():
            entry = self._stage(recipe, hit.read_bytes())
            return {"cached": True, "staged": entry, "recipe": recipe}
        self.job = Job(hash=recipe["hash"], version=recipe["version"], recipe=recipe)
        self._task = asyncio.ensure_future(self._run(self.job))
        return {"cached": False, "job": self.job.view(0)}

    async def _run(self, job: Job) -> None:
        log_dir = self.root / "logs"
        log_dir.mkdir(parents=True, exist_ok=True)
        try:
            job.state, job.step = "preparing", "getting the source"
            src = await self._source(job)
            job.state, job.step = "building", "compiling"
            work = self.root / "work" / job.hash
            if work.exists():
                shutil.rmtree(work, ignore_errors=True)
            work.mkdir(parents=True)
            code = await self.runner(self._build_cmd(src, work, job), src / FIRMWARE_DIR, self._build_env(job), job.say)
            if code != 0:
                raise BuildError(f"the build failed (exit {code}); the log says where")
            image = work / APP_BIN
            if not image.is_file():
                raise BuildError(f"the build finished without {APP_BIN}")
            data = image.read_bytes()
            fw.check_image(data)
            job.state, job.step = "staging", "keeping the image"
            cache = self.root / "cache"
            cache.mkdir(parents=True, exist_ok=True)
            (cache / f"{job.hash}.bin").write_bytes(data)
            (cache / f"{job.hash}.json").write_text(json.dumps(
                {**job.recipe, "size": len(data), "built_at": time.time()}, indent=1), encoding="utf-8")
            self._stage(job.recipe, data)
            shutil.rmtree(work, ignore_errors=True)
            job.state, job.progress, job.step = "done", 100, "staged"
        except BuildError as e:
            job.state, job.error = "failed", str(e)
        except Exception as e:  # noqa: BLE001 - a build never takes the server down; it says what happened
            job.state, job.error = "failed", f"{type(e).__name__}: {e}"
        finally:
            job.finished = time.time()
            try:
                (log_dir / f"{job.hash}.log").write_text("\n".join(job.lines) + "\n", encoding="utf-8")
            except OSError:
                pass

    def _stage(self, recipe: dict, data: bytes) -> dict:
        kinds = ", ".join(f"{k} {v}" for k, v in recipe["kinds"].items()) or "no appendages"
        entry = fw.stage_bytes(self.state, recipe["version"], data, f"built: {recipe['base']} + {kinds}",
                               recipe=recipe)
        return {"version": entry.version, "size": entry.size, "source": entry.source}

    async def _source(self, job: Job) -> Path:
        """The base's committed tree, exported once per commit, with its dependencies fetched once."""
        commit = job.recipe["commit"]
        src = self.root / "src" / commit[:12]
        if (src / ".ready").is_file():
            job.say(f"source {commit[:12]}: already here")
            return src
        if src.exists():
            shutil.rmtree(src, ignore_errors=True)
        src.mkdir(parents=True)
        job.say(f"source {commit[:12]}: exporting {FIRMWARE_DIR}/ from {job.recipe['base']}")
        tar = await self.git(self.config.source, "archive", "--format=tar", commit, FIRMWARE_DIR)
        with tarfile.open(fileobj=io.BytesIO(tar)) as t:
            if hasattr(tarfile, "data_filter"):    # 3.12, and 3.10.12+ / 3.11.4+ by backport
                t.extractall(src, filter="data")
            else:
                t.extractall(src)  # noqa: S202 - our own git archive of our own commit
        job.step = "fetching the firmware's dependencies (once per base)"
        code = await self.runner(self._fetch_cmd(src), src / FIRMWARE_DIR, {}, job.say)
        if code != 0:
            raise BuildError(f"fetching the firmware's dependencies failed (exit {code})")
        (src / ".ready").write_text(commit, encoding="utf-8")
        return src

    def _docker(self, src: Path, work: Optional[Path], env: dict, cmd: list) -> list:
        user = [] if os.name == "nt" else ["--user", f"{os.getuid()}:{os.getgid()}"]
        mounts = ["-v", f"{src}:/project"] + (["-v", f"{work}:/build"] if work else [])
        envs = []
        for k, v in {"HOME": "/tmp", "IDF_GIT_SAFE_DIR": "*", **env}.items():
            envs += ["-e", f"{k}={v}"]
        # --cpu-shares 2: the lowest weight there is, so the voice and the rest of the box come first.
        return ["docker", "run", "--rm", "--cpu-shares", "2", *user, *mounts, *envs,
                "-w", f"/project/{FIRMWARE_DIR}", self.config.image, *cmd]

    def _local(self, script: str) -> list:
        export = Path(self.config.idf_path) / "export.sh"
        return ["nice", "-n", "19", "bash", "-c", f'. "{export}" >/dev/null && {script}']

    def _fetch_cmd(self, src: Path) -> list:
        if self.config.toolchain == "docker":
            return self._docker(src, None, {}, ["python3", "fetch_repos.py"])
        return ["nice", "-n", "19", sys.executable, "fetch_repos.py"]

    def _build_env(self, job: Job) -> dict:
        return {"SOMA_APPENDAGES": ",".join(job.recipe["kinds"]) or "none", "SOMA_FW_VERSION": job.version}

    def _build_cmd(self, src: Path, work: Path, job: Job) -> list:
        if self.config.toolchain == "docker":
            return self._docker(src, work, self._build_env(job),
                                ["idf.py", "-B", "/build", "-D", "SDKCONFIG=/build/sdkconfig", "build"])
        return self._local(f'idf.py -B "{work}" -D "SDKCONFIG={work}/sdkconfig" build')


class Builds:
    """The routes.

    GET  /firmware/builds              can this box build, the bases, the running build, what's cached
    GET  /firmware/builds/kinds?base=  the kinds a base can carry, with their versions
    POST /firmware/builds              {"base", "kinds": [...]}: stage that recipe's image; 200 from the
                                       cache, 202 and a build to watch otherwise
    GET  /firmware/builds/job          the running (or last) build: state, progress, the log's tail
    """

    def __init__(self, link, builder: Builder):
        self.link, self.builder = link, builder

    async def get(self, request):
        self.link.authorized(request)
        why = self.builder.why_not()
        bases = []
        if why is None:
            try:
                bases = await self.builder.bases()
            except BuildError as e:
                why = str(e)
        job = self.builder.job
        return web.json_response({"can": why is None, "why": why, "toolchain": self.builder.config.toolchain,
                                  "bases": bases, "job": job.view(0) if job else None,
                                  "cached": self.builder.cached()})

    async def kinds(self, request):
        self.link.authorized(request)
        why = self.builder.why_not()
        if why:
            raise web.HTTPConflict(text=why)
        ref = request.query.get("base", "")
        try:
            return web.json_response({"base": ref, "version": await self.builder.base_version(check_ref(ref)),
                                      "kinds": await self.builder.kinds_at(ref)})
        except BuildError as e:
            raise web.HTTPBadRequest(text=str(e))

    async def post(self, request):
        self.link.authorized(request)
        try:
            body = await request.json()
        except ValueError:
            raise web.HTTPBadRequest(text="expected JSON")
        if not isinstance(body, dict):
            raise web.HTTPBadRequest(text='expected {"base", "kinds"}')
        try:
            out = await self.builder.start(str(body.get("base", "")), body.get("kinds", []))
        except BuildError as e:
            raise web.HTTPConflict(text=str(e)) if "running" in str(e) or "build.source" in str(e) \
                or "toolchain" in str(e) else web.HTTPBadRequest(text=str(e))
        return web.json_response(out, status=200 if out["cached"] else 202)

    async def job(self, request):
        self.link.authorized(request)
        job = self.builder.job
        if job is None:
            return web.json_response({"job": None})
        try:
            tail = max(0, min(LOG_KEEP, int(request.query.get("tail", "80"))))
        except ValueError:
            tail = 80
        return web.json_response({"job": job.view(tail)})

    def add_routes(self, app: web.Application) -> None:
        app.router.add_get("/firmware/builds", self.get)
        app.router.add_get("/firmware/builds/kinds", self.kinds)
        app.router.add_post("/firmware/builds", self.post)
        app.router.add_get("/firmware/builds/job", self.job)
