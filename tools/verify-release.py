#!/usr/bin/env python3
"""Check that the tracked release records, signatures and supplied NRO agree with each other.

The chain has one link nobody watches: "is the payload inside the NRO in my hand really the
one the lock describes?".  This tool turns that into an exit code, so it can run before a
commit or in CI.

Checks:
  1. the lock is internally consistent; a current lock must also carry valid,
     signed Agent release evidence, while legacy locks remain readable;
  2. packaging/agent/<version>/ matches the lock: subsdk9/main.npdm hashes, the contents of
     acnh-agent.version, and manifest.json against the files sitting next to it;
  3. data/ (the bin2s build input) is byte-identical to the release record;
  4. with --nro: the NRO really contains the embedded manifest and the three payloads, and
     its build stamp matches the *current* source tree -- that last part is what catches
     "source changed but the NRO was not rebuilt", which a payload-only check cannot see.
  5. the generated desktop-forwarder NSP matches its source/hash record and is inside the NRO;
  6. the vendored third-party sources (picohttpparser, qrcodegen) are still the exact upstream
     bytes `source/third_party/README.md` pins -- they run on input from the local network, so
     a quiet local edit is exactly the thing that must not reach a release;
  7. the manifest the update check serves carries both transition signatures: the legacy P-256
     `.sig` for already-shipped Managers and the preferred Ed25519 `.ed25519.sig`.  A manifest
     committed without (re-)signing would be rejected by one or both client generations, which
     is exactly the kind of silent release breakage this tool exists to catch.  A missing
     openssl is a release failure because the signatures cannot be proven.

Manager binaries are release artifacts, not tracked files.  Pass the final artifact with --nro
to bind its bytes and hash to the signed Manager update record.

Usage:
    python3 tools/verify-release.py                          # repo assets only
    python3 tools/verify-release.py --nro acnh-manager.nro   # also check the NRO
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

from agent_release import (
    RELEASE_EVIDENCE_FIELDS,
    ReleaseEvidenceError,
    load_json,
    sha256_of,
    validate_lock_evidence,
    validate_release_evidence,
)
from release_paths import agent_base_url, nro_url
from served_manifest import LEGACY_AGENT_COMPAT, strip_legacy_agent_compat

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_LOCK = REPO_ROOT / "packaging" / "agent-lock.json"
DEFAULT_DATA = REPO_ROOT / "data"

# Release-record file name -> build-input file name (bin2s needs the .bin suffix).
PAYLOAD_MAP = {
    "subsdk9": "subsdk9.bin",
    "main.npdm": "main_npdm.bin",
    "acnh-agent.version": "acnh_agent_version.bin",
}

ED25519_DOMAIN = b"ACNH-MANAGER-MANIFEST-v1\0"
ED25519_SPKI_PREFIX = bytes.fromhex("302a300506032b6570032100")
# The NRO build stamp looks like "2026-09-17T05:17:20Z+68b71a2-dirty+src:445e4876"
# (see tools/build.sh): UTC time + this repo's commit + [-dirty] + 8 hex chars of the
# source/ tree hash.
STAMP_RE = re.compile(
    rb"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z\+[0-9a-f]+"
    rb"(?:-dirty)?\+src:([0-9a-f]{8})(?:\+(?:release|devaids))?")


def show(path: pathlib.Path) -> str:
    """Path for messages: relative to the repository when it is inside it.

    A relative `--data`/`--record` (or one outside the repo) used to blow up in
    `relative_to()` before any check ran -- the tool crashed instead of reporting."""
    resolved = path if path.is_absolute() else (pathlib.Path.cwd() / path)
    try:
        return str(resolved.resolve().relative_to(REPO_ROOT))
    except ValueError:
        return str(resolved)


def source_tree_hash(repo: pathlib.Path) -> str:
    """Reproduce tools/build.sh's src:<8 hex>: it covers source/, data/ and assets/, not just C++
    source, because those are all linked into the NRO."""
    rels = []
    for name in ("source", "data", "assets"):
        root = repo / name
        rels += [p.relative_to(repo).as_posix()
                 for p in root.rglob("*") if p.is_file() and not p.is_symlink()]
    rels.sort()
    lines = "".join(f"{sha256_of(repo / rel)}  {rel}\n" for rel in rels)
    return hashlib.sha256(lines.encode()).hexdigest()[:8]


def app_version() -> str:
    for line in (REPO_ROOT / "Makefile").read_text().splitlines():
        if line.startswith("APP_VERSION") and ":=" in line:
            return line.split(":=", 1)[1].strip()
    return ""


class Report:
    def __init__(self) -> None:
        self.checks = 0
        self.failures: list[str] = []

    def check(self, ok: bool, what: str, detail: str = "") -> bool:
        self.checks += 1
        if ok:
            print(f"  ok   {what}")
        else:
            print(f"  FAIL {what}" + (f" — {detail}" if detail else ""))
            self.failures.append(what)
        return ok


def check_manifest_signature(report: Report, manifest: pathlib.Path, label: str) -> None:
    """Both transition signatures must be present and valid.  The legacy `.sig` is what an
    already-shipped P-256-only Manager reads to upgrade; the Ed25519 sidecar is what the
    transition build prefers from then on."""
    print(f"\n[7] {label} signatures")
    p256_signature = manifest.with_name(manifest.name + ".sig")
    ed25519_signature = manifest.with_name(manifest.name + ".ed25519.sig")
    p256_pubkey = REPO_ROOT / "data" / "agent_pubkey.bin"
    ed25519_pubkey = REPO_ROOT / "data" / "agent_ed25519_pubkey.bin"
    if not report.check(p256_pubkey.is_file(),
                        f"{show(p256_pubkey)} (legacy P-256 key) exists",
                        "generate it once with tools/make-signing-key.py"):
        return
    if not report.check(ed25519_pubkey.is_file(),
                        f"{show(ed25519_pubkey)} (Ed25519 key) exists",
                        "generate it once with tools/make-ed25519-signing-key.py"):
        return
    ed25519_key_bytes = ed25519_pubkey.read_bytes()
    if not report.check(len(ed25519_key_bytes) == 32,
                        "the embedded Ed25519 public key is exactly 32 raw bytes"):
        return
    if not report.check(p256_signature.is_file(),
                        f"{p256_signature.name} exists next to the manifest it signs",
                        "run tools/sign-manifest.py"):
        return
    if not report.check(ed25519_signature.is_file(),
                        f"{ed25519_signature.name} exists next to the manifest it signs",
                        "run tools/sign-manifest.py"):
        return
    if shutil.which("openssl") is None:
        report.check(False, "openssl is on PATH so the manifest signatures can be verified",
                     "install openssl; a release cannot pass without cryptographic verification")
        return
    result = subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(p256_pubkey),
                             "-signature", str(p256_signature), str(manifest)],
                            capture_output=True)
    detail = (result.stdout + result.stderr).decode("utf-8", "replace").strip()
    report.check(result.returncode == 0, "the legacy P-256 signature verifies",
                 detail)

    report.check(ed25519_signature.stat().st_size == 64,
                 "the Ed25519 signature is exactly 64 bytes")
    with tempfile.TemporaryDirectory(prefix="acnh-verify-ed25519-") as temporary_dir:
        temporary_root = pathlib.Path(temporary_dir)
        public_der = temporary_root / "ed25519-public.der"
        signing_input = temporary_root / "manifest.ed25519.input"
        public_der.write_bytes(ED25519_SPKI_PREFIX + ed25519_key_bytes)
        signing_input.write_bytes(ED25519_DOMAIN + manifest.read_bytes())
        result = subprocess.run([
            "openssl", "pkeyutl", "-verify", "-pubin", "-keyform", "DER",
            "-inkey", str(public_der), "-rawin", "-in", str(signing_input),
            "-sigfile", str(ed25519_signature)
        ], capture_output=True)
        detail = (result.stdout + result.stderr).decode("utf-8", "replace").strip()
        report.check(result.returncode == 0, "the Ed25519 signature verifies", detail)


def check_served_manifest(report: Report, path: pathlib.Path,
                          allow_legacy_compat: bool, label: str,
                          nro: pathlib.Path | None = None) -> None:
    """Verify one served manifest against its immutable Agent record.

    The release lock binds the Agent embedded in the current Manager NRO.  The served
    manifest may advertise a newer signed Agent release so an already-installed Manager
    can update it without rebuilding the NRO.
    """
    print(f"\n[3b] {label}")
    if not report.check(path.is_file(), f"{show(path)} exists"):
        return
    try:
        served = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        report.check(False, f"{label} is valid JSON", str(error))
        return
    if not report.check(isinstance(served, dict), f"{label} is an object"):
        return
    served_without_manager = dict(served)
    manager_entry = served_without_manager.pop("manager", None)
    agent = served_without_manager.get("agent")
    games = served_without_manager.get("games")
    if not report.check(isinstance(agent, dict), "served Agent metadata is an object"):
        return
    version = agent.get("version")
    if not report.check(isinstance(version, str) and version,
                        "served Agent version is a non-empty string"):
        return
    base_url = served_without_manager.get("baseUrl")
    expected_base = agent_base_url(version)
    if not report.check(base_url == expected_base,
                        "served Agent baseUrl is the API versioned path",
                        f"actual {base_url!r}"):
        return
    record_dir = REPO_ROOT / "packaging" / "agent" / version
    record_manifest = record_dir / "manifest.json"
    if not report.check(record_manifest.is_file(),
                        f"served Agent record exists: {show(record_manifest)}"):
        return
    try:
        record = json.loads(record_manifest.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        report.check(False, "served Agent record manifest is valid JSON", str(error))
        return
    expected = dict(record)
    expected["baseUrl"] = expected_base
    if allow_legacy_compat:
        normalized_agent, overlay, overlay_ok = strip_legacy_agent_compat(
            served_without_manager.get("agent"), expected.get("agent"))
        report.check(overlay_ok,
                     "API manifest uses only the approved legacy Agent compatibility fields",
                     f"overlay={overlay!r}")
        served_without_manager["agent"] = normalized_agent
    report.check(served_without_manager == expected,
                 f"{label} Agent fields equal its immutable release record")

    if not report.check(isinstance(games, list) and games,
                        "served Agent manifest lists at least one game"):
        return
    valid_games = [game for game in games if isinstance(game, dict)]
    if not report.check(valid_games,
                        "served Agent manifest game entries are objects"):
        return
    entries = {}
    for game in valid_games:
        if isinstance(game.get("files"), list):
            entries.update({
                entry.get("name"): entry
                for entry in game["files"]
                if isinstance(entry, dict) and isinstance(entry.get("name"), str)
            })
    for name in PAYLOAD_MAP:
        path = record_dir / name
        entry = entries.get(name)
        if not report.check(path.is_file(), f"served Agent file exists: {name}"):
            continue
        if not report.check(isinstance(entry, dict),
                            f"served Agent manifest records {name}"):
            continue
        report.check(path.stat().st_size == entry.get("size"),
                     f"served Agent {name} size matches the manifest")
        report.check(sha256_of(path) == str(entry.get("sha256", "")).lower(),
                     f"served Agent {name} hash matches the manifest")

    if not report.check(isinstance(manager_entry, dict),
                        f"{label} carries its Manager self-update object"):
        return
    manager_version = manager_entry.get("version")
    report.check(manager_version == app_version(),
                 f"{label} Manager version matches APP_VERSION",
                 f"actual {manager_version}")
    report.check(manager_entry.get("url") == nro_url(app_version()),
                 f"{label} Manager URL uses api.lextuo.com",
                 f"actual {manager_entry.get('url')!r}")
    manager_size = manager_entry.get("size")
    manager_sha256 = manager_entry.get("sha256")
    report.check(isinstance(manager_size, int) and manager_size > 0,
                 f"{label} Manager size is a positive integer")
    report.check(isinstance(manager_sha256, str) and
                 re.fullmatch(r"[0-9a-f]{64}", manager_sha256) is not None,
                 f"{label} Manager SHA-256 is a lowercase 64-digit digest")
    if nro is not None and report.check(nro.is_file(), f"Manager NRO exists: {show(nro)}"):
        report.check(manager_entry.get("size") == nro.stat().st_size,
                     f"{label} Manager size matches the NRO")
        report.check(str(manager_entry.get("sha256", "")).lower() == sha256_of(nro),
                     f"{label} Manager SHA-256 matches the NRO")

    version_path = record_dir / "acnh-agent.version"
    release_path = record_dir / "release.json"
    signature_path = record_dir / "release.json.sig"
    public_key_path = REPO_ROOT / "data" / "agent_ed25519_pubkey.bin"
    if not all(path.is_file() for path in (
            version_path, record_dir / "subsdk9", release_path, signature_path,
            public_key_path)):
        report.check(False, "served Agent release evidence files are complete")
        return
    try:
        release = json.loads(release_path.read_text(encoding="utf-8"))
        first_game = valid_games[0]
        identity = validate_release_evidence(
            release, version_path, record_dir / "subsdk9",
            release_path, signature_path, public_key_path.read_bytes(),
            str(first_game.get("titleId", "")),
            str(first_game.get("buildId", "")),
        )
    except (OSError, json.JSONDecodeError, ReleaseEvidenceError) as error:
        report.check(False, "served Agent signed release evidence is valid", str(error))
    else:
        report.check(True, "served Agent signed release evidence is valid")
        report.check(agent.get("version") == identity["agentVersion"] and
                     agent.get("commit") == identity["commit"],
                     "served Agent metadata matches the signed release")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--lock", type=pathlib.Path, default=DEFAULT_LOCK)
    parser.add_argument("--data", type=pathlib.Path, default=DEFAULT_DATA,
                        help="embedded build-input directory (default: data/)")
    parser.add_argument("--record", type=pathlib.Path, default=None,
                        help="release-record directory (default: packaging/agent/<version from the lock>)")
    parser.add_argument("--nro", type=pathlib.Path, default=None,
                        help="also bind this final release artifact to the signed record")
    parser.add_argument("--require-release-build", action="store_true",
                        help="with --nro, reject dirty, development, or unstamped builds")
    args = parser.parse_args(argv)
    if args.require_release_build and args.nro is None:
        parser.error("--require-release-build requires --nro")

    report = Report()

    if not args.lock.is_file():
        print(f"error: no release lock at {args.lock} (run tools/release.sh first)", file=sys.stderr)
        return 2
    lock = json.loads(args.lock.read_text())
    version = lock["agentVersion"]
    record_dir = args.record or (REPO_ROOT / "packaging" / "agent" / version)

    print(f"lock {show(args.lock)}: agent {version} / "
          f"commit {lock.get('commit')} / buildFlags {lock.get('buildFlags')}")

    print("\n[1] release identity")
    report.check(isinstance(lock.get("agentVersion"), str) and
                 bool(lock.get("agentVersion")),
                 "the lock names an Agent version")
    # The lock pins the key this release's manifest is signed with.  Every shipped app only
    # trusts the key it was built with, so a change here is an identity change and has to be an
    # explicit line in the release diff -- not something that slips through unnoticed.
    embedded_pubkey = args.data / "agent_pubkey.bin"
    if report.check(embedded_pubkey.is_file(),
                    f"{show(embedded_pubkey)} exists (the key the app embeds)",
                    "generate it once with tools/make-signing-key.py"):
        report.check(lock.get("signingPublicKeySha256") == sha256_of(embedded_pubkey).lower(),
                     "the lock records this build's signing public key",
                     f"lock {lock.get('signingPublicKeySha256')} != data {sha256_of(embedded_pubkey)}"
                     " -- a key change breaks every shipped app, so it must be deliberate")
    embedded_ed25519_pubkey = args.data / "agent_ed25519_pubkey.bin"
    if report.check(embedded_ed25519_pubkey.is_file(),
                    f"{show(embedded_ed25519_pubkey)} exists (the Ed25519 key the app embeds)",
                    "generate it once with tools/make-ed25519-signing-key.py"):
        report.check(len(embedded_ed25519_pubkey.read_bytes()) == 32,
                     "the Ed25519 public key is 32 raw bytes")
        report.check(
            lock.get("ed25519SigningPublicKeySha256") ==
            sha256_of(embedded_ed25519_pubkey).lower(),
            "the lock records this build's Ed25519 signing public key",
            f"lock {lock.get('ed25519SigningPublicKeySha256')} != "
            f"data {sha256_of(embedded_ed25519_pubkey)} -- a key change must be deliberate")

    print(f"\n[2] release record packaging/agent/{version}/")
    if not report.check(record_dir.is_dir(), f"{show(record_dir)} exists"):
        return 1
    nso_sha = sha256_of(record_dir / "subsdk9")
    npdm_sha = sha256_of(record_dir / "main.npdm")
    report.check(nso_sha == lock["nsoSha256"], "subsdk9 hash matches the lock",
                 f"{nso_sha[:16]}… != {lock['nsoSha256'][:16]}…")
    report.check(npdm_sha == lock["npdmSha256"], "main.npdm hash matches the lock",
                 f"{npdm_sha[:16]}… != {lock['npdmSha256'][:16]}…")
    sidecar = json.loads((record_dir / "acnh-agent.version").read_text())
    report.check(sidecar.get("agentVersion") == version, "acnh-agent.version version matches the lock")
    if lock.get("commit"):
        report.check(sidecar.get("commit") == lock.get("commit"),
                     "acnh-agent.version commit matches the lock")
    manifest = json.loads((record_dir / "manifest.json").read_text())
    report.check(manifest["agent"]["version"] == version, "manifest agent version matches the lock")
    if lock.get("commit"):
        report.check(manifest["agent"].get("commit") == lock.get("commit"),
                     "manifest commit matches the lock")

    release_manifest = None
    release_signature = None
    current_release = any(field in lock for field in RELEASE_EVIDENCE_FIELDS)
    if current_release:
        release_manifest = record_dir / "release.json"
        release_signature = record_dir / "release.json.sig"
        report.check(release_manifest.is_file(),
                     "the record contains the signed Agent release.json")
        report.check(release_signature.is_file(),
                     "the record contains the Agent release.json.sig")
    else:
        print("  skip legacy lock has no Agent release.json sidecars")

    public_key_path = args.data / "agent_ed25519_pubkey.bin"
    if (public_key_path.is_file() and
            release_manifest is not None and release_manifest.is_file() and
            release_signature is not None and release_signature.is_file()):
        try:
            release = load_json(release_manifest)
            identity = validate_lock_evidence(
                lock, record_dir / "acnh-agent.version", record_dir / "subsdk9",
                release_manifest, release, release_signature,
                public_key_path.read_bytes(),
                str(lock.get("game", {}).get("titleId", "")),
                str(lock.get("game", {}).get("buildId", "")),
            )
        except ReleaseEvidenceError as error:
            report.check(False, "signed Agent release evidence is valid", str(error))
        else:
            report.check(True, "signed Agent release evidence is valid")
            if identity is not None:
                report.check(
                    lock.get("agentReleaseTag") == identity["tag"] and
                    lock.get("agentReleaseManifestSha256") == identity["manifestSha256"] and
                    lock.get("agentReleaseSignatureSha256") == identity["signatureSha256"] and
                    lock.get("agentVersionSha256") == identity["versionSha256"] and
                    lock.get("agentReleaseKeyId") == identity["keyId"],
                    "lock pins the verified Agent release, version file, signature and key")
    entries = {f["name"]: f for game in manifest["games"] for f in game["files"]}
    for name, entry in entries.items():
        path = record_dir / name
        if not report.check(path.is_file(), f"{name} referenced by the manifest exists in the record"):
            continue
        report.check(path.stat().st_size == entry["size"], f"{name} size matches the manifest")
        report.check(sha256_of(path).upper() == entry["sha256"].upper(),
                     f"{name} hash matches the manifest")

    print(f"\n[3] embedded build input {show(args.data)}/")
    report.check((args.data / "manifest.bin").read_bytes() ==
                 (record_dir / "manifest.json").read_bytes(),
                 "manifest.bin equals the record's manifest.json")
    check_served_manifest(
        report,
        REPO_ROOT / "packaging" / "static" / "agent-manifest.json",
        True,
        "API canonical manifest",
        args.nro,
    )
    for name, data_name in PAYLOAD_MAP.items():
        path = args.data / data_name
        if not report.check(path.is_file(), f"{data_name} exists"):
            continue
        report.check(path.read_bytes() == (record_dir / name).read_bytes(),
                     f"{data_name} is byte-identical to the record's {name}")

    print(f"\n[4] embedded desktop forwarder {show(args.data)}/")
    forwarder = args.data / "forwarder_nsp.bin"
    forwarder_meta = args.data / "forwarder_nsp_meta.bin"
    if report.check(forwarder.is_file(), "forwarder_nsp.bin exists"):
        if report.check(forwarder_meta.is_file(), "forwarder_nsp_meta.bin exists"):
            metadata = json.loads(forwarder_meta.read_text())
            report.check(forwarder.stat().st_size == metadata.get("size"),
                         "the forwarder NSP size matches its source record")
            report.check(sha256_of(forwarder) == metadata.get("nspSha256"),
                         "the forwarder NSP hash matches its source record")
            expected = app_version()
            report.check(metadata.get("displayVersion") == expected,
                         f"the forwarder display version matches APP_VERSION ({expected})",
                         f"forwarder {metadata.get('displayVersion')} != app {expected}")
            source_dir = REPO_ROOT / "packaging" / "forwarder" / "hbl-3.0.0"
            source_record = source_dir / "SOURCE.json"
            if report.check(source_record.is_file(), "the hbl source record exists"):
                source = json.loads(source_record.read_text())
                report.check(metadata.get("loaderSource") == source,
                             "the forwarder provenance matches the checked-in hbl source")
                report.check(not (source_dir / "main").exists() and
                             not (source_dir / "main.npdm").exists(),
                             "no compiled hbl loader binary is checked in")
                source_files = {
                    "sourceMainSha256": source_dir / "source" / "main.c",
                    "sourceTrampolineSha256": source_dir / "source" / "trampoline.s",
                    "npdmConfigSha256": source_dir / "hbl.json",
                    "cmakeListsSha256": source_dir / "CMakeLists.txt",
                }
                for field, path in source_files.items():
                    report.check(path.is_file() and sha256_of(path) == source.get(field),
                                 f"{path.relative_to(REPO_ROOT)} matches the hbl source record")

    if args.nro is not None:
        print(f"\n[5] NRO embedded content {args.nro}")
        if not report.check(args.nro.is_file(), "the NRO exists"):
            return 1
        blob = args.nro.read_bytes()
        report.check((record_dir / "manifest.json").read_bytes() in blob,
                     "the NRO contains the embedded manifest")
        for name in PAYLOAD_MAP:
            payload = (record_dir / name).read_bytes()
            report.check(payload in blob, f"the NRO contains {name}'s raw bytes ({len(payload)} B)")
        # The public key is a build input like the payloads, but no stamp covers data/: without
        # this check, regenerating the key, re-signing the manifest and forgetting to rebuild
        # the NRO passes every local check while every player's app rejects the new signature.
        pubkey_bytes = (args.data / "agent_pubkey.bin").read_bytes()
        report.check(pubkey_bytes in blob,
                     f"the NRO embeds the current legacy public key ({len(pubkey_bytes)} B)")
        ed25519_pubkey_bytes = (args.data / "agent_ed25519_pubkey.bin").read_bytes()
        report.check(ed25519_pubkey_bytes in blob,
                     f"the NRO embeds the current Ed25519 public key "
                     f"({len(ed25519_pubkey_bytes)} B)")
        if forwarder.is_file():
            report.check(forwarder.read_bytes() in blob,
                         f"the NRO embeds the forwarder NSP ({forwarder.stat().st_size} B)")

        expected = source_tree_hash(REPO_ROOT)
        stamps = sorted({m.group(0).decode() for m in STAMP_RE.finditer(blob)})
        found = sorted({m.group(1).decode() for m in STAMP_RE.finditer(blob)})
        print(f"  NRO build stamp: {stamps or '(none)'}")
        print(f"  current source tree: src:{expected}")
        report.check(expected in found,
                     "the NRO was built from the current source tree (src: stamp matches)",
                     f"NRO={found or 'none'} current={expected} -- source changed but the NRO was not rebuilt")
        if args.require_release_build:
            report.check(bool(stamps),
                         "a formal release NRO carries a build stamp")
            report.check(not any("-dirty" in stamp for stamp in stamps),
                         "the NRO was built from a clean worktree",
                         "the build stamp contains -dirty")
            report.check(any(stamp.endswith("+release") for stamp in stamps),
                         "the NRO is a release build without development aids",
                         "the build stamp does not contain +release")
        elif any("-dirty" in stamp for stamp in stamps):
            print("  note the NRO stamp says -dirty: the repo was dirty at build time (not a release)")

    check_third_party(report)
    check_manifest_signature(
        report,
        REPO_ROOT / "packaging" / "static" / "agent-manifest.json",
        "API canonical manifest",
    )
    print()
    if report.failures:
        print(f"{report.checks} checks, {len(report.failures)} failed:"
              + ", ".join(report.failures))
        return 1
    print(f"all {report.checks} checks passed.")
    return 0


THIRD_PARTY_PINS = (
    (
        "picohttpparser/picohttpparser.h",
        "1fc9074dd12418b2b91e55ef3a8279bccf8d3577b790dea6f2f908ab2a157f1c",
    ),
    (
        "picohttpparser/picohttpparser.c",
        "6480689711996bc9a219e26df27ac32ebbb7dce2f24a63a316d041b08f646199",
    ),
    ("qrcodegen/qrcodegen.h", "e82df4bff37d18b5863b9e7486fe6bda1b6cda8c3b9ecebfec473907265cb589"),
    ("qrcodegen/qrcodegen.c", "6a2b9cc65176f2345dde260c74b6d352627e8a0a6385d086ae0e9c5d0913c70c"),
)


def check_third_party(report: Report) -> None:
    """The vendored libraries may only be replaced by a deliberate re-pin (source/third_party/
    README.md explains the update procedure); this check is what makes that stick."""
    print("\n[6] vendored third-party sources")
    root = REPO_ROOT / "source" / "third_party"
    for relative, expected in THIRD_PARTY_PINS:
        path = root / relative
        if not report.check(path.is_file(), f"{relative} exists"):
            continue
        report.check(sha256_of(path) == expected, f"{relative} is the pinned upstream revision")

    return None


if __name__ == "__main__":
    raise SystemExit(main())
