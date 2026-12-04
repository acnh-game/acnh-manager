#!/usr/bin/env python3
"""Build the same canonical served manifest for the API and Gitee entry points."""

from __future__ import annotations

import argparse
import copy
import hashlib
import json
import pathlib
import tempfile

from release_paths import agent_base_url, nro_url
from served_manifest import with_legacy_agent_compat


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_LOCK = REPO_ROOT / "packaging" / "agent-lock.json"
API_MANIFEST = REPO_ROOT / "packaging" / "static" / "agent-manifest.json"
GITEE_MANIFEST = REPO_ROOT / "agent-manifest.json"
MAX_NRO_BYTES = 32 * 1024 * 1024


def sha256_of(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def app_version() -> str:
    for line in (REPO_ROOT / "Makefile").read_text().splitlines():
        if line.startswith("APP_VERSION") and ":=" in line:
            return line.split(":=", 1)[1].strip()
    raise ValueError("APP_VERSION not found in Makefile")


def load_record(version: str) -> dict:
    path = REPO_ROOT / "packaging" / "agent" / version / "manifest.json"
    if not path.is_file():
        raise ValueError(f"missing Agent release record: {path}")
    value = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(value, dict):
        raise ValueError(f"Agent release record is not an object: {path}")
    agent = value.get("agent")
    if not isinstance(agent, dict) or agent.get("version") != version:
        raise ValueError(f"Agent release record does not describe {version}: {path}")
    return value


def manager_object(nro: pathlib.Path, version: str) -> dict:
    if not nro.is_file():
        raise ValueError(f"missing Manager NRO: {nro}")
    size = nro.stat().st_size
    if size <= 0 or size > MAX_NRO_BYTES:
        raise ValueError(f"Manager NRO size {size} is outside 1..{MAX_NRO_BYTES}")
    return {
        "version": version,
        "url": nro_url(version),
        "size": size,
        "sha256": sha256_of(nro),
        "changelog": "",
    }


def manifest_with_manager(record: dict, manager: dict) -> dict:
    value = copy.deepcopy(record)
    agent = value.get("agent")
    if not isinstance(agent, dict) or not isinstance(agent.get("version"), str):
        raise ValueError("Agent release record is missing agent.version")
    value["baseUrl"] = agent_base_url(agent["version"])
    value["manager"] = copy.deepcopy(manager)
    return value


def write_atomic(path: pathlib.Path, value: dict) -> None:
    data = (json.dumps(value, indent=2) + "\n").encode("utf-8")
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix=path.name + ".", dir=path.parent,
                                     delete=False) as temporary:
        temporary.write(data)
        temporary_path = pathlib.Path(temporary.name)
    temporary_path.chmod(0o644)
    temporary_path.replace(path)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lock", type=pathlib.Path, default=DEFAULT_LOCK)
    parser.add_argument("--manager-version", default=None)
    parser.add_argument("--nro", type=pathlib.Path, default=None)
    args = parser.parse_args(argv)

    try:
        lock = json.loads(args.lock.read_text(encoding="utf-8"))
        current_version = lock["agentVersion"]
        version = args.manager_version or app_version()
        nro = args.nro or (
            REPO_ROOT / "packaging" / "nro" / f"acnh-manager-{version}.nro")

        current_record = load_record(current_version)
        manager = manager_object(nro, version)
        served = with_legacy_agent_compat(
            manifest_with_manager(current_record, manager))
        write_atomic(API_MANIFEST, served)
        write_atomic(GITEE_MANIFEST, served)
    except (OSError, KeyError, TypeError, ValueError) as error:
        print(f"error: {error}")
        return 1

    print(f"API manifest: {API_MANIFEST.relative_to(REPO_ROOT)} "
          f"(Agent {current_version}, Manager {version})")
    print(f"Gitee mirror: {GITEE_MANIFEST.relative_to(REPO_ROOT)} "
          f"(same bytes, Agent {current_version}, Manager {version})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
