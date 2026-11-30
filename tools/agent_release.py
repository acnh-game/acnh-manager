#!/usr/bin/env python3
"""Validate the authenticity and install integrity of an acnh-agent release.

Manager deliberately does not treat Agent versions, protocol versions, build flags
or feature bits as compatibility gates. A correctly signed future Agent remains
installable without requiring a new Manager. The checks here are limited to the
trust boundary and safe installation:

  * the release manifest verifies with Manager's pinned Ed25519 key;
  * the exact version sidecar and NSO match hashes in that signed manifest;
  * the signed manifest says the package supports the target game build;
  * files are copied byte-for-byte from the verified inputs.
"""

from __future__ import annotations

import base64
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import tempfile


RELEASE_DOMAIN = b"ACNH-AGENT-RELEASE-v1\0"
ED25519_SPKI_PREFIX = bytes.fromhex("302a300506032b6570032100")
ED25519_PUBLIC_KEY_SIZE = 32
ED25519_SIGNATURE_SIZE = 64
RELEASE_EVIDENCE_FIELDS = (
    "agentReleaseTag",
    "agentReleaseManifestSha256",
    "agentReleaseSignatureSha256",
    "agentReleaseKeyId",
)


class ReleaseEvidenceError(ValueError):
    """The supplied artifacts do not form a trustworthy Agent release."""


