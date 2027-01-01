#!/usr/bin/env python3
"""Import an acnh-agent release into this repo (release gate).

Gate (everything must pass before anything is written; failures say why):
  1. release.json.sig verifies with the Ed25519 public key shared with the Manager;
  2. the exact version sidecar and NSO match hashes in that signed manifest;
  3. the signed manifest declares support for the requested title/build;
  4. the derived main.npdm passes acnh-agent's make-minimal-npdm.py --verify;
  5. the profile's (titleId, buildId) matches --content-id/--build-id.

Agent versions, protocol versions, ABI numbers and build flags are deliberately not
treated as install compatibility gates. The release pipeline is responsible for
deciding which build to sign; Manager installs any package that verifies.

On success it writes the release record and served manifest, and never touches acnh-agent's
dist/.  A normal import also updates the embedded payload and release lock; `--remote-only`
keeps those Manager build inputs unchanged so an already-published Manager can serve a newer
Agent without a new NRO:
  packaging/agent-lock.json              release lock (version/commit/knobs/hashes/profile
                                           and signed Agent release evidence)
  packaging/agent/<agentVersion>/        release record, original file names kept:
                                           subsdk9 / main.npdm / acnh-agent.version / manifest.json
                                           release.json / release.json.sig
  data/manifest.bin                      embedded release manifest (json text)
  data/<name>.bin                        embedded payload files (renamed build inputs)
  packaging/static/agent-manifest.json   the signed manifest uploaded to api.lextuo.com;
                                         the release pipeline adds the Manager update object
`data/` is devkitPro's DATA directory: the build turns each file into a symbol of the same
name (`subsdk9.bin` -> `subsdk9_bin` / `subsdk9_bin_size`) and links it into the NRO's
.rodata.  That is why the official channel needs neither romfs nor devoptab nor any service,
and why it installs offline.  Files in DATA must carry the .bin suffix (the build rule is
`%.bin.o: %.bin`); dots in the name become underscores, so the embedded name is
`<source from the manifest, dots replaced>.bin`.

Usage (--nso/--npdm/--version-json/--release-json/--release-signature are all required:
a release must come from artifacts built just now, never from whatever sits in
acnh-agent/dist; run tools/release.sh for the whole chain):

    python3 tools/import-agent-release.py \\
        --nso <build output>/acnh-agent.nso \\
        --npdm <derived dir>/main.npdm \\
        --version-json <build output>/version.json \\
        --release-json <package>/release.json \\
        --release-signature <package>/release.json.sig \\
        --original-npdm ../../dump/acnh-3.0.3/exefs/main.npdm
"""

import argparse
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

from agent_release import (
    ReleaseEvidenceError,
    sha256_of,
    validate_release_evidence,
)
from release_paths import agent_base_url
from served_manifest import build_served_manifest, with_legacy_agent_compat

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
WORKSPACE = REPO_ROOT.parent.parent
AGENT = WORKSPACE / "src" / "acnh-agent"

DEFAULT_ORIGINAL_NPDM = AGENT / "research" / "acnh-3.0.3" / "exefs"
DEFAULT_NPDM_TOOL = AGENT / "tools" / "make-minimal-npdm.py"
DEFAULT_PROFILES = AGENT / "tools" / "profiles.json"

EXEFS = "atmosphere/contents/01006F8002326000/exefs"
TITLE_ID = "01006F8002326000"
TITLE_VERSION = 2228224
DISPLAY_VERSION = "3.0.3"
DEFAULT_CONTENT_ID = "E10617820DB06889E1638499478DA0DE"
DEFAULT_BUILD_ID = "FF1D1C05670DB6021C85B624A710B963"


def fail(message: str) -> int:
    print(f"REFUSED: {message}", file=sys.stderr)
    return 2


