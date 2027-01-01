import hashlib
import importlib.util
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest


REPO = pathlib.Path(__file__).parents[1]


def load_tool():
    path = REPO / "tools" / "publish-static-release.py"
    spec = importlib.util.spec_from_file_location("manager_static_release", path)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class StaticReleaseTests(unittest.TestCase):
    def test_plan_uses_versioned_immutable_paths_and_manifest_last(self):
        tool = load_tool()
        with tempfile.TemporaryDirectory() as temporary_dir:
            root = pathlib.Path(temporary_dir)
            (root / "Makefile").write_text("APP_VERSION := 2.4.5\n", encoding="utf-8")
            payloads = {
                "subsdk9": b"agent",
                "main.npdm": b"npdm",
                "acnh-agent.version": b"version",
            }
            agent_root = root / "packaging" / "agent" / "1.15.8"
            agent_root.mkdir(parents=True)
            entries = []
            for name, data in payloads.items():
                (agent_root / name).write_bytes(data)
                entries.append({
                    "name": name,
                    "source": name,
                    "size": len(data),
                    "sha256": sha256(data),
                })
            record = {
                "agent": {"version": "1.15.8"},
                "games": [{"files": entries}],
            }
            (agent_root / "manifest.json").write_text(
                json.dumps(record), encoding="utf-8")

            nro = root / "packaging" / "nro" / "acnh-manager-2.4.5.nro"
            nro.parent.mkdir(parents=True)
            nro.write_bytes(b"nro")
            manifest = {
                "agent": {"version": "1.15.8"},
                "manager": {
                    "version": "2.4.5",
                    "size": 3,
                    "sha256": sha256(b"nro"),
                },
                "games": [{"files": entries}],
            }
            manifest_path = root / "packaging" / "static" / "agent-manifest.json"
            manifest_path.parent.mkdir(parents=True)
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            (manifest_path.parent / "agent-manifest.json.sig").write_bytes(b"p256")
            (manifest_path.parent / "agent-manifest.json.ed25519.sig").write_bytes(
                b"ed25519")
            plan = tool.build_release_plan(root)
            self.assertEqual(
                [item.relative_path for item in plan],
                [
                    "agent/1.15.8/subsdk9",
                    "agent/1.15.8/main.npdm",
                    "agent/1.15.8/acnh-agent.version",
                    "manager/acnh-manager-2.4.5.nro",
                    "agent-manifest.json.sig",
                    "agent-manifest.json.ed25519.sig",
                    "agent-manifest.json",
                ],
            )
            self.assertTrue(all(item.immutable for item in plan[:4]))
            manager_artifact = next(
                item for item in plan if item.relative_path.startswith("manager/"))
            self.assertIsNone(manager_artifact.local_path)
            self.assertEqual(manager_artifact.sha256, sha256(b"nro"))
            self.assertFalse(plan[-1].immutable)

    def test_safe_relative_rejects_escape_paths(self):
        tool = load_tool()
        for value in ("../subsdk9", "/subsdk9", "a/../../b", "a\\b"):
            with self.subTest(value=value):
                with self.assertRaises(ValueError):
                    tool.validate_relative(value, "source")

    def test_remote_install_replaces_manifest_after_signatures(self):
        tool = load_tool()
        with tempfile.TemporaryDirectory() as temporary_dir:
            root = pathlib.Path(temporary_dir) / "agent-manifest.json"
            root.write_bytes(b"{}")
            signature = pathlib.Path(temporary_dir) / "agent-manifest.json.sig"
            signature.write_bytes(b"sig")
            plan = [
                tool.Artifact(signature, "agent-manifest.json.sig", 3,
                              sha256(b"sig"), "application/octet-stream", False),
                tool.Artifact(root, "agent-manifest.json", 2,
                              sha256(b"{}"), "application/json", False),
            ]
            script = tool.remote_install_script(plan, ["00", "01"])
            signature_install = script.index(
                'install_stable "$stage/00" /var/www/lextuo.com/acnh/releases/'
                'agent-manifest.json.sig')
            manifest_install = script.index(
                'install_stable "$stage/01" /var/www/lextuo.com/acnh/releases/'
                'agent-manifest.json ')
            self.assertLess(signature_install, manifest_install)
            script_path = pathlib.Path(temporary_dir) / "install.sh"
            script_path.write_text(script, encoding="utf-8")
            subprocess.run(["bash", "-n", str(script_path)], check=True)

    def test_missing_local_manager_verifies_the_existing_immutable_copy(self):
        tool = load_tool()
        artifact = tool.Artifact(
            None,
            "manager/acnh-manager-2.5.0.nro",
            3,
            sha256(b"nro"),
            "application/octet-stream",
            True,
        )
        script = tool.remote_install_script([artifact], [None])
        self.assertIn("ensure_versioned ", script)
        self.assertIn("manager/acnh-manager-2.5.0.nro", script)


if __name__ == "__main__":
    unittest.main()
