#!/bin/bash
# Build carbonian-shell with AddressSanitizer + UBSan in its own build dir (never touches shell-build or
# the installed compositor). Usage: tests/build-asan.sh [BUILD_DIR]   (env SRC_DIR picks another source tree)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=${SRC_DIR:-$(dirname "$here")}
build=${1:-${BUILD_DIR:-$src/../../shell-build-asan}}
if [ ! -f "$build/build.ninja" ]; then
	meson setup "$build" "$src" -Dbuildtype=debugoptimized -Db_sanitize=address,undefined -Db_lundef=false \
		-Dc_args='-fno-omit-frame-pointer' >/dev/null
fi
extra=; ninja -C "$build" -t targets all 2>/dev/null | grep -q "^carbonian-screend:" && extra=carbonian-screend
ninja -C "$build" carbonian-shell carbonian-ctl $extra 2>&1 | tee "$build/last-build.log" | tail -n 3
echo "warnings: $(grep -c 'warning:' "$build/last-build.log" || true)"
