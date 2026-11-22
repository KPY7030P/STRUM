#!/bin/sh
# Наши правки стороннего кода: patches/<папка в third_party>/*.patch. Накладывает неналоженные, наложенные
# пропускает. Зовут fetch_deps.sh и build_plugin.sh: сборка без патча не выходит (этап 8: third_party в рабочей
# копии без gui-key.patch давал VST3, в котором Live не вводит цифры).
set -e
cd "$(dirname "$0")/.."
for pf in patches/*/*.patch; do
  [ -e "$pf" ] || continue
  d="third_party/$(basename "$(dirname "$pf")")"
  [ -d "$d" ] || { echo "нет $d: sh tools/fetch_deps.sh"; exit 1; }
  if git -C "$d" apply --reverse --check --ignore-whitespace "$(pwd)/$pf" 2>/dev/null; then
    echo "already patched: $pf"
  else
    git -C "$d" apply --ignore-whitespace "$(pwd)/$pf" || { echo "патч не встал: $pf"; exit 1; }
    echo "patched: $pf"
  fi
done
