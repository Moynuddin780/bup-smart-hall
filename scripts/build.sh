#!/usr/bin/env bash
# Build the C++ server → backend/build/smarthall (+ backend/build/vision_tests)
#   scripts/build.sh                 Release build
#   BUILD_TYPE=Debug scripts/build.sh
#   JOBS=2 scripts/build.sh          fewer parallel compiles (keeps a busy machine responsive)
#
# Uses the system packages when they are installed (DeepX hosts: libopencv-dev, libgstreamer*-dev,
# libssl-dev, DXRT in /usr/local); otherwise fetches build dependencies into backend/.deps without root.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
B="$ROOT/backend"
have_system_deps() {
  command -v cmake >/dev/null && pkg-config --exists gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0 opencv4 2>/dev/null
}
if ! have_system_deps && { [ -z "${ONNXRUNTIME_ROOT:-}" ] || [ ! -d "$B/.deps/opencv" ]; }; then
  "$ROOT/scripts/bootstrap_deps.sh"
fi
CMAKE="$(command -v cmake || echo "$B/.deps/tools/bin/cmake")"
NINJA="$(command -v ninja || echo "$B/.deps/tools/bin/ninja")"
"$CMAKE" -S "$B" -B "$B/build" -G Ninja -DCMAKE_MAKE_PROGRAM="$NINJA" -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-Release}" \
  ${ONNXRUNTIME_ROOT:+-DONNXRUNTIME_ROOT="$ONNXRUNTIME_ROOT"} >/dev/null
"$CMAKE" --build "$B/build" -j"${JOBS:-$(nproc)}"
"$B/build/vision_tests" >/dev/null && echo "Unit tests passed"
echo "Built $B/build/smarthall ($("$B/build/smarthall" --version))"
