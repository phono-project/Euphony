#!/usr/bin/env python3
"""Fetch the pinned model and dictionary for release tests (Python 3.14+)."""
import argparse
import filecmp
import hashlib
from http.client import HTTPException
import json
from pathlib import Path
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def download_sources(lock, package):
    sources = lock.get("download_sources") or [{
        "id": "huggingface",
        "label": "Hugging Face",
        "base_url": "https://huggingface.co/{repository}/resolve/{revision}",
    }]
    for source in sources:
        revision = source.get("revision", lock["revision"])
        base = source["base_url"].format(repository=lock["repository"], revision=revision)
        url = f"{base.rstrip('/')}/{package['path']}"
        yield url, source.get("label", source["id"])


class SourceError(RuntimeError):
    """Only transport and archive integrity failures can benefit from a mirror."""


def download_blocks(url):
    try:
        with urllib.request.urlopen(url, timeout=120) as source:
            while block := source.read(1 << 20):
                yield block
    except (OSError, HTTPException, ValueError) as error:
        raise SourceError(str(error)) from error


def download_package(lock, package, archive, preferred=0):
    failures = []
    sources = list(enumerate(download_sources(lock, package)))
    if preferred:
        sources.insert(0, sources.pop(preferred))
    for index, (url, source_label) in sources:
        archive.seek(0)
        archive.truncate()
        try:
            for block in download_blocks(url):
                if archive.tell() + len(block) > package["size"]:
                    raise SourceError("Oversized release fixture")
                archive.write(block)
            archive.seek(0)
            if hashlib.file_digest(archive, "sha256").hexdigest() != package["sha256"]:
                raise SourceError("Release fixture checksum mismatch")
            return index
        except SourceError as error:
            failures.append(f"{source_label}: {error}")
    raise RuntimeError("Unable to download the pinned model package from any source\n" + "\n".join(failures))


def prepare(lock, target):
    if not hasattr(zipfile, "ZIP_ZSTANDARD"):
        raise SystemExit("ZIP/Zstd extraction requires Python 3.14+")
    target.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target, prefix=".fixtures-") as temporary:
        pending = []
        preferred = 0
        for directory, package in lock["packages"].items():
            staged = Path(temporary) / directory
            with tempfile.TemporaryFile(dir=temporary) as archive:
                preferred = download_package(lock, package, archive, preferred)
                with zipfile.ZipFile(archive) as z:
                    z.extractall(staged)
            destination = target / directory
            if destination.exists():
                # --output can point at a user's own model or dictionary. Never remove it.
                for source in staged.rglob("*"):
                    existing = destination / source.relative_to(staged)
                    if source.is_file() and not (existing.is_file() and filecmp.cmp(source, existing, shallow=False)):
                        raise FileExistsError(f"Refusing to overwrite {destination}. Choose a fresh --output directory.")
            else:
                pending.append((staged, destination))
        for staged, destination in pending:
            staged.rename(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    lock = json.loads((ROOT / "dependencies.json").read_text(encoding="utf-8"))["model"]
    parser.add_argument("--output", type=Path, default=ROOT / ".cache/models")
    output = parser.parse_args().output.resolve()
    prepare(lock, output)
    print(output)
