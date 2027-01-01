#!/usr/bin/env python3
"""Stage and publish the final Manager NRO as the repository's GitHub Release asset.

The Homebrew App Store update checker discovers stable GitHub Releases.  This tool deliberately
keeps attachment and publication as separate steps: --prepare creates or resumes a draft and
proves that it contains exactly the verified NRO; --publish makes that checked draft public.

Example:
    python3 tools/publish-github-release.py \
        --nro build/release/acnh-manager-2.5.1.nro \
        --notes-file packaging/release-notes/2.5.1.md \
        --prepare
    python3 tools/publish-github-release.py --publish
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import subprocess
import sys


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_REPOSITORY = "acnh-game/acnh-manager"
MANIFEST = REPO_ROOT / "packaging" / "static" / "agent-manifest.json"
VERSION_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+$")


class ReleaseError(RuntimeError):
    pass


def run(command: list[str], *, check: bool = True) -> subprocess.CompletedProcess[str]:
    result = subprocess.run(
        command,
        cwd=REPO_ROOT,
        text=True,
        capture_output=True,
        check=False,
    )
    if check and result.returncode != 0:
        detail = result.stderr.strip() or result.stdout.strip()
        raise ReleaseError(f"{' '.join(command)} failed ({result.returncode}): {detail}")
    return result


def app_version() -> str:
    for line in (REPO_ROOT / "Makefile").read_text(encoding="utf-8").splitlines():
        if line.startswith("APP_VERSION") and ":=" in line:
            return line.split(":=", 1)[1].strip()
    raise ReleaseError("APP_VERSION not found in Makefile")


def sha256_file(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def expected_asset(version: str) -> tuple[str, int, str]:
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    manager = manifest.get("manager")
    if not isinstance(manager, dict):
        raise ReleaseError("signed manifest has no Manager release object")
    if manager.get("version") != version:
        raise ReleaseError(
            f"signed manifest names {manager.get('version')!r}, expected {version!r}")
    size = manager.get("size")
    digest = manager.get("sha256")
    if not isinstance(size, int) or size <= 0:
        raise ReleaseError("signed manifest Manager size is not a positive integer")
    if (not isinstance(digest, str) or
            re.fullmatch(r"[0-9a-f]{64}", digest) is None):
        raise ReleaseError("signed manifest Manager SHA-256 is invalid")
    return f"acnh-manager-{version}.nro", size, digest


def validate_git_state(version: str) -> None:
    if VERSION_RE.fullmatch(version) is None:
        raise ReleaseError(f"unsupported release version: {version!r}")
    status = run(["git", "status", "--porcelain"]).stdout
    if status.strip():
        raise ReleaseError("working tree is not clean; publish only committed release records")
    branch = run(["git", "symbolic-ref", "--quiet", "--short", "HEAD"], check=False)
    if branch.returncode != 0 or branch.stdout.strip() != "main":
        raise ReleaseError("formal releases must be published from the main branch")
    head = run(["git", "rev-parse", "HEAD"]).stdout.strip()
    tag = f"v{version}"
    tagged = run(["git", "rev-parse", f"refs/tags/{tag}^{{commit}}"], check=False)
    if tagged.returncode != 0 or tagged.stdout.strip() != head:
        raise ReleaseError(f"tag {tag} must exist and point at HEAD")
    remote = run([
        "git", "ls-remote", "origin",
        "refs/heads/main",
        f"refs/tags/{tag}",
        f"refs/tags/{tag}^{{}}",
    ]).stdout
    refs: dict[str, set[str]] = {}
    for line in remote.splitlines():
        object_id, name = line.split("\t", 1)
        refs.setdefault(name, set()).add(object_id)
    if head not in refs.get("refs/heads/main", set()):
        raise ReleaseError("origin/main does not point at the release commit")
    tag_objects = refs.get(f"refs/tags/{tag}", set()) | refs.get(
        f"refs/tags/{tag}^{{}}", set())
    if head not in tag_objects:
        raise ReleaseError(f"remote tag {tag} does not point at the release commit")


def validate_local(version: str, nro: pathlib.Path) -> tuple[str, int, str]:
    validate_git_state(version)
    asset_name, expected_size, expected_digest = expected_asset(version)
    if not nro.is_file():
        raise ReleaseError(f"final NRO does not exist: {nro}")
    size = nro.stat().st_size
    digest = sha256_file(nro)
    if size != expected_size or digest != expected_digest:
        raise ReleaseError(
            f"NRO does not match the signed manifest: size={size}/{expected_size} "
            f"sha256={digest}/{expected_digest}")
    verified = run([
        sys.executable,
        str(REPO_ROOT / "tools" / "verify-release.py"),
        "--nro", str(nro),
        "--require-release-build",
    ], check=False)
    if verified.returncode != 0:
        output_lines = verified.stdout.strip().splitlines()
        detail = verified.stderr.strip() or (
            output_lines[-1] if output_lines else f"exit {verified.returncode}")
        raise ReleaseError(f"final NRO failed release verification: {detail}")
    return asset_name, size, digest


def view_release(repository: str, tag: str) -> dict | None:
    result = run([
        "gh", "release", "view", tag,
        "--repo", repository,
        "--json", "tagName,isDraft,isPrerelease,assets,url",
    ], check=False)
    if result.returncode != 0:
        detail = (result.stderr + "\n" + result.stdout).lower()
        if "release not found" in detail or "not found" in detail:
            return None
        raise ReleaseError(
            f"cannot inspect GitHub Release {tag}: "
            f"{result.stderr.strip() or result.stdout.strip()}")
    return json.loads(result.stdout)


def verify_state(release: dict, *, tag: str, draft: bool, asset_name: str,
                 size: int, digest: str) -> None:
    if release.get("tagName") != tag:
        raise ReleaseError("GitHub Release returned an unexpected tag")
    if release.get("isDraft") is not draft:
        state = "draft" if draft else "published"
        raise ReleaseError(f"GitHub Release is not in the required {state} state")
    if release.get("isPrerelease"):
        raise ReleaseError("GitHub Release must not be a prerelease")
    assets = release.get("assets")
    if not isinstance(assets, list) or len(assets) != 1:
        raise ReleaseError(
            f"GitHub Release must contain exactly one asset, found {len(assets or [])}")
    asset = assets[0]
    if asset.get("name") != asset_name:
        raise ReleaseError(f"unexpected GitHub Release asset: {asset.get('name')!r}")
    if asset.get("size") != size:
        raise ReleaseError(
            f"GitHub Release asset size differs: {asset.get('size')} != {size}")
    if asset.get("digest") != f"sha256:{digest}":
        raise ReleaseError(
            f"GitHub Release asset digest differs: {asset.get('digest')} != sha256:{digest}")
    if asset.get("state") not in (None, "uploaded"):
        raise ReleaseError(f"GitHub Release asset is not uploaded: {asset.get('state')}")


def prepare(repository: str, version: str, nro: pathlib.Path,
            notes_file: pathlib.Path) -> None:
    tag = f"v{version}"
    asset_name, size, digest = validate_local(version, nro)
    if not notes_file.is_file():
        raise ReleaseError(f"release notes do not exist: {notes_file}")
    current = view_release(repository, tag)
    if current is not None:
        if not current.get("isDraft"):
            verify_state(current, tag=tag, draft=False,
                         asset_name=asset_name, size=size, digest=digest)
            print(f"{tag} is already published with the verified asset")
            return
        if not current.get("assets"):
            run([
                "gh", "release", "upload", tag, str(nro),
                "--repo", repository,
            ])
        current = view_release(repository, tag)
        assert current is not None
        verify_state(current, tag=tag, draft=True,
                     asset_name=asset_name, size=size, digest=digest)
        print(f"verified draft: {current['url']}")
        return

    run([
        "gh", "release", "create", tag, str(nro),
        "--repo", repository,
        "--draft",
        "--verify-tag",
        "--latest=false",
        "--title", f"ACNH-Manager {version}",
        "--notes-file", str(notes_file),
    ])
    current = view_release(repository, tag)
    if current is None:
        raise ReleaseError(f"GitHub did not return the prepared draft {tag}")
    verify_state(current, tag=tag, draft=True,
                 asset_name=asset_name, size=size, digest=digest)
    print(f"prepared draft: {current['url']}")
    print("review the draft, then run this tool with --publish")


def publish(repository: str, version: str) -> None:
    tag = f"v{version}"
    validate_git_state(version)
    asset_name, size, digest = expected_asset(version)
    current = view_release(repository, tag)
    if current is None:
        raise ReleaseError(f"GitHub Release draft does not exist: {tag}")
    verify_state(current, tag=tag, draft=current.get("isDraft") is True,
                 asset_name=asset_name, size=size, digest=digest)
    if not current.get("isDraft"):
        print(f"{tag} is already published with the verified asset")
        return
    run([
        "gh", "release", "edit", tag,
        "--repo", repository,
        "--draft=false",
        "--prerelease=false",
        "--latest",
    ])
    current = view_release(repository, tag)
    assert current is not None
    verify_state(current, tag=tag, draft=False,
                 asset_name=asset_name, size=size, digest=digest)
    print(f"published stable release: {current['url']}")
    print("the Homebrew App Store update checker polls published stable Releases periodically")


def main(argv: list[str] | None = None) -> int:
    version = app_version()
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--version", default=version,
                        help=f"Manager version (default: APP_VERSION {version})")
    parser.add_argument("--nro", type=pathlib.Path,
                        default=REPO_ROOT / "build" / "release" /
                        f"acnh-manager-{version}.nro")
    parser.add_argument("--notes-file", type=pathlib.Path)
    parser.add_argument("--repo", default=DEFAULT_REPOSITORY)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--prepare", action="store_true",
                       help="create or resume a draft and verify its sole asset")
    modes.add_argument("--publish", action="store_true",
                       help="publish an already verified draft as the latest stable Release")
    args = parser.parse_args(argv)

    try:
        if args.publish:
            publish(args.repo, args.version)
        elif args.prepare:
            if args.notes_file is None:
                raise ReleaseError("--prepare requires --notes-file")
            prepare(args.repo, args.version, args.nro, args.notes_file)
        else:
            asset_name, size, digest = validate_local(args.version, args.nro)
            print(f"local release plan: {asset_name} size={size} sha256={digest}")
            print("dry run; use --prepare to create a draft or --publish for a verified draft")
    except (OSError, ValueError, json.JSONDecodeError, ReleaseError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