def archive_agent_record(record_dir: pathlib.Path,
                         sources: dict[str, pathlib.Path]) -> str | None:
    """Create a new public Agent archive or prove an existing one is byte-identical."""
    manifest = record_dir / "manifest.json"
    exists = manifest.is_file()
    if record_dir.exists() and not exists:
        return f"incomplete immutable Agent record already exists: {record_dir}"
    if exists:
        for name, source in sources.items():
            target = record_dir / name
            if not target.is_file():
                return f"existing Agent record is missing {name}: {record_dir}"
            if target.read_bytes() != source.read_bytes():
                return (f"Agent record already contains different {name}; "
                        "existing release records are immutable")
        return None
    record_dir.mkdir(parents=True, exist_ok=True)
    for name, source in sources.items():
        shutil.copyfile(source, record_dir / name)
    return None


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--nso", type=pathlib.Path,
                        help="dist/acnh-agent.nso built just now (no stale artifacts)")
    parser.add_argument("--npdm", type=pathlib.Path,
                        help="main.npdm derived by make-minimal-npdm.py")
    parser.add_argument("--version-json", type=pathlib.Path,
                        help="dist/version.json built just now")
    parser.add_argument("--release-json", type=pathlib.Path,
                        help="signed Agent release.json from the verified package")
    parser.add_argument("--release-signature", type=pathlib.Path,
                        help="detached release.json.sig from the verified package")
    parser.add_argument("--release-public-key", type=pathlib.Path,
                        default=REPO_ROOT / "data" / "agent_ed25519_pubkey.bin",
                        help="pinned raw Ed25519 release public key")
    parser.add_argument("--original-npdm", type=pathlib.Path, default=None,
                        help="original ACNH main.npdm (used to replay-check the derived NPDM)")
    parser.add_argument("--npdm-tool", type=pathlib.Path, default=DEFAULT_NPDM_TOOL)
    parser.add_argument("--profiles", type=pathlib.Path, default=DEFAULT_PROFILES)
    parser.add_argument("--content-id", default=DEFAULT_CONTENT_ID)
    parser.add_argument("--build-id", default=DEFAULT_BUILD_ID)
    parser.add_argument("--app-min-version", default="0.1.0")
    parser.add_argument(
        "--remote-only", action="store_true",
        help="publish a newer Agent channel without changing the embedded Manager "
             "payload, Agent lock, data/, or APP_VERSION")
    parser.add_argument("--dry-run", action="store_true", help="run the gate only, write nothing")
    args = parser.parse_args(argv)

    missing = [flag for flag, value in (
        ("--nso", args.nso),
        ("--npdm", args.npdm),
        ("--version-json", args.version_json),
        ("--release-json", args.release_json),
        ("--release-signature", args.release_signature),
    )
               if value is None]
    if missing:
        print(f"error: {' '.join(missing)} required; run tools/release.sh for the whole chain",
              file=sys.stderr)
        return 1
    for path in (args.nso, args.npdm, args.version_json, args.release_json,
                 args.release_signature, args.release_public_key, args.profiles):
        if not path.is_file():
            print(f"error: missing input {path}", file=sys.stderr)
            return 1

    profiles = json.loads(args.profiles.read_text())
    entry = next((profile for profile in profiles.get("profiles", [])
                  if str(profile.get("titleIdText", "")).upper() == TITLE_ID),
                 None)
    if entry is None:
        return fail(f"profiles.json has no entry for title {TITLE_ID}")
    profile_id = entry.get("id")
    if not isinstance(profile_id, str) or not profile_id:
        return fail("profiles.json profile entry has no id")
    if str(entry.get("buildId", "")).upper() != args.build_id.upper():
        return fail(
            f"profile buildId {entry.get('buildId')} != --build-id {args.build_id}")

    release = json.loads(args.release_json.read_text())
    release_public_key = args.release_public_key.read_bytes()
    try:
        release_identity = validate_release_evidence(
            release, args.version_json, args.nso, args.release_json,
            args.release_signature, release_public_key, TITLE_ID, args.build_id)
    except ReleaseEvidenceError as error:
        return fail(str(error))

    nso_sha = release_identity["nsoSha256"]
    npdm_sha = sha256_of(args.npdm)

    if args.original_npdm is not None:
        if not args.original_npdm.is_file():
            return fail(f"original npdm not found: {args.original_npdm}")
        # Structural check, including "every svc bit we need is granted".
        result = subprocess.run([sys.executable, str(args.npdm_tool), "--verify",
                                 str(args.npdm)], capture_output=True, text=True)
        if result.returncode != 0:
            return fail("make-minimal-npdm.py --verify failed:\n" +
                        (result.stdout + result.stderr).strip())
        # Replay: derive once more from the same original NPDM and require the result to be
        # byte-identical to the file we were handed -- so "the derived NPDM matches the
        # original" is computed, not promised.
        with tempfile.TemporaryDirectory(prefix="acnh-import-npdm-") as tmp:
            replay = subprocess.run([sys.executable, str(args.npdm_tool),
                                     "--input", str(args.original_npdm), "--outdir", tmp],
                                    capture_output=True, text=True)
            if replay.returncode != 0:
                return fail("make-minimal-npdm.py replay failed:\n" +
                            (replay.stdout + replay.stderr).strip())
            derived = pathlib.Path(tmp) / "main.npdm"
            if not derived.is_file():
                return fail("replay did not produce main.npdm")
            derived_sha = sha256_of(derived)
            if derived_sha != npdm_sha:
                return fail(f"NPDM replay mismatch: derived={derived_sha} given={npdm_sha}")

    agent_version = release_identity["agentVersion"]
    # Both trust anchors are recorded so that changing either one is an explicit, reviewable
    # line in the release diff instead of a silent identity swap.  The P-256 key is required
    # during the migration window; every new signature is Ed25519.
    pubkey = REPO_ROOT / "data" / "agent_pubkey.bin"
    if not pubkey.is_file():
        return fail(f"missing {pubkey.relative_to(REPO_ROOT)} (generate it with "
                    "tools/make-signing-key.py before importing a release)")
    ed25519_pubkey = REPO_ROOT / "data" / "agent_ed25519_pubkey.bin"
    if not ed25519_pubkey.is_file():
        return fail(f"missing {ed25519_pubkey.relative_to(REPO_ROOT)} (generate it with "
                    "tools/make-ed25519-signing-key.py before importing a release)")
    if ed25519_pubkey.stat().st_size != 32:
        return fail(f"{ed25519_pubkey.relative_to(REPO_ROOT)} must contain 32 raw bytes")
    if release_public_key != ed25519_pubkey.read_bytes():
        return fail("release public key differs from the key embedded in ACNH-Manager")
    lock = {
        "agentVersion": agent_version,
        "commit": release_identity["commit"],
        "agentReleaseTag": release_identity["tag"],
        "agentReleaseManifestSha256": release_identity["manifestSha256"],
        "agentReleaseSignatureSha256": release_identity["signatureSha256"],
        "agentVersionSha256": release_identity["versionSha256"],
        "agentReleaseKeyId": release_identity["keyId"],
        "nsoSha256": nso_sha,
        "npdmSha256": npdm_sha,
        "signingPublicKeySha256": hashlib.sha256(pubkey.read_bytes()).hexdigest(),
        "ed25519SigningPublicKeySha256":
            hashlib.sha256(ed25519_pubkey.read_bytes()).hexdigest(),
        "game": {
            "profile": profile_id,
            "titleId": TITLE_ID,
            "version": TITLE_VERSION,
            "displayVersion": DISPLAY_VERSION,
            "contentId": args.content_id.upper(),
            "buildId": args.build_id.upper(),
        },
    }

    if args.dry_run:
        print("gate passed (dry run):")
        if args.remote_only:
            print("mode: remote Agent channel only (embedded Manager payload is unchanged)")
        print(json.dumps(lock, indent=2))
        return 0

    latest_path = REPO_ROOT / "packaging" / "static" / "agent-manifest.json"
    previous_manager = None
    if args.remote_only:
        try:
            previous_latest = json.loads(latest_path.read_text(encoding="utf-8"))
            previous_manager = previous_latest.get("manager")
        except (OSError, ValueError) as error:
            return fail(f"cannot read the existing served Agent channel: {error}")
        if not isinstance(previous_manager, dict):
            return fail("remote-only publishing requires the existing manager self-update object")

    lock_path = REPO_ROOT / "packaging" / "agent-lock.json"

    # (1) Release record: original file names, packaging/agent/<version>/, held by this repo.
    #     The signed Agent manifest and signature sit beside the three installable payloads.
    record_dir = REPO_ROOT / "packaging" / "agent" / agent_version
    record_sources = {
        "subsdk9": args.nso,
        "main.npdm": args.npdm,
        "acnh-agent.version": args.version_json,
        "release.json": args.release_json,
        "release.json.sig": args.release_signature,
    }
    record_files = {
        name: record_dir / name for name in record_sources
    }
    record_manifest = record_dir / "manifest.json"
    record_already_exists = record_manifest.is_file()
    record_error = archive_agent_record(record_dir, record_sources)
    if record_error is not None:
        return fail(record_error)
    if not args.remote_only:
        lock_path.parent.mkdir(parents=True, exist_ok=True)
        lock_path.write_text(json.dumps(lock, indent=2) + "\n")

    # (2) Embedded payload: renamed copies of the record above, placed in devkitPro's DATA
    #     directory so bin2s turns them into .rodata symbols at build time.
    data_dir = REPO_ROOT / "data"
    payload_files = {
        "subsdk9": data_dir / "subsdk9.bin",
        "main.npdm": data_dir / "main_npdm.bin",
        "acnh-agent.version": data_dir / "acnh_agent_version.bin",
    }
    if not args.remote_only:
        data_dir.mkdir(parents=True, exist_ok=True)
        for name, path in payload_files.items():
            shutil.copyfile(record_files[name], path)

    manifest = {
        "schema": 1,
        "channel": "stable",
        "generated": "",
        "app": {"minVersion": args.app_min_version},
        "agent": {
            "version": agent_version,
            "commit": release_identity["commit"],
        },
        # `files[].source` is relative to the versioned static release directory.
        "baseUrl": agent_base_url(agent_version),
        "changelog": "",
        "games": [
            {
                "profile": profile_id,
                "titleId": TITLE_ID,
                "version": TITLE_VERSION,
                "displayVersion": DISPLAY_VERSION,
                "contentId": args.content_id.upper(),
                "buildId": args.build_id.upper(),
                "files": [
                    {
                        "name": "subsdk9",
                        "source": "subsdk9",
                        "target": f"{EXEFS}/subsdk9",
                        "size": args.nso.stat().st_size,
                        "sha256": nso_sha,
                        "restart": "game",
                    },
                    {
                        "name": "main.npdm",
                        "source": "main.npdm",
                        "target": f"{EXEFS}/main.npdm",
                        "size": args.npdm.stat().st_size,
                        "sha256": npdm_sha,
                        "restart": "game",
                    },
                    {
                        "name": "acnh-agent.version",
                        "source": "acnh-agent.version",
                        "target": f"{EXEFS}/acnh-agent.version",
                        "size": record_files["acnh-agent.version"].stat().st_size,
                        "sha256": sha256_of(record_files["acnh-agent.version"]),
                        "restart": "none",
                    },
                ],
            }
        ],
    }
    # The record keeps the original file name; the embedded copy is renamed manifest.bin.
    # Re-importing an existing immutable record must not rewrite it merely to change its public
    # base URL.  Published Manifest generation applies the API address separately.
    manifest_text = json.dumps(manifest, indent=2) + "\n"
    if record_already_exists:
        manifest_text = record_manifest.read_text(encoding="utf-8")
        manifest = json.loads(manifest_text)
    else:
        record_manifest.write_text(manifest_text)
    if args.remote_only:
        served = build_served_manifest(manifest, previous_manager)
        latest_path.write_text(json.dumps(served, indent=2) + "\n")
        manifest_path = None
    else:
        manifest_path = data_dir / "manifest.bin"
        manifest_path.write_text(manifest_text)
        # The release pipeline adds Manager self-update and the legacy view before signing.
        latest_path.parent.mkdir(parents=True, exist_ok=True)
        latest_path.write_text(json.dumps(with_legacy_agent_compat(manifest), indent=2) + "\n")

    print(f"imported agent {agent_version} (commit {release_identity['commit']})")
    if args.remote_only:
        print("  mode:    remote Agent channel only; embedded Manager payload is unchanged")
    else:
        print(f"  lock:    {lock_path.relative_to(REPO_ROOT)}")
    print(f"  record:  {record_dir.relative_to(REPO_ROOT)}/ "
          f"(subsdk9 / main.npdm / acnh-agent.version / manifest.json / "
          f"release.json / release.json.sig)")
    if not args.remote_only:
        for name, path in payload_files.items():
            print(f"  payload: {path.relative_to(REPO_ROOT)}  ({name}, "
                  f"{path.stat().st_size} B)")
        print(f"  manifest: {manifest_path.relative_to(REPO_ROOT)} "
              f"({manifest_path.stat().st_size} B)")
    print(f"  latest:   {latest_path.relative_to(REPO_ROOT)} (fetched by the in-app update check)")
    print(f"  nso sha256={nso_sha[:16]}…  npdm sha256={npdm_sha[:16]}…")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
