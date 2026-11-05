#!/bin/bash
# BUP Smart Hall — build (first run) and start the server natively → http://localhost:${PORT:-5000}
# (production: docker compose up -d — see README)
set -e
cd "$(dirname "$0")"
if [ -f .env ]; then set -a; . ./.env; set +a; fi
BIN=backend/build/smarthall
echo "============================================"
echo "   BUP Smart Hall — Gate · Dining · Residents"
echo "============================================"
if [ ! -x "$BIN" ]; then
  echo "[1/3] Building the server (first run takes a few minutes)…"
  scripts/build.sh
fi
if [ ! -f instance/smarthall.db ] && [ -f ../HallGuard_3/hallguard_db.json ]; then
  echo "      First run: importing HallGuard data…"
  "$BIN" import-legacy ../HallGuard_3 || true
fi
echo "[2/3] Preparing face recognition…"
if [ "${FACE_BACKEND:-auto}" = "cpu" ] || [ ! -e /dev/dxrt0 ]; then
  # no DeepX NPU here: the CPU engine needs the ONNX models
  scripts/fetch_models.sh || echo "      ! face models unavailable — cameras will stream without recognition"
fi
echo "[3/3] Starting server → http://localhost:${PORT:-5000}"
exec "$BIN"
