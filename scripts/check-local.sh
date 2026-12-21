#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -f "$out/core" "$out/input" "$out/touch_decoder"; rmdir "$out"' EXIT
node obsidian-plugin/test.js
python3 native/standalone/tests/launcher_test.py
src=native/standalone
for name in core input touch_decoder; do
    case "$name" in
        core) file=core.cpp ;;
        input) file=input_evdev.cpp ;;
        touch_decoder) file=touch_evdev.cpp ;;
    esac
    clang++ -std=c++17 -O2 -Wall -Wextra -Werror "$src/$file" "$src/tests/${name}_test.cpp" -o "$out/$name"
    "$out/$name"
done
echo "KWriter checks passed"
