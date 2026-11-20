#!/bin/sh
# Сборка в Docker (MinGW): build/out/*.clap, *.vst3. Интернет не нужен.
set -e
cd "$(dirname "$0")/.."
ROOT="$(pwd -W 2>/dev/null || pwd)"
MSYS_NO_PATHCONV=1 docker run --rm -v "$ROOT:/src" -w /src strum-build sh -c '
  set -e
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/mingw64.cmake
  cmake --build build
  mkdir -p build/out
  cp "build/STRUM Probe.clap" "build/STRUM Probe.vst3" build/out/
  x86_64-w64-mingw32-objdump -p "build/out/STRUM Probe.vst3" | grep -E "DLL Name|clap_entry|GetPluginFactory" || true
'
ls -la build/out