def sha256_of(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def load_json(path: pathlib.Path) -> dict:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise ReleaseEvidenceError(f"cannot read {path}: {error}") from error
    if not isinstance(value, dict):
        raise ReleaseEvidenceError(f"{path} must contain a JSON object")
    return value


def public_key_id(public_key: bytes) -> str:
    if len(public_key) != ED25519_PUBLIC_KEY_SIZE:
        raise ReleaseEvidenceError(
            "the release public key must contain exactly 32 raw Ed25519 bytes")
    return hashlib.sha256(public_key).hexdigest()[:16]


def _load_signature(path: pathlib.Path) -> tuple[dict, bytes]:
    envelope = load_json(path)
    if envelope.get("algorithm") != "Ed25519":
        raise ReleaseEvidenceError("signature algorithm must be Ed25519")
    if envelope.get("domain") != RELEASE_DOMAIN.rstrip(b"\0").decode("ascii"):
        raise ReleaseEvidenceError("signature domain is not ACNH-AGENT-RELEASE-v1")
    encoded = envelope.get("signature")
    if not isinstance(encoded, str):
        raise ReleaseEvidenceError("signature envelope has no base64url signature")
    try:
        signature = base64.urlsafe_b64decode(encoded + "=" * (-len(encoded) % 4))
    except (ValueError, TypeError) as error:
        raise ReleaseEvidenceError(f"signature is not valid base64url: {error}") from error
    if len(signature) != ED25519_SIGNATURE_SIZE:
        raise ReleaseEvidenceError("detached Ed25519 signature must be exactly 64 bytes")
    return envelope, signature


def verify_manifest_signature(manifest: pathlib.Path, signature: pathlib.Path,
                              public_key: bytes) -> str:
    key_id = public_key_id(public_key)
    envelope, detached = _load_signature(signature)
    if envelope.get("keyId") != key_id:
        raise ReleaseEvidenceError("signature keyId does not match the pinned public key")
    openssl = shutil.which("openssl")
    if openssl is None:
        raise ReleaseEvidenceError("openssl is unavailable")
    try:
        manifest_bytes = manifest.read_bytes()
    except OSError as error:
        raise ReleaseEvidenceError(f"cannot read {manifest}: {error}") from error
    with tempfile.TemporaryDirectory(prefix="acnh-agent-release-") as temporary_dir:
        root = pathlib.Path(temporary_dir)
        signing_input = root / "release.input"
        public_der = root / "release-public.der"
        signature_file = root / "release.sig"
        signing_input.write_bytes(RELEASE_DOMAIN + manifest_bytes)
        public_der.write_bytes(ED25519_SPKI_PREFIX + public_key)
        signature_file.write_bytes(detached)
        result = subprocess.run(
            [
                openssl, "pkeyutl", "-verify", "-pubin", "-keyform", "DER",
                "-inkey", str(public_der), "-rawin", "-in", str(signing_input),
                "-sigfile", str(signature_file),
            ],
            capture_output=True,
        )
    if result.returncode != 0:
        detail = (result.stdout + result.stderr).decode("utf-8", "replace").strip()
        raise ReleaseEvidenceError(
            "Agent release signature does not verify"
            + (f": {detail}" if detail else ""))
    return key_id


def _require_hash(release: dict, field: str, actual: str) -> str:
    expected = release.get(field)
    if not isinstance(expected, str) or re.fullmatch(r"[0-9a-f]{64}", expected) is None:
        raise ReleaseEvidenceError(f"release.json {field} is invalid")
    if expected != actual:
        raise ReleaseEvidenceError(
            f"release.json {field} does not match the supplied artifact")
    return expected


def validate_release_evidence(
        release: dict, version_path: pathlib.Path, nso_path: pathlib.Path,
        manifest_path: pathlib.Path, signature_path: pathlib.Path,
        public_key: bytes, title_id: str, build_id: str) -> dict:
    """Verify only authenticity, payload integrity and target-game coverage."""
    if release.get("schema") != 1:
        raise ReleaseEvidenceError("release.json schema must be 1")
    agent_version = release.get("agentVersion")
    if not isinstance(agent_version, str) or not agent_version.strip():
        raise ReleaseEvidenceError("release.json agentVersion is missing")
    commit = release.get("commit", "")
    if not isinstance(commit, str):
        raise ReleaseEvidenceError("release.json commit must be a string")

    key_id = public_key_id(public_key)
    if release.get("releaseKeyId") != key_id:
        raise ReleaseEvidenceError(
            "release.json releaseKeyId does not match the Manager's pinned public key")
    verify_manifest_signature(manifest_path, signature_path, public_key)

    nso_sha256 = _require_hash(release, "nsoSha256", sha256_of(nso_path))
    version_sha256 = _require_hash(release, "versionSha256", sha256_of(version_path))

    games = release.get("supportedGames")
    if not isinstance(games, list) or not games:
        raise ReleaseEvidenceError("release.json supportedGames is empty")
    if not any(
            isinstance(game, dict)
            and str(game.get("titleId", "")).upper() == title_id.upper()
            and str(game.get("buildId", "")).upper() == build_id.upper()
            for game in games):
        raise ReleaseEvidenceError(
            "release.json does not support the requested title/build")

    return {
        "agentVersion": agent_version,
        "commit": commit,
        "tag": release.get("tag", "") if isinstance(release.get("tag", ""), str) else "",
        "manifestSha256": sha256_of(manifest_path),
        "signatureSha256": sha256_of(signature_path),
        "versionSha256": version_sha256,
        "keyId": key_id,
        "nsoSha256": nso_sha256,
    }


def validate_lock_evidence(
        lock: dict, version_path: pathlib.Path, nso_path: pathlib.Path,
        manifest_path: pathlib.Path | None, release: dict | None,
        signature_path: pathlib.Path | None, public_key: bytes,
        title_id: str, build_id: str) -> dict | None:
    """Validate a current lock, while accepting evidence-free legacy locks."""
    has_evidence = any(field in lock for field in RELEASE_EVIDENCE_FIELDS)
    if not has_evidence:
        return None
    if manifest_path is None or release is None or signature_path is None:
        raise ReleaseEvidenceError("current Agent release evidence is missing")
    identity = validate_release_evidence(
        release, version_path, nso_path, manifest_path, signature_path,
        public_key, title_id, build_id)
    expected_lock_fields = {
        "agentVersion": identity["agentVersion"],
        "commit": identity["commit"],
        "agentReleaseTag": identity["tag"],
        "agentReleaseManifestSha256": identity["manifestSha256"],
        "agentReleaseSignatureSha256": identity["signatureSha256"],
        "agentReleaseKeyId": identity["keyId"],
        "nsoSha256": identity["nsoSha256"],
    }
    for field, expected in expected_lock_fields.items():
        if lock.get(field) != expected:
            raise ReleaseEvidenceError(f"lock {field} differs from signed release evidence")
    return identity
