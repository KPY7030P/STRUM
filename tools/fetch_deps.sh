#!/bin/sh
# Скачивает сторонний код в third_party/ (один раз; сама сборка интернет не использует).
set -e
cd "$(dirname "$0")/.."
mkdir -p third_party
fetch() { # dir url tag
  if [ -d "third_party/$1/.git" ]; then echo "have $1"; return; fi
  git -c advice.detachedHead=false clone --depth 1 --branch "$3" "$2" "third_party/$1"
}
fetch clap         https://github.com/free-audio/clap.git          1.2.9
fetch clap-wrapper https://github.com/free-audio/clap-wrapper.git  v0.9.1
# VST3 SDK 3.8.0: 3.8.1 ломает clap-wrapper (опыт MDMI Slot)
fetch vst3sdk      https://github.com/steinbergmedia/vst3sdk.git   v3.8.0_build_66
(cd third_party/vst3sdk && git submodule update --init --depth 1 base pluginterfaces public.sdk cmake)
sh tools/apply_patches.sh
echo "deps ok"
