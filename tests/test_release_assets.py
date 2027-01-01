import contextlib
import importlib.util
import io
import json
import pathlib
import subprocess
import tempfile
import unittest

from release_paths import (
    MANIFEST_URL,
    agent_base_url,
    nro_name,
    nro_url,
    store_nro_url,
)


REPO = pathlib.Path(__file__).parents[1]


def load_tool(name: str, filename: str):
    spec = importlib.util.spec_from_file_location(name, REPO / "tools" / filename)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class ReleaseAssetTests(unittest.TestCase):
    def test_public_paths_use_api_and_immutable_versions(self):
        self.assertEqual(
            MANIFEST_URL,
            "https://api.lextuo.com/acnh/releases/agent-manifest.json",
        )
        self.assertEqual(
            nro_url("2.4.6"),
            "https://api.lextuo.com/acnh/releases/manager/acnh-manager-2.4.6.nro",
        )
        self.assertEqual(
            agent_base_url("1.15.8"),
            "https://api.lextuo.com/acnh/releases/agent/1.15.8/",
        )
        self.assertEqual(
            store_nro_url("2.4.6"),
            "https://github.com/acnh-game/acnh-manager/releases/download/"
            "v2.4.6/acnh-manager-2.4.6.nro",
        )

    def test_served_manifest_preserves_manager_and_legacy_view(self):
        tool = load_tool("manager_served_manifest", "served_manifest.py")
        canonical = {
            "schema": 1,
            "agent": {"version": "1.15.2", "commit": "527398be5d6a"},
            "games": [{"titleId": "01006F8002326000"}],
        }
        manager = {"version": "2.4.2", "url": "https://example.invalid/2.4.2.nro"}
        served = tool.build_served_manifest(canonical, manager)
        self.assertEqual(served["manager"], manager)
        self.assertEqual(served["agent"]["dirty"], False)
        self.assertEqual(served["agent"]["buildFlags"], 2)
        self.assertNotIn("dirty", canonical["agent"])
        normalized, overlay, ok = tool.strip_legacy_agent_compat(
            served["agent"], canonical["agent"])
        self.assertTrue(ok)
        self.assertEqual(normalized, canonical["agent"])
        self.assertEqual(overlay, {"dirty": False, "buildFlags": 2})

    def test_legacy_agent_compatibility_overlay_is_strict(self):
        tool = load_tool("manager_verify_release", "verify-release.py")
        canonical = {"version": "1.15.1", "commit": "ca9e7ba7e9ae"}
        served = {
            **canonical,
            "dirty": False,
            "buildFlags": 2,
        }
        normalized, overlay, ok = tool.strip_legacy_agent_compat(served, canonical)
        self.assertTrue(ok)
        self.assertEqual(normalized, canonical)
        self.assertEqual(overlay, {"dirty": False, "buildFlags": 2})

        invalid_overlays = (
            {"dirty": False},
            {"buildFlags": 2},
            {"dirty": True, "buildFlags": 2},
            {"dirty": False, "buildFlags": 262},
            {"dirty": 0, "buildFlags": 2},
            {"dirty": False, "buildFlags": 2.0},
            {"dirty": False, "buildFlags": "2"},
        )
        for extra in invalid_overlays:
            with self.subTest(extra=extra):
                candidate = {**canonical, **extra}
                normalized, overlay, ok = tool.strip_legacy_agent_compat(candidate, canonical)
                self.assertFalse(ok)
                self.assertEqual(normalized, candidate)
                self.assertEqual(
                    overlay,
                    {key: value for key, value in extra.items()
                     if key in tool.LEGACY_AGENT_COMPAT},
                )

        other_differences = (
            {"dirty": False, "buildFlags": 2, "unexpected": True},
            {"version": "1.15.0", "dirty": False, "buildFlags": 2},
        )
        for extra in other_differences:
            with self.subTest(other_difference=extra):
                candidate = {**canonical, **extra}
                normalized, _, ok = tool.strip_legacy_agent_compat(candidate, canonical)
                self.assertTrue(ok)
                self.assertNotEqual(normalized, canonical)

    def test_store_pkgbuild_uses_versioned_nro_url(self):
        tool = load_tool("manager_make_store", "make-store-package.py")
        with tempfile.TemporaryDirectory() as temporary_dir:
            root = pathlib.Path(temporary_dir)
            nro = root / "acnh-manager.nro"
            nro.write_bytes(b"test-nro")
            output = root / "store"
            with contextlib.redirect_stdout(io.StringIO()):
                result = tool.main([
                    "--nro", str(nro),
                    "--out", str(output),
                    "--version", "2.4.0",
                ])
            self.assertEqual(result, 0)
            pkgbuild = json.loads(
                (output / "packages" / "acnh-manager" / "pkgbuild.json").read_text())
            update = next(asset for asset in pkgbuild["assets"]
                          if asset["type"] == "update")
            self.assertEqual(update["url"], store_nro_url("2.4.0"))
            self.assertTrue(update["url"].endswith("/" + nro_name("2.4.0")))
            self.assertEqual(
                pkgbuild["info"]["url"],
                "https://github.com/acnh-game/acnh-manager",
            )
            self.assertEqual(
                pkgbuild["info"]["binary"], "/switch/ACNH-Manager/acnh-manager.nro")

    def test_manager_manifest_defaults_to_versioned_nro_url(self):
        tool = load_tool("manager_update_manifest", "update-manager-manifest.py")
        with tempfile.TemporaryDirectory() as temporary_dir:
            root = pathlib.Path(temporary_dir)
            nro = root / "acnh-manager.nro"
            nro.write_bytes(b"test-nro")
            manifest = root / "agent-manifest.json"
            manifest.write_text("{}\n", encoding="utf-8")
            with contextlib.redirect_stdout(io.StringIO()):
                result = tool.main([
                    "--manifest", str(manifest),
                    "--nro", str(nro),
                    "--version", "2.4.0",
                ])
            self.assertEqual(result, 0)
            value = json.loads(manifest.read_text())
            self.assertEqual(value["manager"]["url"], nro_url("2.4.0"))

    def test_release_distribution_checks_do_not_depend_on_guide(self):
        checker = (REPO / "tools" / "check-distribution.py").read_text(
            encoding="utf-8")
        release = (REPO / "tools" / "release.sh").read_text(encoding="utf-8")
        self.assertNotIn("acnh-chat-code/guide", checker)
        self.assertNotIn("sh1 guide", checker)
        self.assertNotIn("deploying the guide", release)
        self.assertNotIn("gitee", checker.lower())
        self.assertNotIn("gitee", release.lower())

    def test_no_manager_nro_binary_is_tracked(self):
        self.assertEqual(list((REPO / "packaging").rglob("*.nro")), [])

    def test_agent_release_archive_keeps_payloads_and_evidence(self):
        lock = json.loads(
            (REPO / "packaging" / "agent-lock.json").read_text(encoding="utf-8"))
        record = REPO / "packaging" / "agent" / lock["agentVersion"]
        for name in (
            "subsdk9",
            "main.npdm",
            "acnh-agent.version",
            "manifest.json",
            "release.json",
            "release.json.sig",
        ):
            with self.subTest(name=name):
                self.assertTrue((record / name).is_file())

    def test_github_release_publisher_requires_one_exact_asset(self):
        tool = load_tool("manager_publish_github_release",
                         "publish-github-release.py")
        digest = "a" * 64
        release = {
            "tagName": "v2.5.1",
            "isDraft": True,
            "isPrerelease": False,
            "assets": [{
                "name": "acnh-manager-2.5.1.nro",
                "size": 3,
                "digest": "sha256:" + digest,
                "state": "uploaded",
            }],
        }
        tool.verify_state(
            release, tag="v2.5.1", draft=True,
            asset_name="acnh-manager-2.5.1.nro",
            size=3, digest=digest)
        release["assets"].append({"name": "extra.sha256"})
        with self.assertRaises(tool.ReleaseError):
            tool.verify_state(
                release, tag="v2.5.1", draft=True,
                asset_name="acnh-manager-2.5.1.nro",
                size=3, digest=digest)

    def test_manager_build_stamp_records_release_mode_and_source_hash(self):
        tool = load_tool("manager_verify_release_stamp", "verify-release.py")
        clean = (
            b"2027-01-01T00:00:00Z+abcdef123456+src:0123abcd+release")
        dirty = (
            b"2027-01-01T00:00:00Z+abcdef123456-dirty+src:0123abcd+release")
        dev = (
            b"2027-01-01T00:00:00Z+abcdef123456+src:0123abcd+devaids")
        clean_stamp = tool.STAMP_RE.search(clean)
        dirty_stamp = tool.STAMP_RE.search(dirty)
        dev_stamp = tool.STAMP_RE.search(dev)
        self.assertIsNotNone(clean_stamp)
        self.assertEqual(clean_stamp.group(1), b"0123abcd")
        self.assertTrue(clean_stamp.group(0).endswith(b"+release"))
        self.assertIn(b"-dirty", dirty_stamp.group(0))
        self.assertTrue(dev_stamp.group(0).endswith(b"+devaids"))

    def test_github_release_requires_main_and_remote_tag_at_head(self):
        tool = load_tool("manager_publish_git_gate", "publish-github-release.py")
        head = "a" * 40
        remote_tag = head

        def fake_run(command, *, check=True):
            if command[:2] == ["git", "status"]:
                stdout = ""
            elif command[:3] == ["git", "symbolic-ref", "--quiet"]:
                stdout = "main\n"
            elif command[:2] == ["git", "rev-parse"] and command[2] == "HEAD":
                stdout = head + "\n"
            elif command[:2] == ["git", "rev-parse"]:
                stdout = head + "\n"
            elif command[:2] == ["git", "ls-remote"]:
                stdout = (
                    f"{head}\trefs/heads/main\n"
                    f"{remote_tag}\trefs/tags/v2.5.1\n"
                )
            else:
                raise AssertionError(command)
            return subprocess.CompletedProcess(command, 0, stdout=stdout, stderr="")

        original = tool.run
        tool.run = fake_run
        try:
            tool.validate_git_state("2.5.1")
            remote_tag = "b" * 40
            with self.assertRaisesRegex(
                    tool.ReleaseError, "remote tag v2.5.1"):
                tool.validate_git_state("2.5.1")
        finally:
            tool.run = original


if __name__ == "__main__":
    unittest.main()
