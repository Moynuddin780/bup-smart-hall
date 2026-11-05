#!/usr/bin/env bash
# Fetch everything the C++ backend needs to BUILD, without root.
#   - cmake + ninja           → backend/.deps/tools   (pip venv)
#   - GStreamer/GLib/OpenSSL/WebP headers + link stubs → backend/.deps/sysroot (from .deb files)
#   - ONNX Runtime C++        → backend/.deps/onnxruntime
#   - header-only libraries   → backend/third_party   (httplib, json, stb, sqlite amalgamation)
# On a server where you have sudo, `apt install` the packages listed in README instead.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="$ROOT/backend/.deps"; TP="$ROOT/backend/third_party"
ORT_VERSION="${ORT_VERSION:-1.18.0}"
mkdir -p "$DEPS" "$TP"

if [ ! -x "$DEPS/tools/bin/cmake" ]; then
  echo "• cmake + ninja"
  python3 -m venv "$DEPS/tools"
  "$DEPS/tools/bin/pip" install -q cmake ninja
fi

if [ ! -d "$DEPS/sysroot/usr/include/gstreamer-1.0" ]; then
  echo "• system headers (.deb, no root)"
  mkdir -p "$DEPS/debs" "$DEPS/sysroot"
  (cd "$DEPS/debs" && apt-get download libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
      libglib2.0-dev libssl-dev libwebp-dev >/dev/null)
  for d in "$DEPS"/debs/*.deb; do dpkg -x "$d" "$DEPS/sysroot"; done
fi

if [ ! -d "$DEPS/onnxruntime/include" ]; then
  echo "• ONNX Runtime $ORT_VERSION"
  curl -fsSL "https://github.com/microsoft/onnxruntime/releases/download/v$ORT_VERSION/onnxruntime-linux-x64-$ORT_VERSION.tgz" \
    | tar -xz -C "$DEPS"
  mv "$DEPS/onnxruntime-linux-x64-$ORT_VERSION" "$DEPS/onnxruntime"
fi

fetch() { [ -f "$TP/$1" ] || { echo "• $1"; mkdir -p "$(dirname "$TP/$1")"; curl -fsSL "$2" -o "$TP/$1"; }; }
fetch httplib/httplib.h      https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.18.1/httplib.h
fetch json/json.hpp          https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp
fetch stb/stb_image.h        https://raw.githubusercontent.com/nothings/stb/master/stb_image.h
fetch stb/stb_image_write.h  https://raw.githubusercontent.com/nothings/stb/master/stb_image_write.h
fetch stb/stb_image_resize2.h https://raw.githubusercontent.com/nothings/stb/master/stb_image_resize2.h
if [ ! -f "$TP/sqlite/sqlite3.c" ]; then
  echo "• SQLite amalgamation"
  tmp="$(mktemp -d)"; curl -fsSL https://www.sqlite.org/2024/sqlite-amalgamation-3460100.zip -o "$tmp/s.zip"
  python3 -c "import zipfile,sys; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" "$tmp/s.zip" "$tmp"
  mkdir -p "$TP/sqlite"; cp "$tmp"/sqlite-amalgamation-*/sqlite3.{c,h} "$TP/sqlite/"; rm -rf "$tmp"
fi
echo "Dependencies ready."

# OpenCV (core + imgproc + imgcodecs only, static) — same image maths as the Python version.
# Built under ~/.cache because OpenCV's build scripts break on paths with quotes (e.g. "Masum's PC").
OCV_VERSION="${OCV_VERSION:-4.10.0}"
SAFE="${XDG_CACHE_HOME:-$HOME/.cache}/smarthall-deps"
if [ ! -f "$SAFE/opencv/lib/cmake/opencv4/OpenCVConfig.cmake" ]; then
  echo "• OpenCV $OCV_VERSION (minimal static build, a few minutes)"
  mkdir -p "$SAFE/src"
  [ -d "$SAFE/src/opencv-$OCV_VERSION" ] || curl -fsSL "https://github.com/opencv/opencv/archive/refs/tags/$OCV_VERSION.tar.gz" | tar -xz -C "$SAFE/src"
  "$DEPS/tools/bin/cmake" -S "$SAFE/src/opencv-$OCV_VERSION" -B "$SAFE/src/opencv-build" -G Ninja -Wno-dev     -DCMAKE_MAKE_PROGRAM="$DEPS/tools/bin/ninja" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$SAFE/opencv"     -DBUILD_LIST=core,imgproc,imgcodecs -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF     -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF -DBUILD_JAVA=OFF -DBUILD_opencv_python3=OFF -DWITH_IPP=OFF     -DWITH_OPENCL=OFF -DWITH_ITT=OFF -DWITH_FFMPEG=OFF -DWITH_GSTREAMER=OFF -DWITH_V4L=OFF -DWITH_GTK=OFF     -DWITH_TIFF=OFF -DWITH_OPENEXR=OFF -DWITH_JASPER=OFF -DWITH_OPENJPEG=OFF -DWITH_IMGCODEC_HDR=OFF     -DWITH_IMGCODEC_SUNRASTER=OFF -DWITH_IMGCODEC_PXM=OFF -DWITH_IMGCODEC_PFM=OFF -DWITH_PROTOBUF=OFF     -DBUILD_JPEG=ON -DBUILD_PNG=ON -DBUILD_WEBP=ON -DBUILD_ZLIB=ON -DWITH_JPEG=ON -DWITH_PNG=ON -DWITH_WEBP=ON     -DCV_TRACE=OFF -DOPENCV_GENERATE_PKGCONFIG=OFF >/dev/null
  "$DEPS/tools/bin/cmake" --build "$SAFE/src/opencv-build" --target install -j"$(nproc)" >/dev/null
fi
ln -sfn "$SAFE/opencv" "$DEPS/opencv"
echo "OpenCV ready."
