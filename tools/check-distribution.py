#!/usr/bin/env python3
"""Verify that every Manager-owned download channel serves the current release."""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import urllib.error
import urllib.request

from release_paths import RAW_ROOT, nro_url
from served_manifest import strip_legacy_agent_compat


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
GUIDE_ROOT = "https://lextuo.com/acnh-chat-code/guide/"
UPSTREAM_REPO = "https://switch.cdn.fortheusers.org/repo.json"
MAX_JSON = 2 * 1024 * 1024
MAX_NRO = 32 * 1024 * 1024


def sha256_of(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def fetch(url: str, limit: int) -> bytes:
    request = urllib.request.Request(
        url, headers={"User-Agent": "ACNH-Manager-distribution-check/1"})
    with urllib.request.urlopen(request, timeout=20) as response:
        data = response.read(limit + 1)
    if len(data) > limit:
        raise ValueError(f"{url} exceeds {limit} bytes")
    return data


def fetch_json(url: str) -> dict:
    value = json.loads(fetch(url, MAX_JSON))
    if not isinstance(value, dict):
        raise ValueError(f"{url} is not a JSON object")
    return value


def app_version() -> str:
    for line in (REPO_ROOT / "Makefile").read_text().splitlines():
        if line.startswith("APP_VERSION") and ":=" in line:
            return line.split(":=", 1)[1].strip()
    raise ValueError("APP_VERSION not found in Makefile")


def object_field(value: dict, name: str) -> dict:
    field = value.get(name)
    return field if isinstance(field, dict) else {}


def list_field(value: dict, name: str) -> list:
    field = value.get(name)
    return field if isinstance(field, list) else []


def check_remote_agent_channel(report: "Report", manifest: dict, lock: dict) -> None:
    remote_agent = object_field(manifest, "agent")
    version = remote_agent.get("version")
    commit = remote_agent.get("commit")
    embedded = (
        version == lock.get("agentVersion") and
        commit == lock.get("commit")
    )
    if embedded:
        report.check(True, "manifest Agent matches the embedded release lock")
        return

    record_path = REPO_ROOT / "packaging" / "agent" / str(version) / "manifest.json"
    record = None
    if record_path.is_file():
        try:
            record = json.loads(record_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            record = None
    if not report.check(isinstance(record, dict),
                        f"remote Agent {version} has a published release record"):
        return
    served = dict(manifest)
    served.pop("manager", None)
    served_agent, overlay, overlay_ok = strip_legacy_agent_compat(
        served.get("agent"), record.get("agent"))
    report.check(overlay_ok,
                 "remote Agent uses only the approved legacy compatibility fields")
    served["agent"] = served_agent
    report.check(served == record,
                 "remote Agent manifest matches its immutable release record")

    base_url = manifest.get("baseUrl")
    expected_base = (
        f"{RAW_ROOT}packaging/agent/{version}/"
    )
    if not report.check(base_url == expected_base,
                        "remote Agent baseUrl is the versioned Gitee raw path"):
        return
    entries = {}
    for game in list_field(manifest, "games"):
        if not isinstance(game, dict):
            continue
        for entry in list_field(game, "files"):
            if isinstance(entry, dict) and isinstance(entry.get("name"), str):
                entries[entry["name"]] = entry
    for name in ("subsdk9", "main.npdm", "acnh-agent.version"):
        entry = entries.get(name)
        if not report.check(isinstance(entry, dict),
                            f"remote Agent manifest records {name}"):
            continue
        source = entry.get("source")
        if not report.check(isinstance(source, str) and source,
                            f"remote Agent {name} has a source path"):
            continue
        payload = fetch(base_url + source, MAX_NRO)
        report.check(len(payload) == entry.get("size"),
                     f"remote Agent {name} size matches")
        report.check(sha256_of(payload) == str(entry.get("sha256", "")).lower(),
                     f"remote Agent {name} hash matches")


class Report:
    def __init__(self) -> None:
        self.failures: list[str] = []

    def check(self, ok: bool, label: str, detail: str = "") -> bool:
        print(f"  {'ok  ' if ok else 'FAIL'} {label}"
              + (f" — {detail}" if not ok and detail else ""))
        if not ok:
            self.failures.append(label)
        return ok


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--require-store", action="store_true",
                        help="fail when the official store is not current")
    args = parser.parse_args(argv)
    report = Report()
    version = app_version()
    local_nro = REPO_ROOT / "packaging" / "nro" / f"acnh-manager-{version}.nro"
    print(f"distribution check: ACNH-Manager {version}")

    print("\n[local]")
    report.check(local_nro.is_file(), f"versioned NRO exists: {local_nro.name}")
    if not local_nro.is_file():
        return 1
    expected_hash = sha256_of(local_nro.read_bytes())
    expected_size = local_nro.stat().st_size
    lock = json.loads((REPO_ROOT / "packaging" / "agent-lock.json").read_text())
    release_url = nro_url(version)

    print("\n[gitee]")
    try:
        release = fetch(release_url, MAX_NRO)
        report.check(sha256_of(release) == expected_hash,
                     "versioned NRO matches the local release")
        manifest = fetch_json(RAW_ROOT + "agent-manifest.json")
        check_remote_agent_channel(report, manifest, lock)
        manager = manifest.get("manager")
        report.check(isinstance(manager, dict), "manifest carries a manager object")
        if isinstance(manager, dict):
            report.check(manager.get("version") == version,
                         "manifest manager version matches APP_VERSION",
                         f"remote={manager.get('version')} local={version}")
            report.check(manager.get("url") == release_url,
                         "manifest uses this release's versioned NRO URL")
            report.check(manager.get("size") == expected_size,
                         "manifest manager size matches")
            report.check(str(manager.get("sha256", "")).lower() == expected_hash,
                         "manifest manager hash matches")
    except (OSError, ValueError, urllib.error.URLError) as error:
        report.check(False, "Gitee release endpoints are readable", str(error))

    print("\n[sh1 guide]")
    try:
        files = fetch_json(GUIDE_ROOT + "agent-files.json")
        guide_agent = object_field(files, "agent")
        report.check(guide_agent.get("version") == lock.get("agentVersion"),
                     "SH1 Agent version matches the release lock",
                     f"remote={guide_agent.get('version')} "
                     f"lock={lock.get('agentVersion')}")
        report.check(guide_agent.get("commit") == lock.get("commit"),
                     "SH1 Agent commit matches the release lock")
        guide_app = object_field(files, "app")
        report.check(guide_app.get("version") == version,
                     "agent-files.json app version matches",
                     f"remote={guide_app.get('version')} local={version}")
        entry = next((item for item in list_field(files, "files")
                      if isinstance(item, dict)
                      and item.get("name") == "acnh-manager.nro"), None)
        report.check(isinstance(entry, dict),
                     "agent-files.json lists acnh-manager.nro")
        if isinstance(entry, dict):
            report.check(entry.get("size") == expected_size,
                         "SH1 NRO size matches")
            report.check(str(entry.get("sha256", "")).lower() == expected_hash,
                         "SH1 NRO hash matches")
        guide_nro = fetch(GUIDE_ROOT + "switch/ACNH-Manager/acnh-manager.nro",
                          MAX_NRO)
        report.check(sha256_of(guide_nro) == expected_hash,
                     "downloaded SH1 NRO matches")
    except (OSError, ValueError, urllib.error.URLError) as error:
        report.check(False, "SH1 guide endpoints are readable", str(error))

    print("\n[official store]")
    store_ok = False
    try:
        repository = fetch_json(UPSTREAM_REPO)
        package = next((item for item in list_field(repository, "packages")
                        if isinstance(item, dict)
                        and item.get("name") == "acnh-manager"), None)
        store_ok = isinstance(package, dict) and package.get("version") == version
        state = "current" if store_ok else (
            f"PENDING at {package.get('version')}"
            if isinstance(package, dict) else "PENDING (package absent)")
        print(f"  info {state}")
    except (OSError, ValueError, urllib.error.URLError) as error:
        print(f"  info unavailable: {error}")
    if args.require_store:
        report.check(store_ok, "official store is current")

    if report.failures:
        print(f"\n{len(report.failures)} distribution checks failed")
        return 1
    print("\nManager-owned distribution channels are current")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
