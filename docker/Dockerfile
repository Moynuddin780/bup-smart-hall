# BUP Smart Hall — DeepX DX-M1 NPU edition (C++ server)
#
#   docker/prepare_vendor.sh            # once per host DXRT version (copies the host's DXRT into the context)
#   docker compose build && docker compose up -d
#
# The host keeps the NPU kernel driver and the dxrtd service; the image carries the matching DXRT
# user-space library. Models, database and photos are volumes (see docker-compose.yml).
#
# The first package layers of both stages are kept identical to the BUP Attendance image's (hence python3):
# when both images are built from the same base snapshot, a host that runs both stores the ~1.2 GB of
# OpenCV/GStreamer/VA-API layers once. The base is pinned by digest so every build is reproducible; update the
# digest deliberately (and rebuild both images) to take Ubuntu security updates.

ARG BASE=ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac

# ── stage 1: build the C++ server ────────────────────────────────────────────
FROM ${BASE} AS build
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake pkg-config python3 python3-dev python3-venv \
        libopencv-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
    && rm -rf /var/lib/apt/lists/*
COPY docker/vendor/dxrt/include/ /usr/local/include/
COPY docker/vendor/dxrt/lib/ /usr/local/lib/
RUN ldconfig
RUN apt-get update && apt-get install -y --no-install-recommends libssl-dev ninja-build \
    && rm -rf /var/lib/apt/lists/*
COPY docker/vendor/ort/include/ /usr/local/include/

COPY backend/CMakeLists.txt /src/backend/CMakeLists.txt
COPY backend/third_party /src/backend/third_party
COPY backend/tests/cpp /src/backend/tests/cpp
COPY backend/src /src/backend/src
# parallel compiles (default: all cores; `--build-arg BUILD_JOBS=2` keeps a busy host responsive)
ARG BUILD_JOBS=0
RUN cmake -S /src/backend -B /src/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
          -DSMARTHALL_WITH_DXRT=ON -DSMARTHALL_WITH_ONNXRUNTIME=ON \
    && cmake --build /src/build -j"$([ "$BUILD_JOBS" -gt 0 ] && echo "$BUILD_JOBS" || nproc)" \
    && /src/build/vision_tests \
    && strip /src/build/smarthall

# ── stage 2: runtime ─────────────────────────────────────────────────────────
FROM ${BASE} AS runtime
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        python3 ca-certificates curl \
        libopencv-core406t64 libopencv-imgproc406t64 libopencv-imgcodecs406t64 libopencv-videoio406t64 \
        gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-libav \
        intel-media-va-driver \
    && rm -rf /var/lib/apt/lists/*
COPY docker/vendor/dxrt/lib/ /usr/local/lib/
COPY docker/vendor/dxrt/bin/ /usr/local/bin/
RUN ldconfig

# default non-root user (docker-compose.yml runs as the host user who owns ./instance and ./data)
RUN groupadd --system --gid 10001 smarthall \
    && useradd --system --uid 10001 --gid smarthall --home-dir /app --shell /usr/sbin/nologin smarthall \
    && mkdir -p /app/bin /app/instance /app/data /app/models \
    && chown -R smarthall:smarthall /app/instance /app/data

WORKDIR /app
COPY --chmod=0755 docker/entrypoint.sh /usr/local/bin/entrypoint.sh
COPY frontend /app/frontend
COPY --from=build /src/build/smarthall /app/bin/smarthall

ENV SMARTHALL_HOME=/app \
    HOST=0.0.0.0 \
    PORT=5000 \
    DATABASE_PATH=/app/instance/smarthall.db \
    SMARTHALL_DATA=/app/data \
    MODELS_DIR=/app/models \
    FACE_BACKEND=auto \
    DXRT_DYNAMIC_CPU_THREAD=ON \
    HOME=/tmp

USER smarthall
EXPOSE 5000
HEALTHCHECK --interval=30s --timeout=5s --start-period=60s --retries=3 \
    CMD curl -fsS "http://127.0.0.1:${PORT}/healthz" -o /dev/null || exit 1
ENTRYPOINT ["/usr/local/bin/entrypoint.sh"]
CMD ["/app/bin/smarthall", "serve"]
