#!/bin/sh
# Копирует собранные плагины в системные папки и пишет BUILD.txt.
set -e
cd "$(dirname "$0")/.."
VST3="/c/Program Files/Common Files/VST3/STRUM"   # подпапку один раз создаёт tools/setup_folders.ps1 (админ)
CLAP="/c/Program Files/Common Files/CLAP/STRUM"
[ -w "$VST3" ] && [ -w "$CLAP" ] || { echo "нет записи в $VST3 или $CLAP: запусти один раз tools/setup_folders.ps1 от администратора"; exit 1; }
rm -f "$VST3/STRUM Probe.vst3" "$CLAP/STRUM Probe.clap"   # пробник убран в этапе 2
for f in build/out/*.vst3; do cp "$f" "$VST3/"; done
for f in build/out/*.clap; do cp "$f" "$CLAP/"; done
{
  echo "built:     $(date -r build/out "+%Y-%m-%d %H:%M:%S" 2>/dev/null || date)"
  echo "installed: $(date "+%Y-%m-%d %H:%M:%S")"
  (cd build/out && sha256sum *)
} > BUILD.txt
cat BUILD.txt
