"""Fetch the pinned core SDK and verify its installed version."""
import argparse
import json
import hashlib
import tarfile
import os
from pathlib import Path
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
LOCK = json.loads((ROOT / "dependencies.json").read_text(encoding="utf-8"))["core"]
SDK = ROOT / ".deps" / f"phono-core-{LOCK['version']}-windows-x64"

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=LOCK["assets"], default="windows-x64")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    asset = LOCK["assets"][args.target]
    if not args.output:
        args.output = ROOT / ".deps" / f"phono-core-{LOCK['version']}-{args.target}"
    installed_version = args.output / "share/phono-core/VERSION"
    if installed_version.is_file() and installed_version.read_text(encoding="utf-8").strip() == LOCK["version"]:
        print(args.output.resolve())
        return
    cache = ROOT / ".deps/core-downloads"
    cache.mkdir(parents=True, exist_ok=True)
    base = f"https://github.com/{LOCK['repository']}/releases/download/v{LOCK['version']}/"
    def fetch(name):
        path = cache / name
        headers = {"User-Agent": "Euphony-build"}
        if os.environ.get("GITHUB_TOKEN"):
            headers["Authorization"] = "Bearer " + os.environ["GITHUB_TOKEN"]
        request = urllib.request.Request(base + name, headers=headers)
        with urllib.request.urlopen(request, timeout=120) as source, path.open("wb") as target:
            import shutil
            shutil.copyfileobj(source, target)
        return path
    archive = cache / asset["name"]
    if not archive.is_file():
        archive = fetch(asset["name"])
    with archive.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if digest != asset["sha256"]:
        archive.unlink()
        raise SystemExit("Core SDK checksum mismatch")
    args.output.mkdir(parents=True, exist_ok=True)
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive) as source:
            source.extractall(args.output)
    else:
        with tarfile.open(archive) as source:
            source.extractall(args.output, filter="data")
    if (args.output / "share/phono-core/VERSION").read_text(encoding="utf-8").strip() != LOCK["version"]:
        raise SystemExit("Core SDK version mismatch")
    print(args.output.resolve())

if __name__ == "__main__":
    main()
