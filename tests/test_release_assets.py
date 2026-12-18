import contextlib
import importlib.util
import io
import json
import pathlib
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
            "https://github.com/acnh-game/acnh-manager/raw/refs/heads/main/"
            "packaging/nro/acnh-manager-2.4.6.nro",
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


if __name__ == "__main__":
    unittest.main()
