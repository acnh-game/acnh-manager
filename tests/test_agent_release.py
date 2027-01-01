import base64
import contextlib
import importlib.util
import io
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

import agent_release


REPO = pathlib.Path(__file__).parents[1]
IMPORTER_PATH = REPO / "tools" / "import-agent-release.py"
TITLE_ID = "01006F8002326000"
BUILD_ID = "FF1D1C05670DB6021C85B624A710B963"
PROFILE = "v3_0_3"


class AgentReleaseTests(unittest.TestCase):
    def _importer(self, name: str):
        spec = importlib.util.spec_from_file_location(name, IMPORTER_PATH)
        module = importlib.util.module_from_spec(spec)
        sys.modules[name] = module
        assert spec.loader is not None
        spec.loader.exec_module(module)
        return module

    def _keypair(self, root: pathlib.Path) -> tuple[pathlib.Path, bytes]:
        private_key = root / "agent-release.pem"
        subprocess.run(
            ["openssl", "genpkey", "-algorithm", "Ed25519", "-out", str(private_key)],
            check=True, capture_output=True)
        private_key.chmod(0o600)
        der = subprocess.run(
            ["openssl", "pkey", "-in", str(private_key), "-pubout", "-outform", "DER"],
            check=True, capture_output=True).stdout
        self.assertTrue(der.startswith(agent_release.ED25519_SPKI_PREFIX))
        return private_key, der[len(agent_release.ED25519_SPKI_PREFIX):]

    def _fixture(self, root: pathlib.Path, *,
                 agent_version: str = "1.16.0",
                 build_flags: int = 999) -> dict:
        private_key, public_key = self._keypair(root)
        nso = root / "subsdk9"
        nso.write_bytes(b"test-nso")
        version = {
            "agentVersion": agent_version,
            "protocolVersion": 99,
            "abiVersion": 77,
            "commit": "a" * 12,
            "dirty": True,
            "buildFlags": build_flags,
            "buildChannel": "future-channel",
            "sha256": agent_release.sha256_of(nso),
        }
        version_path = root / "version.json"
        version_path.write_text(json.dumps(version), encoding="utf-8")
        release = {
            "schema": 1,
            "tag": f"release-{agent_version}",
            "commit": version["commit"],
            "agentVersion": agent_version,
            "nsoSha256": version["sha256"],
            "versionSha256": agent_release.sha256_of(version_path),
            "supportedGames": [{
                "profile": PROFILE,
                "titleId": TITLE_ID,
                "buildId": BUILD_ID,
            }],
            "releaseKeyId": agent_release.public_key_id(public_key),
        }
        manifest = root / "release.json"
        manifest.write_text(json.dumps(release, indent=2, sort_keys=True) + "\n",
                            encoding="utf-8")
        signing_input = root / "release.input"
        signing_input.write_bytes(agent_release.RELEASE_DOMAIN + manifest.read_bytes())
        detached = subprocess.run(
            [
                "openssl", "pkeyutl", "-sign", "-rawin",
                "-inkey", str(private_key), "-in", str(signing_input),
            ],
            check=True, capture_output=True).stdout
        signature = root / "release.json.sig"
        signature.write_text(json.dumps({
            "algorithm": "Ed25519",
            "domain": "ACNH-AGENT-RELEASE-v1",
            "keyId": release["releaseKeyId"],
            "signature": base64.urlsafe_b64encode(
                detached).rstrip(b"=").decode("ascii"),
        }, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        return {
            "root": root,
            "nso": nso,
            "version": version,
            "version_path": version_path,
            "release": release,
            "manifest": manifest,
            "signature": signature,
            "public_key": public_key,
        }

    def _validate(self, fixture: dict, build_id: str = BUILD_ID):
        return agent_release.validate_release_evidence(
            fixture["release"], fixture["version_path"], fixture["nso"],
            fixture["manifest"], fixture["signature"], fixture["public_key"],
            TITLE_ID, build_id)

    def test_accepts_future_version_and_feature_set(self):
        with tempfile.TemporaryDirectory() as temporary_dir:
            fixture = self._fixture(pathlib.Path(temporary_dir))
            identity = self._validate(fixture)
            self.assertEqual(identity["agentVersion"], "1.16.0")
            self.assertEqual(identity["nsoSha256"], fixture["version"]["sha256"])

    def test_current_lock_verifies(self):
        with tempfile.TemporaryDirectory() as temporary_dir:
            fixture = self._fixture(pathlib.Path(temporary_dir))
            identity = self._validate(fixture)
            lock = {
                "agentVersion": identity["agentVersion"],
                "commit": identity["commit"],
                "agentReleaseTag": identity["tag"],
                "agentReleaseManifestSha256": identity["manifestSha256"],
                "agentReleaseSignatureSha256": identity["signatureSha256"],
                "agentVersionSha256": identity["versionSha256"],
                "agentReleaseKeyId": identity["keyId"],
                "nsoSha256": identity["nsoSha256"],
            }
            self.assertEqual(
                agent_release.validate_lock_evidence(
                    lock, fixture["version_path"], fixture["nso"],
                    fixture["manifest"], fixture["release"], fixture["signature"],
                    fixture["public_key"], TITLE_ID, BUILD_ID),
                identity)

    def test_legacy_lock_remains_supported(self):
        with tempfile.TemporaryDirectory() as temporary_dir:
            root = pathlib.Path(temporary_dir)
            version_path = root / "version.json"
            version_path.write_text("{}\n", encoding="utf-8")
            nso = root / "subsdk9"
            nso.write_bytes(b"legacy")
            lock = {"agentVersion": "0.11.0", "commit": "8fe1c2669d88"}
            self.assertIsNone(agent_release.validate_lock_evidence(
                lock, version_path, nso, None, None, None,
                b"x" * 32, TITLE_ID, BUILD_ID))

    def test_tampered_signed_manifest_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary_dir:
            fixture = self._fixture(pathlib.Path(temporary_dir))
            fixture["manifest"].write_bytes(fixture["manifest"].read_bytes() + b"\n")
            with self.assertRaisesRegex(
                    agent_release.ReleaseEvidenceError, "signature does not verify"):
                self._validate(fixture)

    def test_tampered_nso_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary_dir:
            fixture = self._fixture(pathlib.Path(temporary_dir))
            fixture["nso"].write_bytes(b"tampered")
            with self.assertRaisesRegex(
                    agent_release.ReleaseEvidenceError, "nsoSha256"):
                self._validate(fixture)

    def test_public_agent_archive_is_append_only(self):
        importer = self._importer("manager_import_agent_archive_test")
        with tempfile.TemporaryDirectory() as temporary_dir:
            root = pathlib.Path(temporary_dir)
            sources = root / "sources"
            sources.mkdir()
            names = ("subsdk9", "main.npdm", "acnh-agent.version",
                     "release.json", "release.json.sig")
            source_paths = {}
            for name in names:
                path = sources / name
                path.write_bytes(("old-" + name).encode())
                source_paths[name] = path
            record = root / "record"
            record.mkdir()
            (record / "manifest.json").write_text("{}\n", encoding="utf-8")
            for name in names:
                (record / name).write_bytes(source_paths[name].read_bytes())

            self.assertIsNone(importer.archive_agent_record(record, source_paths))
            source_paths["subsdk9"].write_bytes(b"different")
            error = importer.archive_agent_record(record, source_paths)
            self.assertIn("release records are immutable", error)
            self.assertEqual((record / "subsdk9").read_bytes(), b"old-subsdk9")

    def test_wrong_game_build_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary_dir:
            fixture = self._fixture(pathlib.Path(temporary_dir))
            with self.assertRaisesRegex(
                    agent_release.ReleaseEvidenceError, "does not support"):
                self._validate(fixture, "0" * 32)

    def test_importer_accepts_signed_future_release(self):
        with tempfile.TemporaryDirectory() as temporary_dir:
            root = pathlib.Path(temporary_dir)
            data_dir = root / "data"
            data_dir.mkdir()
            (data_dir / "agent_pubkey.bin").write_bytes(b"legacy-test-key")
            fixture = self._fixture(root)
            (data_dir / "agent_ed25519_pubkey.bin").write_bytes(fixture["public_key"])
            npdm = root / "main.npdm"
            npdm.write_bytes(b"test-npdm")
            profiles = root / "profiles.json"
            profiles.write_text(json.dumps({"profiles": [{
                "id": PROFILE,
                "titleIdText": TITLE_ID,
                "buildId": BUILD_ID,
            }]}), encoding="utf-8")

            spec = importlib.util.spec_from_file_location(
                "manager_import_agent_release", IMPORTER_PATH)
            importer = importlib.util.module_from_spec(spec)
            sys.modules[spec.name] = importer
            assert spec.loader is not None
            spec.loader.exec_module(importer)
            original_repo_root = importer.REPO_ROOT
            importer.REPO_ROOT = root
            try:
                output = io.StringIO()
                with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
                    result = importer.main([
                        "--nso", str(fixture["nso"]),
                        "--npdm", str(npdm),
                        "--version-json", str(fixture["version_path"]),
                        "--release-json", str(fixture["manifest"]),
                        "--release-signature", str(fixture["signature"]),
                        "--profiles", str(profiles),
                        "--dry-run",
                    ])
            finally:
                importer.REPO_ROOT = original_repo_root
            self.assertEqual(result, 0, output.getvalue())
            self.assertIn('"agentReleaseTag": "release-1.16.0"', output.getvalue())

    def test_remote_only_import_leaves_manager_payload_unchanged(self):
        with tempfile.TemporaryDirectory() as temporary_dir:
            root = pathlib.Path(temporary_dir)
            data_dir = root / "data"
            data_dir.mkdir()
            (data_dir / "agent_pubkey.bin").write_bytes(b"legacy-test-key")
            (data_dir / "subsdk9.bin").write_bytes(b"embedded-old-nso")
            (data_dir / "manifest.bin").write_text("embedded-old-manifest\n")
            fixture = self._fixture(root)
            (data_dir / "agent_ed25519_pubkey.bin").write_bytes(fixture["public_key"])
            npdm = root / "main.npdm"
            npdm.write_bytes(b"test-npdm")
            profiles = root / "profiles.json"
            profiles.write_text(json.dumps({"profiles": [{
                "id": PROFILE,
                "titleIdText": TITLE_ID,
                "buildId": BUILD_ID,
            }]}), encoding="utf-8")
            manager = {
                "version": "2.4.2",
                "url": "https://api.lextuo.com/acnh/releases/manager/"
                       "acnh-manager-2.4.2.nro",
                "size": 123,
                "sha256": "a" * 64,
                "changelog": "",
            }
            latest = root / "packaging" / "static" / "agent-manifest.json"
            latest.parent.mkdir(parents=True)
            latest.write_text(json.dumps({
                "schema": 1,
                "agent": {"version": "1.15.1", "commit": "ca9e7ba7e9ae"},
                "manager": manager,
            }), encoding="utf-8")

            spec = importlib.util.spec_from_file_location(
                "manager_import_agent_release_remote", IMPORTER_PATH)
            importer = importlib.util.module_from_spec(spec)
            sys.modules[spec.name] = importer
            assert spec.loader is not None
            spec.loader.exec_module(importer)
            original_repo_root = importer.REPO_ROOT
            importer.REPO_ROOT = root
            try:
                output = io.StringIO()
                with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
                    result = importer.main([
                        "--nso", str(fixture["nso"]),
                        "--npdm", str(npdm),
                        "--version-json", str(fixture["version_path"]),
                        "--release-json", str(fixture["manifest"]),
                        "--release-signature", str(fixture["signature"]),
                        "--profiles", str(profiles),
                        "--remote-only",
                    ])
            finally:
                importer.REPO_ROOT = original_repo_root
            self.assertEqual(result, 0, output.getvalue())
            self.assertFalse((root / "packaging" / "agent-lock.json").exists())
            self.assertEqual((data_dir / "subsdk9.bin").read_bytes(),
                             b"embedded-old-nso")
            self.assertEqual((data_dir / "manifest.bin").read_text(),
                             "embedded-old-manifest\n")
            served = json.loads(latest.read_text())
            self.assertEqual(served["agent"]["version"], "1.16.0")
            self.assertEqual(served["agent"]["dirty"], False)
            self.assertEqual(served["agent"]["buildFlags"], 2)
            self.assertEqual(served["manager"], manager)
            record = root / "packaging" / "agent" / "1.16.0"
            record_manifest = json.loads((record / "manifest.json").read_text())
            self.assertNotIn("manager", record_manifest)
            self.assertNotIn("dirty", record_manifest["agent"])
            self.assertTrue((record / "release.json.sig").is_file())


if __name__ == "__main__":
    unittest.main()
