#!/bin/sh
# Сборка в Docker (MinGW): build/out/*.clap, *.vst3, build/tests/*.exe. Интернет не нужен.
set -e
cd "$(dirname "$0")/.."
sh tools/apply_patches.sh   # сборка только с нашими патчами третьих библиотек
ROOT="$(pwd -W 2>/dev/null || pwd)"
MSYS_NO_PATHCONV=1 docker run --rm -v "$ROOT:/src" -w /src strum-build sh -c '
  set -e
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/mingw64.cmake
  cmake --build build
  rm -rf build/out; mkdir -p build/out build/tests
  cp build/STRUM.clap build/STRUM.vst3 build/out/
  cp build/core_test.exe build/clap_host.exe build/gui_test.exe build/STRUM_test.clap build/tests/
  x86_64-w64-mingw32-objdump -p build/out/STRUM.vst3 | grep -E "DLL Name|clap_entry|GetPluginFactory" || true
'
ls -la build/out build/tests
