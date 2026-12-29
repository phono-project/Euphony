# EuphonyTraditional

Euphony 私有的 x64 传统候选库。Broker 使用此库生成随附词典的传统候选，每个输入会话独立解码。
使用 libime 的 NBest 5 和 ScoreFilter 5，不额外插入拆词候选。NBest 限制整句搜索，
不截断可选的单字和短词。词典构建保留无法编码的行到 mixed.tsv，供规则召回使用。

The x64 DLL has one entry point, `euphony_traditional_get_api`. See
[traditional.h](traditional.h) for ownership and UTF-8 conventions. Serialize
calls on an engine and its contexts. Use one context per composition and pass
the original row index and revision from that same context when selecting.
User entries are in memory only. Clear the context after committing text.
The DLL does not own settings, persistent learning, IPC or UI.

## Build and test

* Windows x64, from the repository root, run `pixi run test` then
  `pixi run package`. LLVM-MinGW builds the DLL separately. Native MSVC x64
  loads it by absolute path from the build tree and from the extracted ZIP.
  The release checks repeat this after installation and upgrade.
* Linux, with Python 3.12+, python3-zstandard, CMake, Ninja, Boost and nlohmann/json headers and
  a C++20 compiler with std::format, run `python3 tools/traditional.py` then
  `ctest --test-dir build/traditional --output-on-failure`.
* To rebuild just the Windows component from a distribution, copy
  `licenses/traditional` into a writable directory as the working root.
  Copy the installed data/libime.tsv and data/zh_CN.lm to data/ underneath it.
  Copy sources/*.tar.gz into .deps/traditional/cache/. Install Python 3.12+,
  CMake, Ninja and vcpkg. Run
  `vcpkg install --triplet x64-windows-static --x-install-root=.deps/vcpkg-installed`
  then `python tools/traditional.py`. The script verifies the archives and fetches
  the pinned LLVM-MinGW toolchain. Edit extracted sources under .deps/traditional
  if needed and repeat the build. The DLL is in build/traditional/.
  To test a replacement, close the broker and replace the DLL in a portable copy.
