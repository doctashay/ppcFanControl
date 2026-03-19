#!/usr/bin/env bash
set -euo pipefail

module_dir="$(cd "$(dirname "$0")" && pwd)"
build_dir="$module_dir/build"

printf 'Building ppcFanControl in %s\n' "$module_dir"

cmake -S "$module_dir" -B "$build_dir"
cmake --build "$build_dir"

printf 'Built:\n'
printf '  %s\n' "$build_dir/ppcFanControl"
printf '  %s\n' "$build_dir/ppcFanControlGUI.app"
