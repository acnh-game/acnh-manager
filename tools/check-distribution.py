#!/usr/bin/env python3
"""Verify that every Manager-owned download channel serves the current release."""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import urllib.error
import urllib.request

from release_paths import agent_base_url, MANIFEST_URL, nro_url
from served_manifest import strip_legacy_agent_compat


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
GUIDE_ROOT = "https://lextuo.com/acnh-chat-code/guide/"
STATIC_ROOT = "https://api.lextuo.com/acnh/releases/"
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


def http_status(url: str) -> int:
    request = urllib.request.Request(
        url, headers={"User-Agent": "ACNH-Manager-distribution-check/1"})
    try:
        with urllib.request.urlopen(request, timeout=20) as response:
            return response.status
    except urllib.error.HTTPError as error:
        return error.code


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
    expected_base = agent_base_url(str(version))
    expected = dict(record)
    expected["baseUrl"] = expected_base
    report.check(served == expected,
                 "remote Agent manifest matches its immutable release record")

    base_url = manifest.get("baseUrl")
    if not report.check(base_url == expected_base,
                        "remote Agent baseUrl is the API versioned path"):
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


def check_static_mirror(report: "Report", version: str,
                        local_nro: pathlib.Path) -> None:
    local_manifest = REPO_ROOT / "packaging" / "static" / "agent-manifest.json"
    manifest_bytes = local_manifest.read_bytes()
    remote_manifest = fetch(STATIC_ROOT + "agent-manifest.json", MAX_JSON)
    report.check(remote_manifest == manifest_bytes,
                 "static Manifest matches the local signed bytes")

    for name in ("agent-manifest.json.sig", "agent-manifest.json.ed25519.sig"):
        report.check(
            fetch(STATIC_ROOT + name, MAX_JSON) ==
            (local_manifest.parent / name).read_bytes(),
            f"static {name} matches the local bytes",
        )

    manifest = json.loads(remote_manifest)
    agent = object_field(manifest, "agent")
    agent_version = str(agent.get("version", ""))
    agent_base = f"{STATIC_ROOT}agent/{agent_version}/"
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
                            f"static manifest records Agent {name}"):
            continue
        source = entry.get("source")
        if not report.check(isinstance(source, str) and source,
                            f"static Agent {name} has a source path"):
            continue
        payload = fetch(agent_base + source, MAX_NRO)
        report.check(len(payload) == entry.get("size"),
                     f"static Agent {name} size matches")
        report.check(sha256_of(payload) == str(entry.get("sha256", "")).lower(),
                     f"static Agent {name} hash matches")

    static_nro = fetch(
        STATIC_ROOT + f"manager/acnh-manager-{version}.nro", MAX_NRO)
    report.check(sha256_of(static_nro) == sha256_of(local_nro.read_bytes()),
                 "static Manager NRO matches the local release")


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

    print("\n[api.lextuo.com]")
    try:
        release = fetch(release_url, MAX_NRO)
        report.check(sha256_of(release) == expected_hash,
                     "API versioned NRO matches the local release")
        check_static_mirror(report, version, local_nro)
        manifest = fetch_json(MANIFEST_URL)
        check_remote_agent_channel(report, manifest, lock)
        manager = manifest.get("manager")
        report.check(isinstance(manager, dict), "API manifest carries a manager object")
        if isinstance(manager, dict):
            report.check(manager.get("version") == version,
                         "API manager version matches APP_VERSION",
                         f"remote={manager.get('version')} local={version}")
            report.check(manager.get("url") == release_url,
                         "API manifest uses this release's versioned NRO URL")
            report.check(manager.get("size") == expected_size,
                         "API manager size matches")
            report.check(str(manager.get("sha256", "")).lower() == expected_hash,
                         "API manager hash matches")
    except (OSError, ValueError, urllib.error.URLError) as error:
        report.check(False, "API release endpoints are readable", str(error))

    print("\n[gitee]")
    try:
        gitee_manifest = fetch(
            "https://gitee.com/acnh-game/acnh-manager/raw/main/"
            "agent-manifest.json", MAX_JSON)
        report.check(
            gitee_manifest == (REPO_ROOT / "agent-manifest.json").read_bytes(),
            "Gitee Manifest matches the local signed bytes")
        manifest = json.loads(gitee_manifest)
        report.check(
            fetch("https://gitee.com/acnh-game/acnh-manager/raw/main/"
                  "agent-manifest.json.sig", MAX_JSON) ==
            (REPO_ROOT / "agent-manifest.json.sig").read_bytes(),
            "Gitee P-256 signature matches the local bytes")
        report.check(
            fetch("https://gitee.com/acnh-game/acnh-manager/raw/main/"
                  "agent-manifest.json.ed25519.sig", MAX_JSON) ==
            (REPO_ROOT / "agent-manifest.json.ed25519.sig").read_bytes(),
            "Gitee Ed25519 signature matches the local bytes")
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
        report.check(False, "Gitee endpoints are readable", str(error))

    print("\n[sh1 guide]")
    try:
        for page in ("index.html", "how-to-install.html"):
            report.check(http_status(GUIDE_ROOT + page) == 200,
                         f"guide page is available: {page}")
        for script in ("main.js", "how-to-install.js"):
            text = fetch(GUIDE_ROOT + script, MAX_JSON).decode("utf-8", "replace")
            report.check(MANIFEST_URL in text,
                         f"{script} reads the API release manifest")
            report.check(
                "https://api.lextuo.com/acnh/releases/" in text and
                "manager/acnh-manager-${" in text,
                f"{script} builds Manager downloads on the API host")
            report.check("gitee.com" not in text,
                         f"{script} does not send guide downloads to Gitee")
            report.check("agent-files.json" not in text,
                         f"{script} no longer reads agent-files.json")
        report.check(
            http_status(GUIDE_ROOT + "agent-files.json") == 404,
            "legacy guide agent-files.json is retired")
        report.check(
            http_status(GUIDE_ROOT + "switch/ACNH-Manager/acnh-manager.nro") == 404,
            "legacy guide NRO copy is retired")
        for name in ("subsdk9", "main.npdm", "acnh-agent.version"):
            report.check(
                http_status(
                    GUIDE_ROOT +
                    "atmosphere/contents/01006F8002326000/exefs/" + name) == 404,
                f"legacy guide exefs copy is retired: {name}")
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
