#!/usr/bin/env bash
# Build the native PS Vita package (UDONGCAVE.vpk).
# Requires VITASDK (default: /c/vitasdk on Windows, or $VITASDK elsewhere).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
export VITASDK="${VITASDK:-/c/vitasdk}"
if [ ! -d "$VITASDK" ]; then
  echo "VITASDK not found at $VITASDK" >&2
  exit 1
fi

# The generated LiveArea and splash assets are committed.  Regenerate them
# only when the source splash art is present; a source-only checkout builds
# with the committed assets.
if [ -f "$ROOT/artwork/intro/splash_port.png" ]; then
  python "$ROOT/tools/make_livearea.py" >/dev/null
fi

cmake -G Ninja -S "$ROOT/vita" -B "$ROOT/build/vita" \
  -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_FLAGS=""
cmake --build "$ROOT/build/vita" -j 4

mkdir -p "$ROOT/dist"
cp "$ROOT/build/vita/UDONGCAVE.vpk" "$ROOT/dist/UDONGCAVE.vpk"
cp "$ROOT/build/vita/eboot.bin" "$ROOT/dist/eboot.bin"
echo "built $ROOT/dist/UDONGCAVE.vpk"
