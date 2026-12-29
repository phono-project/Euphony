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


def installed(output, target):
    version = output / "share/phono-core/VERSION"
    cmake = output / "lib/cmake/phono-core"
    files = [
        cmake / f"phono-core{suffix}.cmake"
        for suffix in ("Config", "ConfigVersion", "Targets", "Targets-release")
    ]
    files.extend([output / "include/phono-core/phono_api.h", output / "share/licenses/phono-core/LICENSE"])
    if target == "windows-x64":
        files.extend([output / "bin/phono_core.dll", output / "lib/phono_core.lib"])
    else:
        files.append(output / "lib/libphono_core.so")
    return (version.is_file() and version.read_text(encoding="utf-8").strip() == LOCK["version"]
            and all(path.is_file() for path in files))


def ensure_sdk(target="windows-x64", output=None):
    asset = LOCK["assets"][target]
    if output is None:
        output = ROOT / ".deps" / f"phono-core-{LOCK['version']}-{target}"
    if installed(output, target):
        return output.resolve()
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
    output.mkdir(parents=True, exist_ok=True)
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive) as source:
            source.extractall(output)
    else:
        with tarfile.open(archive) as source:
            source.extractall(output, filter="data")
    if not installed(output, target):
        raise SystemExit(f"Incomplete or incompatible phono-core SDK in {output}")
    return output.resolve()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=LOCK["assets"], default="windows-x64")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    print(ensure_sdk(args.target, args.output))


if __name__ == "__main__":
    main()
