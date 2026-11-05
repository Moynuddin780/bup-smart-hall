#!/bin/bash
# Compare the C++ server with the legacy Python app, page by page and action by action.
#   legacy/parity/check.sh            (needs .venv with the legacy requirements, and a built backend)
# Both servers start from copies of instance/smarthall.db (+ seed.py) with private data folders.
set -e
R="$(cd "$(dirname "$0")/../.." && pwd)"; P="$R/legacy/parity"; W="$(mktemp -d)"
trap 'fuser -k 5401/tcp 5402/tcp >/dev/null 2>&1 || true; rm -rf "$W"' EXIT
cp "$R/instance/smarthall.db" "$W/base.db"
"$R/.venv/bin/python" "$P/seed.py" "$W/base.db"
run() {   # $1 = script
  fuser -k 5401/tcp 5402/tcp >/dev/null 2>&1 || true; sleep 1
  for x in py cpp; do rm -f "$W/$x.db-wal" "$W/$x.db-shm"; cp "$W/base.db" "$W/$x.db"; rm -rf "$W/data_$x"; mkdir -p "$W/data_$x/attachments"; cp -r "$R/data/faces" "$R/data/avatars" "$W/data_$x/" 2>/dev/null || true; done
  (DATABASE_URL="sqlite:///$W/py.db" "$R/.venv/bin/python" "$P/serve_legacy.py" "$W/data_py" > "$W/py.log" 2>&1 &)
  (cd "$W" && DATABASE_PATH="$W/cpp.db" SMARTHALL_DATA="$W/data_cpp" PORT=5402 "$R/backend/build/smarthall" > "$W/cpp.log" 2>&1 &)
  for p in 5401 5402; do for i in $(seq 1 80); do curl -s -o /dev/null "http://127.0.0.1:$p/login" && break; sleep 0.5; done; done
  "$R/.venv/bin/python" "$P/$1" "$W/base.db" | tail -40
}
echo "── pages (GET) ──";   run pages.py
echo "── actions (POST) ──"; run mutate.py
