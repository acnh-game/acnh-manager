#!/usr/bin/env python3
"""Publish the verified current release to the public static release root."""

from __future__ import annotations

import argparse
import dataclasses
import hashlib
import json
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_HOST = "sh1"
REMOTE_ROOT = "/var/www/lextuo.com/acnh/releases"
PUBLIC_ROOT = "https://api.lextuo.com/acnh/releases/"
STABLE_MANIFEST = "agent-manifest.json"
STABLE_SIGNATURES = (
    "agent-manifest.json.sig",
    "agent-manifest.json.ed25519.sig",
)
AGENT_FILES = ("subsdk9", "main.npdm", "acnh-agent.version")
MAX_DOWNLOAD = 32 * 1024 * 1024
REMOTE_STAGE_PREFIX = "/var/tmp/acnh-static-publish."
VERSION_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+(?:[-+][0-9A-Za-z.-]+)?$")


@dataclasses.dataclass(frozen=True)
class Artifact:
    local_path: pathlib.Path | None
    relative_path: str
    size: int
    sha256: str
    content_type: str
    immutable: bool


def sha256_file(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def validate_version(value: object, label: str) -> str:
    if not isinstance(value, str) or VERSION_RE.fullmatch(value) is None:
        raise ValueError(f"{label} is not a supported version: {value!r}")
    return value


def validate_relative(value: object, label: str) -> str:
    if not isinstance(value, str) or not value or "\\" in value:
        raise ValueError(f"{label} is not a safe relative path: {value!r}")
    path = pathlib.PurePosixPath(value)
    if path.is_absolute() or any(part in ("", ".", "..") for part in path.parts):
        raise ValueError(f"{label} is not a safe relative path: {value!r}")
    return path.as_posix()


def app_version(repo_root: pathlib.Path) -> str:
    for line in (repo_root / "Makefile").read_text(encoding="utf-8").splitlines():
        if line.startswith("APP_VERSION") and ":=" in line:
            return line.split(":=", 1)[1].strip()
    raise ValueError("APP_VERSION not found in Makefile")


def manifest_file_entries(manifest: dict) -> list[dict]:
    entries: list[dict] = []
    games = manifest.get("games")
    if not isinstance(games, list):
        raise ValueError("manifest games must be a list")
    for game in games:
        if not isinstance(game, dict):
            raise ValueError("manifest game entry must be an object")
        files = game.get("files")
        if not isinstance(files, list):
            raise ValueError("manifest game files must be a list")
        for entry in files:
            if not isinstance(entry, dict):
                raise ValueError("manifest file entry must be an object")
            entries.append(entry)
    names = {entry.get("name") for entry in entries}
    missing = [name for name in AGENT_FILES if name not in names]
    if missing:
        raise ValueError(f"manifest is missing Agent files: {', '.join(missing)}")
    return entries


def checked_artifact(
    local_path: pathlib.Path,
    relative_path: str,
    expected_size: int,
    expected_sha256: str,
    content_type: str,
    immutable: bool,
) -> Artifact:
    if not local_path.is_file():
        raise ValueError(f"missing release file: {local_path}")
    size = local_path.stat().st_size
    digest = sha256_file(local_path)
    if size != expected_size:
        raise ValueError(
            f"{relative_path} size mismatch: local={size} manifest={expected_size}")
    if digest != str(expected_sha256).lower():
        raise ValueError(
            f"{relative_path} hash mismatch: local={digest} "
            f"manifest={expected_sha256}")
    return Artifact(local_path, relative_path, size, digest, content_type, immutable)


def build_release_plan(repo_root: pathlib.Path = REPO_ROOT,
                       nro: pathlib.Path | None = None) -> list[Artifact]:
    manifest_path = repo_root / "packaging" / "static" / STABLE_MANIFEST
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if not isinstance(manifest, dict):
        raise ValueError("agent-manifest.json must contain a JSON object")

    agent = manifest.get("agent")
    manager = manifest.get("manager")
    if not isinstance(agent, dict) or not isinstance(manager, dict):
        raise ValueError("manifest must contain agent and manager objects")
    agent_version = validate_version(agent.get("version"), "agent.version")
    manager_version = validate_version(manager.get("version"), "manager.version")
    if manager_version != app_version(repo_root):
        raise ValueError(
            f"manager version {manager_version} does not match "
            f"APP_VERSION {app_version(repo_root)}")

    plan: list[Artifact] = []
    agent_root = repo_root / "packaging" / "agent" / agent_version
    record = json.loads((agent_root / "manifest.json").read_text(encoding="utf-8"))
    for entry in manifest_file_entries(record):
        source = validate_relative(entry.get("source"), "Agent source")
        plan.append(checked_artifact(
            agent_root / source,
            f"agent/{agent_version}/{source}",
            entry.get("size"),
            entry.get("sha256"),
            "application/octet-stream",
            True,
        ))

    nro_name = f"acnh-manager-{manager_version}.nro"
    manager_relative = f"manager/{nro_name}"
    manager_size = manager.get("size")
    manager_sha256 = manager.get("sha256")
    if not isinstance(manager_size, int) or manager_size <= 0:
        raise ValueError("manager.size must be a positive integer")
    if (not isinstance(manager_sha256, str) or
            re.fullmatch(r"[0-9a-f]{64}", manager_sha256) is None):
        raise ValueError("manager.sha256 must be a lowercase SHA-256 digest")
    if nro is None:
        plan.append(Artifact(
            None,
            manager_relative,
            manager_size,
            manager_sha256,
            "application/octet-stream",
            True,
        ))
    else:
        plan.append(checked_artifact(
            nro,
            manager_relative,
            manager_size,
            manager_sha256,
            "application/octet-stream",
            True,
        ))

    for name in STABLE_SIGNATURES:
        path = manifest_path.parent / name
        if not path.is_file():
            raise ValueError(f"missing manifest signature: {path}")
        plan.append(Artifact(
            path,
            name,
            path.stat().st_size,
            sha256_file(path),
            "application/octet-stream",
            False,
        ))

    plan.append(Artifact(
        manifest_path,
        STABLE_MANIFEST,
        manifest_path.stat().st_size,
        sha256_file(manifest_path),
        "application/json",
        False,
    ))
    return plan


def verify_local_release(repo_root: pathlib.Path,
                         nro: pathlib.Path | None) -> None:
    command = [sys.executable, str(repo_root / "tools" / "verify-release.py")]
    if nro is not None:
        command.extend(["--nro", str(nro)])
    subprocess.run(
        command,
        cwd=repo_root,
        check=True,
    )


def print_plan(plan: list[Artifact]) -> None:
    print("static release plan:")
    for artifact in plan:
        cache = "immutable" if artifact.immutable else "revalidated"
        print(
            f"  {artifact.relative_path} "
            f"size={artifact.size} sha256={artifact.sha256[:16]}... "
            f"cache={cache}"
        )


def ssh_run(host: str, arguments: list[str], *, input_text: str | None = None) -> str:
    result = subprocess.run(
        ["ssh", host, *arguments],
        input=input_text,
        text=True,
        capture_output=True,
        check=False,
    )
    if result.returncode != 0:
        detail = result.stderr.strip() or result.stdout.strip()
        raise RuntimeError(f"ssh {host} failed ({result.returncode}): {detail}")
    return result.stdout


def remote_install_script(
    plan: list[Artifact],
    stage_names: list[str | None],
) -> str:
    lines = [
        "set -euo pipefail",
        f"stage={shlex.quote('')}",
        "stage=\"$1\"",
        f"root={shlex.quote(REMOTE_ROOT)}",
        "backup=\"$stage/backup\"",
        "rollback_needed=0",
        "cleanup() {",
        "    rm -rf -- \"$stage\"",
        "}",
        "rollback() {",
        "    code=$?",
        "    if [ \"$code\" -ne 0 ] && [ \"$rollback_needed\" -eq 1 ]; then",
        "        for marker in \"$backup\"/*.present \"$backup\"/*.absent; do",
        "            [ -e \"$marker\" ] || continue",
        "            name=${marker##*/}",
        "            name=${name%.*}",
        "            target=\"$root/$name\"",
        "            if [ \"${marker##*.}\" = present ]; then",
        "                tmp=\"$target.rollback.$$\"",
        "                install -m 0644 \"$backup/$name\" \"$tmp\"",
        "                mv -f -- \"$tmp\" \"$target\"",
        "            else",
        "                rm -f -- \"$target\"",
        "            fi",
        "        done",
        "    fi",
        "    cleanup",
        "    exit \"$code\"",
        "}",
        "trap rollback EXIT",
        "install_versioned() {",
        "    src=$1",
        "    target=$2",
        "    expected=$3",
        "    mkdir -p -- \"${target%/*}\"",
        "    if [ -e \"$target\" ] || [ -L \"$target\" ]; then",
        "        [ ! -L \"$target\" ] || { echo \"refusing symlink: $target\" >&2; return 2; }",
        "        actual=$(sha256sum \"$target\" | awk '{print $1}')",
        "        if [ \"$actual\" = \"$expected\" ]; then",
        "            echo \"unchanged $target\"",
        "            return 0",
        "        fi",
        "        echo \"refusing to overwrite immutable file: $target\" >&2",
        "        return 3",
        "    fi",
        "    tmp=\"$target.new.$$\"",
        "    install -m 0644 \"$src\" \"$tmp\"",
        "    actual=$(sha256sum \"$tmp\" | awk '{print $1}')",
        "    [ \"$actual\" = \"$expected\" ] || { rm -f -- \"$tmp\"; return 4; }",
        "    mv -f -- \"$tmp\" \"$target\"",
        "    echo \"installed $target\"",
        "}",
        "ensure_versioned() {",
        "    target=$1",
        "    expected=$2",
        "    [ -e \"$target\" ] || { echo \"missing immutable file: $target\" >&2; return 3; }",
        "    [ ! -L \"$target\" ] || { echo \"refusing symlink: $target\" >&2; return 2; }",
        "    actual=$(sha256sum \"$target\" | awk '{print $1}')",
        "    [ \"$actual\" = \"$expected\" ] || {",
        "        echo \"immutable file hash differs: $target\" >&2",
        "        return 4",
        "    }",
        "    echo \"verified $target\"",
        "}",
        "install_stable() {",
        "    src=$1",
        "    target=$2",
        "    expected=$3",
        "    mkdir -p -- \"${target%/*}\"",
        "    [ ! -L \"$target\" ] || { echo \"refusing symlink: $target\" >&2; return 2; }",
        "    tmp=\"$target.new.$$\"",
        "    install -m 0644 \"$src\" \"$tmp\"",
        "    actual=$(sha256sum \"$tmp\" | awk '{print $1}')",
        "    [ \"$actual\" = \"$expected\" ] || { rm -f -- \"$tmp\"; return 4; }",
        "    mv -f -- \"$tmp\" \"$target\"",
        "    echo \"installed $target\"",
        "}",
        "mkdir -p -- \"$backup\"",
        "for stable in agent-manifest.json agent-manifest.json.sig "
        "agent-manifest.json.ed25519.sig; do",
        "    target=\"$root/$stable\"",
        "    if [ -e \"$target\" ]; then",
        "        cp -p -- \"$target\" \"$backup/$stable\"",
        "        : > \"$backup/$stable.present\"",
        "    else",
        "        : > \"$backup/$stable.absent\"",
        "    fi",
        "done",
        "rollback_needed=1",
    ]

    for artifact, stage_name in zip(plan, stage_names, strict=True):
        target = shlex.quote(REMOTE_ROOT + "/" + artifact.relative_path)
        if artifact.local_path is None:
            lines.append(
                f"ensure_versioned {target} {shlex.quote(artifact.sha256)}")
        else:
            assert stage_name is not None
            function = "install_versioned" if artifact.immutable else "install_stable"
            lines.append(
                f"{function} \"$stage/{stage_name}\" {target} "
                f"{shlex.quote(artifact.sha256)}")
    lines.extend([
        "rollback_needed=0",
        "echo 'static release install committed'",
    ])
    return "\n".join(lines) + "\n"


def deploy_to_server(host: str, plan: list[Artifact]) -> None:
    stage = ssh_run(host, [
        "mktemp", "-d", REMOTE_STAGE_PREFIX + "XXXXXX",
    ]).strip()
    if not stage.startswith(REMOTE_STAGE_PREFIX) or "\n" in stage:
        raise RuntimeError(f"unexpected remote staging path: {stage!r}")
    print(f"remote staging: {stage}")

    try:
        with tempfile.TemporaryDirectory(prefix="acnh-static-publish.") as temp:
            local_stage = pathlib.Path(temp)
            stage_names: list[str | None] = []
            uploads: list[str] = []
            for index, artifact in enumerate(plan):
                if artifact.local_path is None:
                    stage_names.append(None)
                    continue
                name = f"{index:02d}"
                shutil.copyfile(artifact.local_path, local_stage / name)
                stage_names.append(name)
                uploads.append(str(local_stage / name))
            subprocess.run(
                ["scp", "-q", "--", *uploads, f"{host}:{stage}/"],
                check=True,
            )
            ssh_run(
                host,
                ["bash", "-s", "--", stage],
                input_text=remote_install_script(plan, stage_names),
            )
    finally:
        ssh_run(host, ["rm", "-rf", "--", stage])


def fetch_artifact(artifact: Artifact) -> tuple[bytes, object]:
    url = PUBLIC_ROOT + artifact.relative_path
    request = urllib.request.Request(
        url,
        headers={
            "Accept-Encoding": "identity",
            "User-Agent": "ACNH-Manager-static-release/1",
        },
    )
    with urllib.request.urlopen(request, timeout=30) as response:
        data = response.read(artifact.size + 1)
        if len(data) > artifact.size:
            raise ValueError(f"{url} is larger than expected")
        return data, response.headers


def verify_public_release(plan: list[Artifact]) -> None:
    print("public verification:")
    for artifact in plan:
        data, headers = fetch_artifact(artifact)
        if artifact.local_path is not None:
            if data != artifact.local_path.read_bytes():
                raise ValueError(f"public bytes differ: {artifact.relative_path}")
        else:
            if len(data) != artifact.size:
                raise ValueError(f"public size differs: {artifact.relative_path}")
            if hashlib.sha256(data).hexdigest() != artifact.sha256:
                raise ValueError(f"public hash differs: {artifact.relative_path}")
        if headers.get("Content-Length") != str(artifact.size):
            raise ValueError(
                f"public size header differs: {artifact.relative_path}")
        content_type = headers.get_content_type()
        if content_type != artifact.content_type:
            raise ValueError(
                f"public content type differs for {artifact.relative_path}: "
                f"{content_type}")
        cache = headers.get("Cache-Control", "")
        if artifact.immutable:
            if "max-age=31536000" not in cache or "immutable" not in cache:
                raise ValueError(
                    f"immutable cache header missing: {artifact.relative_path}")
        elif "max-age=60" not in cache or "must-revalidate" not in cache:
            raise ValueError(
                f"revalidation cache header missing: {artifact.relative_path}")
        print(f"  ok {artifact.relative_path}")

    nro = next(artifact for artifact in plan
               if artifact.relative_path.startswith("manager/"))
    request = urllib.request.Request(
        PUBLIC_ROOT + nro.relative_path,
        headers={
            "Accept-Encoding": "identity",
            "Range": "bytes=0-15",
            "User-Agent": "ACNH-Manager-static-release/1",
        },
    )
    with urllib.request.urlopen(request, timeout=30) as response:
        range_bytes = response.read(17)
        if response.status != 206 or len(range_bytes) != 16:
            raise ValueError("public Manager NRO does not support a 16-byte Range")

    try:
        urllib.request.urlopen(PUBLIC_ROOT, timeout=30)
    except urllib.error.HTTPError as error:
        if error.code not in (403, 404):
            raise
    else:
        raise ValueError("public release root unexpectedly allows directory access")
    print("  ok Range request and disabled directory listing")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default=DEFAULT_HOST,
                        help=f"SSH host for the static server (default: {DEFAULT_HOST})")
    parser.add_argument("--apply", action="store_true",
                        help="upload and verify instead of only printing the plan")
    parser.add_argument("--nro", type=pathlib.Path, default=None,
                        help="final Manager NRO to upload; omit for Agent-only publication "
                             "when the API already has the immutable Manager artifact")
    args = parser.parse_args(argv)

    try:
        verify_local_release(REPO_ROOT, args.nro)
        plan = build_release_plan(REPO_ROOT, args.nro)
        print_plan(plan)
        if not args.apply:
            print("\ndry run; pass --apply to publish")
            return 0
        deploy_to_server(args.host, plan)
        verify_public_release(plan)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    print("\nstatic release published successfully")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
