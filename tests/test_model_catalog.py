import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
from urllib.error import URLError
import zipfile


ROOT = Path(__file__).resolve().parents[1]
with patch.object(sys, "path", [str(ROOT / "tools"), *sys.path]):
    import download_models


class ModelCatalogTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lock = json.loads((ROOT / "dependencies.json").read_text(encoding="utf-8"))["model"]

    def test_sources_are_pinned_and_ordered(self):
        sources = self.lock["download_sources"]
        self.assertEqual([source["id"] for source in sources], ["huggingface", "modelscope"])
        self.assertRegex(self.lock["revision"], r"^[0-9a-f]{40}$")
        self.assertRegex(sources[1]["revision"], r"^[0-9a-f]{40}$")
        self.assertNotEqual(sources[1]["revision"], self.lock["revision"])

    def test_packages_have_complete_integrity_metadata(self):
        self.assertEqual(set(self.lock["packages"]), {"model", "base"})
        for package in self.lock["packages"].values():
            self.assertGreater(package["size"], 0)
            self.assertRegex(package["sha256"], r"^[0-9a-f]{64}$")
            self.assertTrue(package["path"].endswith(".zip"))

    def test_urls_use_each_repository_revision(self):
        repo = self.lock["repository"]
        mirror = self.lock["download_sources"][1]
        for package in self.lock["packages"].values():
            urls = [url for url, _ in download_models.download_sources(self.lock, package)]
            self.assertEqual(urls, [
                f"https://huggingface.co/{repo}/resolve/{self.lock['revision']}/{package['path']}",
                f"https://modelscope.cn/models/{repo}/resolve/{mirror['revision']}/{package['path']}",
            ])

    def fixture(self):
        manifest = b'{"kind":"model"}'
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_ZSTANDARD) as output:
            output.writestr("manifest.json", manifest)
        data = archive.getvalue()
        package = {"path": "models/test.zip", "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        return {**self.lock, "packages": {"model": package}}, data, manifest

    def test_prepare_falls_back_to_modelscope_after_connection_failure(self):
        lock, data, manifest = self.fixture()
        responses = [URLError("offline"), io.BytesIO(data)]
        with tempfile.TemporaryDirectory() as root, patch("urllib.request.urlopen", side_effect=responses) as opened:
            download_models.prepare(lock, Path(root))
            self.assertEqual((Path(root) / "model/manifest.json").read_bytes(), manifest)
        urls = [request.args[0] for request in opened.call_args_list]
        self.assertEqual(urls, [url for url, _ in download_models.download_sources(lock, lock["packages"]["model"])])

    def test_prefer_successful_source_only_for_this_download_and_keep_fallback(self):
        lock, data, _ = self.fixture()
        model = lock["packages"]["model"]
        base = lock["packages"]["base"] = {**model, "path": "dictionaries/test.zip"}
        primary, mirror = [url for url, _ in download_models.download_sources(lock, model)]
        primary_base, mirror_base = [url for url, _ in download_models.download_sources(lock, base)]
        responses = [URLError("offline"), io.BytesIO(data), io.BytesIO(data),
                     URLError("offline"), io.BytesIO(data), URLError("mirror down"), io.BytesIO(data)]
        with tempfile.TemporaryDirectory() as root, patch("urllib.request.urlopen", side_effect=responses) as opened:
            download_models.prepare(lock, Path(root) / "first")
            download_models.prepare(lock, Path(root) / "second")
        self.assertEqual([request.args[0] for request in opened.call_args_list], [
            primary, mirror, mirror_base,
            primary, mirror, mirror_base, primary_base,
        ])

    def test_interrupted_or_corrupt_download_retries_from_scratch(self):
        lock, data, _ = self.fixture()
        interrupted = io.BytesIO()
        with patch.object(interrupted, "read", side_effect=[b"partial", ConnectionResetError()]):
            cases = {"interrupted": interrupted, "checksum": io.BytesIO(b"corrupt"), "oversized": io.BytesIO(data + b"!")}
            for reason, first in cases.items():
                with self.subTest(reason=reason), patch("urllib.request.urlopen", side_effect=[first, io.BytesIO(data)]):
                    archive = io.BytesIO()
                    download_models.download_package(lock, lock["packages"]["model"], archive)
                    self.assertEqual(archive.getvalue(), data)

    def test_local_archive_errors_do_not_retry_another_source(self):
        lock, data, _ = self.fixture()
        for operation in ("write", "seek", "file_digest"):
            archive = io.BytesIO()
            obj = hashlib if operation == "file_digest" else archive
            # For seek, fail on the rewind after receiving the entire response.
            error = OSError("disk error")
            with self.subTest(operation=operation), patch("urllib.request.urlopen", return_value=io.BytesIO(data)) as opened:
                with patch.object(obj, operation, side_effect=[0, error] if operation == "seek" else error), \
                        self.assertRaisesRegex(OSError, "disk error"):
                    download_models.download_package(lock, lock["packages"]["model"], archive)
                opened.assert_called_once()

    def test_conflicting_second_package_preserves_user_files_and_publishes_nothing(self):
        lock, data, _ = self.fixture()
        lock["packages"]["base"] = lock["packages"]["model"]
        responses = [io.BytesIO(data), io.BytesIO(data)]
        with tempfile.TemporaryDirectory() as root, patch("urllib.request.urlopen", side_effect=responses):
            target = Path(root)
            existing = target / "base"
            existing.mkdir()
            (existing / "manifest.json").write_bytes(b"original")
            (existing / "notes").write_bytes(b"unrelated")
            with self.assertRaisesRegex(FileExistsError, "--output"):
                download_models.prepare(lock, target)
            self.assertEqual(list(target.iterdir()), [existing])
            self.assertEqual((existing / "manifest.json").read_bytes(), b"original")
            self.assertEqual((existing / "notes").read_bytes(), b"unrelated")

    def test_repeated_prepare_keeps_matching_package_and_unrelated_files(self):
        lock, data, manifest = self.fixture()
        responses = [io.BytesIO(data), io.BytesIO(data)]
        with tempfile.TemporaryDirectory() as root, patch("urllib.request.urlopen", side_effect=responses):
            target = Path(root)
            download_models.prepare(lock, target)
            (target / "model/notes").write_bytes(b"unrelated")
            download_models.prepare(lock, target)
            self.assertEqual((target / "model/manifest.json").read_bytes(), manifest)
            self.assertEqual((target / "model/notes").read_bytes(), b"unrelated")

    def test_local_rename_failure_does_not_retry_another_source(self):
        lock, data, _ = self.fixture()
        with tempfile.TemporaryDirectory() as root, patch("urllib.request.urlopen", return_value=io.BytesIO(data)) as opened:
            with patch.object(Path, "rename", side_effect=PermissionError("locked")), self.assertRaises(PermissionError):
                download_models.prepare(lock, Path(root))
            opened.assert_called_once()
            self.assertEqual(list(Path(root).iterdir()), [])


if __name__ == "__main__":
    unittest.main()
