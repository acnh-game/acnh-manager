#!/usr/bin/env python3
"""Verify that every Manager-owned download channel serves the current release."""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import urllib.error
import urllib.request

from release_paths import agent_base_url, MANIFEST_URL, nro_url, store_nro_url
from served_manifest import strip_legacy_agent_compat


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
STATIC_ROOT = "https://api.lextuo.com/acnh/releases/"
UPSTREAM_REPO = "https://switch.cdn.fortheusers.org/repo.json"
GITHUB_RELEASES = "https://api.github.com/repos/acnh-game/acnh-manager/releases"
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
                        expected_sha256: str) -> None:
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
    report.check(sha256_of(static_nro) == expected_sha256,
                 "static Manager NRO matches the signed release record")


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
    parser.add_argument("--nro", type=pathlib.Path, default=None,
                        help="optional final local NRO to compare with all published copies")
    args = parser.parse_args(argv)
    report = Report()
    version = app_version()
    print(f"distribution check: ACNH-Manager {version}")

    local_manifest = json.loads(
        (REPO_ROOT / "packaging" / "static" / "agent-manifest.json").read_text())
    manager = local_manifest.get("manager")
    if not report.check(isinstance(manager, dict),
                        "local signed manifest carries a manager object"):
        return 1
    expected_hash = str(manager.get("sha256", "")).lower()
    expected_size = manager.get("size")
    if not report.check(len(expected_hash) == 64 and
                        all(char in "0123456789abcdef" for char in expected_hash),
                        "local signed manifest records a SHA-256 digest"):
        return 1
    if not report.check(isinstance(expected_size, int) and expected_size > 0,
                        "local signed manifest records a positive size"):
        return 1
    if args.nro is not None:
        print("\n[local]")
        report.check(args.nro.is_file(), f"final NRO exists: {args.nro}")
        if args.nro.is_file():
            report.check(sha256_of(args.nro.read_bytes()) == expected_hash,
                         "final NRO matches the signed release record")
            report.check(args.nro.stat().st_size == expected_size,
                         "final NRO size matches the signed release record")
    lock = json.loads((REPO_ROOT / "packaging" / "agent-lock.json").read_text())
    release_url = nro_url(version)

    print("\n[api.lextuo.com]")
    try:
        release = fetch(release_url, MAX_NRO)
        report.check(sha256_of(release) == expected_hash,
                     "API versioned NRO matches the signed release record")
        report.check(len(release) == expected_size,
                     "API versioned NRO size matches the signed release record")
        check_static_mirror(report, version, expected_hash)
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

    print("\n[github release]")
    try:
        latest = fetch_json(GITHUB_RELEASES + "/latest")
        report.check(latest.get("tag_name") == f"v{version}",
                     "GitHub latest stable Release is this Manager version",
                     f"latest={latest.get('tag_name')} expected=v{version}")
        github_release = fetch_json(GITHUB_RELEASES + f"/tags/v{version}")
        report.check(github_release.get("draft") is False,
                     "GitHub Release is published, not a draft")
        report.check(github_release.get("prerelease") is False,
                     "GitHub Release is stable, not a prerelease")
        assets = github_release.get("assets")
        report.check(isinstance(assets, list) and len(assets) == 1,
                     "GitHub Release contains exactly one asset")
        if isinstance(assets, list) and len(assets) == 1:
            asset = assets[0]
            report.check(asset.get("name") == f"acnh-manager-{version}.nro",
                         "GitHub Release asset has the versioned Manager filename")
            report.check(asset.get("size") == expected_size,
                         "GitHub Release metadata size matches the signed record")
            report.check(asset.get("digest") == f"sha256:{expected_hash}",
                         "GitHub Release metadata digest matches the signed record")
            report.check(asset.get("browser_download_url") ==
                         store_nro_url(version),
                         "GitHub Release asset URL matches the store update URL")
        github_nro = fetch(store_nro_url(version), MAX_NRO)
        report.check(sha256_of(github_nro) == expected_hash,
                     "GitHub Release asset matches the signed release record")
        report.check(len(github_nro) == expected_size,
                     "GitHub Release asset size matches the signed release record")
    except (OSError, ValueError, urllib.error.URLError) as error:
        report.check(False, "GitHub Release asset is readable", str(error))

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
