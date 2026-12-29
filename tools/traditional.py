"""Build the private C ABI library outside the MSVC application's CMake tree."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "traditional"
DEPS = ROOT / ".deps/traditional"
BUILD = ROOT / "build/traditional"


def prepare(name, asset):
    cache = DEPS / "cache"
    cache.mkdir(parents=True, exist_ok=True)
    binary = name == "llvm-mingw"
    archive = cache / (name + (".zip" if binary else ".tar.gz"))
    expected = asset["sha256"]

    def verified(path):
        with path.open("rb") as f:
            return hashlib.file_digest(f, "sha256").hexdigest() == expected

    target = DEPS / name
    stamp = target / ".source-sha256"
    with tempfile.TemporaryDirectory(dir=DEPS) as private:
        temp = Path(private)
        if not archive.exists() or not verified(archive):
            downloaded = temp / archive.name
            urllib.request.urlretrieve(asset["url"], downloaded)
            if not verified(downloaded):
                raise ValueError(f"Checksum mismatch for {name}")
            downloaded.replace(archive)
        if stamp.is_file() and stamp.read_text() == expected:
            return
        if binary:
            with zipfile.ZipFile(archive) as z:
                z.extractall(temp)
        else:
            with tarfile.open(archive) as t:
                # The unused icon and CLI test symlinks require Windows privileges.
                t.extractall(temp, members=(m for m in t if m.isfile() or m.isdir()), filter="data")
        tree, = temp.iterdir()
        if target.exists():
            shutil.rmtree(target)
        tree.replace(target)
        stamp.write_text(expected)


def verify_dll(reader, dll):
    report = subprocess.check_output(
        [reader, "--coff-imports", "--coff-exports", dll], text=True, encoding="utf-8")
    if "Format: COFF-x86-64" not in report.splitlines():
        raise RuntimeError("Expected an x64 Windows DLL")
    imports = re.findall(r"^Import \{\s+Name: (\S+)", report, re.MULTILINE)
    if not imports or any(name.lower() not in ("kernel32.dll", "ucrtbase.dll") and
                          not name.lower().startswith("api-ms-win-crt-") for name in imports):
        raise RuntimeError(f"Unexpected runtime dependencies: {imports}")
    exports = re.findall(r"^Export \{\s+Ordinal: \d+\s+Name: (\S+)", report, re.MULTILINE)
    if exports != ["euphony_traditional_get_api"]:
        raise RuntimeError(f"Unexpected traditional DLL exports: {exports}")


def main():
    for name, asset in json.loads((SOURCE / "sources.json").read_text()).items():
        if name != "llvm-mingw" or os.name == "nt":
            prepare(name, asset)
    # Keep inherited MSVC/vcpkg toolchain settings out of the private build.
    os.environ.pop("CMAKE_TOOLCHAIN_FILE", None)
    if os.name != "nt":
        sdk = os.environ.get("PHONO_CORE_SDK_DIR")
        if not sdk:
            import sys
            sdk = subprocess.check_output([sys.executable, ROOT / "tools/download_core.py",
                                           "--target", "linux-x86_64"], text=True).strip()
        options = [f"-DPHONO_CORE_SDK_DIR={sdk}"]
    if os.name == "nt":
        tools = DEPS / "llvm-mingw/bin"
        os.environ["PATH"] = str(tools) + os.pathsep + os.environ["PATH"]
        headers = ROOT / ".deps/vcpkg-installed/x64-windows-static/include"
        if not (headers / "boost/bimap.hpp").is_file():
            raise SystemExit("Missing Boost headers. Run pixi run setup first.")
        options = [f"-DCMAKE_C_COMPILER={tools.as_posix()}/x86_64-w64-mingw32-clang.exe",
                   f"-DCMAKE_CXX_COMPILER={tools.as_posix()}/x86_64-w64-mingw32-clang++.exe",
                   f"-DCMAKE_RC_COMPILER={tools.as_posix()}/x86_64-w64-mingw32-windres.exe",
                   f"-DBOOST_INCLUDE:PATH={headers.as_posix()}"]
    subprocess.run(["cmake", "-S", SOURCE, "-B", BUILD, "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", *options], check=True)
    subprocess.run(["cmake", "--build", BUILD, "--parallel", "4"], check=True)

    data = BUILD / "data"
    data.mkdir(exist_ok=True)
    if os.name == "nt":
        dll = BUILD / "EuphonyTraditional.dll"
        verify_dll(tools / "llvm-readobj.exe", dll)
        shutil.copyfile(ROOT / "data/zh_CN.lm", data / "zh_CN.lm")
    elif not (data / "zh_CN.lm").exists():
        from prepare_libime_lm import main as prepare_model
        prepare_model(source_only=True)
        temporary = data / "zh_CN.tmp"
        subprocess.run([BUILD / "traditional_lm", "-s", "-a", "22", "-q", "4", "trie",
                        ROOT / ".deps/libime-lm/lm_sc.arpa", temporary], check=True)
        temporary.replace(data / "zh_CN.lm")
    if os.name != "nt":
        shutil.copyfile(ROOT / "data/libime.tsv", data / "libime.tsv")
        shutil.copyfile(ROOT / "data/english.tsv", data / "english.tsv")
    converter = "compile_dictionary.exe" if os.name == "nt" else "compile_dictionary"
    with (ROOT / "data/libime.tsv").open("rb") as rows:
        subprocess.run([BUILD / converter], cwd=BUILD, stdin=rows, check=True)


if __name__ == "__main__":
    main()
