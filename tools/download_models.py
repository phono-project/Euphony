#!/usr/bin/env python3
"""Fetch the pinned model and dictionary for release tests (Python 3.14+)."""
import argparse
import hashlib
import json
from pathlib import Path
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def prepare(lock, target):
    if not hasattr(zipfile, "ZIP_ZSTANDARD"):
        raise SystemExit("ZIP/Zstd extraction requires Python 3.14+")
    target.mkdir(parents=True, exist_ok=True)
    for directory, package in lock["packages"].items():
        url = f"https://huggingface.co/{lock['repository']}/resolve/{lock['revision']}/{package['path']}"
        with tempfile.TemporaryFile(dir=target.parent) as archive:
            with urllib.request.urlopen(url, timeout=120) as source:
                while block := source.read(1 << 20):
                    if archive.tell() + len(block) > package["size"]:
                        raise ValueError("Oversized release fixture")
                    archive.write(block)
            archive.seek(0)
            if hashlib.file_digest(archive, "sha256").hexdigest() != package["sha256"]:
                raise ValueError("Release fixture checksum mismatch")
            with zipfile.ZipFile(archive) as z:
                z.extractall(target / directory)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    lock = json.loads((ROOT / "dependencies.json").read_text(encoding="utf-8"))["model"]
    parser.add_argument("--output", type=Path, default=ROOT / ".cache/models")
    output = parser.parse_args().output.resolve()
    prepare(lock, output)
    print(output)
