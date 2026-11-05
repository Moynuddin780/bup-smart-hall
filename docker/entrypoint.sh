#!/bin/sh
# Container start: check the volumes, the models and the NPU, then exec the server (CMD).
set -e
cd /app

for d in "$(dirname "$DATABASE_PATH")" "$SMARTHALL_DATA"; do
    mkdir -p "$d" 2>/dev/null || true
    if [ ! -w "$d" ]; then
        echo "[entrypoint] ERROR: $d is not writable by uid $(id -u) — set SMARTHALL_UID/SMARTHALL_GID in .env to the owner of the mounted folder" >&2
        exit 1
    fi
done

det="${DET_MODEL_PATH:-$MODELS_DIR/scrfd-10g_640x640.dxnn}"
rec="${REC_MODEL_PATH:-$MODELS_DIR/arcface_w600k_r50_112x112.dxnn}"
for m in "$det" "$rec"; do
    case "$m" in /*) f="$m" ;; *) f="/app/$m" ;; esac
    if [ ! -s "$f" ]; then
        echo "[entrypoint] WARN: NPU model $f missing — mount ./models (face recognition falls back to the CPU engine if its models are mounted)" >&2
    fi
done

if [ "${FACE_BACKEND:-auto}" != "cpu" ]; then
    if [ ! -e /dev/dxrt0 ]; then
        echo "[entrypoint] WARN: /dev/dxrt0 not passed to the container — no NPU" >&2
    elif ! dxrt-cli -s >/dev/null 2>&1; then
        echo "[entrypoint] WARN: dxrt-cli -s failed — is the dxrtd service running on the host (systemctl status dxrt)?" >&2
    fi
fi

exec "$@"
