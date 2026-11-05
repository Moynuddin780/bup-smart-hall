#!/usr/bin/env bash
# Download the InsightFace buffalo_l models (≈280 MB) into ~/.insightface/models/buffalo_l
# (or $FACE_MODELS_DIR). Only det_10g.onnx and w600k_r50.onnx are used.
set -euo pipefail
DEST="${FACE_MODELS_DIR:-$HOME/.insightface/models/buffalo_l}"
if [ -f "$DEST/det_10g.onnx" ] && [ -f "$DEST/w600k_r50.onnx" ]; then echo "Face models already in $DEST"; exit 0; fi
mkdir -p "$DEST"
tmp="$(mktemp -d)"
echo "• downloading buffalo_l.zip"
curl -fL --progress-bar https://github.com/deepinsight/insightface/releases/download/v0.7/buffalo_l.zip -o "$tmp/buffalo_l.zip"
python3 - "$tmp/buffalo_l.zip" "$DEST" <<'PY'
import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
for n in z.namelist():
    if n.endswith(('det_10g.onnx', 'w600k_r50.onnx')):
        with open(os.path.join(sys.argv[2], os.path.basename(n)), 'wb') as f:
            f.write(z.read(n))
PY
rm -rf "$tmp"
echo "Face models ready in $DEST"
