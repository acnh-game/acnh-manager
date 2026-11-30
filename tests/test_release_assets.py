import contextlib
import importlib.util
import io
import json
import pathlib
import tempfile
import unittest

from release_paths import nro_name, nro_url


REPO = pathlib.Path(__file__).parents[1]


def load_tool(name: str, filename: str):
    spec = importlib.util.spec_from_file_location(name, REPO / "tools" / filename)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class ReleaseAssetTests(unittest.TestCase):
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

        normalized, overlay, ok = tool.strip_legacy_agent_compat(
            {**canonical, "dirty": True, "buildFlags": 262}, canonical)
        self.assertFalse(ok)
        self.assertEqual(normalized, {**canonical, "dirty": True, "buildFlags": 262})
        self.assertEqual(overlay, {"dirty": True, "buildFlags": 262})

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
            self.assertEqual(update["url"], nro_url("2.4.0"))
            self.assertTrue(update["url"].endswith("/" + nro_name("2.4.0")))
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


if __name__ == "__main__":
    unittest.main()
