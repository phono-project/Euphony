import importlib.util
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "tools"


def load_setup_module():
    with patch.object(sys, "path", [str(TOOLS), *sys.path]):
        spec = importlib.util.spec_from_file_location("euphony_setup", TOOLS / "setup.py")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module


setup_module = load_setup_module()


class VcpkgSelectionTests(unittest.TestCase):
    def test_explicit_root_wins_over_path(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "configured-vcpkg"
            root.mkdir()
            configured = root / "vcpkg.exe"
            configured.write_bytes(b"fixture")

            with patch.dict(os.environ, {"VCPKG_ROOT": str(root)}, clear=False), \
                    patch.object(setup_module.shutil, "which", return_value="C:/path-vcpkg/vcpkg.exe"):
                self.assertEqual(Path(setup_module.find_vcpkg()), configured)

    def test_invalid_explicit_root_does_not_fall_back_to_path(self):
        with tempfile.TemporaryDirectory() as root, patch.dict(os.environ, {"VCPKG_ROOT": root}), \
                patch.object(setup_module.shutil, "which") as which:
            with self.assertRaisesRegex(SystemExit, "VCPKG_ROOT"):
                setup_module.find_vcpkg()
            which.assert_not_called()

    def test_searches_path_when_root_is_unset(self):
        executable = "C:/path-vcpkg/vcpkg.exe"
        with patch.dict(os.environ), patch.object(setup_module.shutil, "which", return_value=executable) as which:
            os.environ.pop("VCPKG_ROOT", None)
            self.assertEqual(setup_module.find_vcpkg(), executable)
            which.assert_called_once_with("vcpkg")


if __name__ == "__main__":
    unittest.main()
