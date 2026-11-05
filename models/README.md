# NPU models

The server loads these two DXNN models (paths: `DET_MODEL_PATH`, `REC_MODEL_PATH`). They are binaries and are
not kept in version control; copy them here (or mount another folder at `/app/models` in Docker).

| File | Model | Input → output | SHA-256 |
|---|---|---|---|
| `scrfd-10g_640x640.dxnn` | SCRFD-10G face detector (DeepX model zoo) | NHWC uint8 640×640×3 → score/bbox/kps × strides 8/16/32 | `8191cdef189288a04c8c7173ab99f96f66adf15804da01cef506e623f4bbccb3` |
| `arcface_w600k_r50_112x112.dxnn` | InsightFace buffalo_l `w600k_r50` (ArcFace ResNet-50, WebFace600K) | NHWC uint8 112×112×3 aligned RGB crop → 512-d | `2cda5d6e14afe476da5f23026cca29bae536e3f4024e195044f1d4529e9c03e4` |

```bash
sha256sum models/*.dxnn      # compare with the table before deploying
```

## Recognition model

`arcface_w600k_r50_112x112.dxnn` was compiled with **DX-COM 2.4.0**. DX-COM 2.3.0 (shipped with DX-AS 2.3)
mis-compiles this network: the first layers are correct, but every residual `Add` loses a little of the signal and
after 24 blocks every face gets nearly the same embedding. DeepX's own model zoo is built with 2.4.0 as well.

Measured with the C++ engine on 133 enrolled students / 1907 photos (BUP ICT batches):

| | previous (MS1M iResNet100) | **w600k_r50** |
|---|---|---|
| correct student ranked first | 99.5 % | **99.9 %** |
| non-enrolled person accepted at threshold 0.45 | 5.0 % | **0.0 %** |
| NPU time per face | 14.7 ms | **11.1 ms** |
| INT8 vs FP32 cosine | – | 0.990 |

The server's default threshold for this model is **0.42**: non-enrolled people stay under 1 % and blurred CCTV faces
are still accepted. These numbers come from enrollment photos; check them on your own CCTV footage.

The whole recipe (crops, calibration, compile, evaluation report) is in `tools/model_convert/README.md`.
InsightFace's pretrained models are licensed for non-commercial research; clear the licence before selling a
product that ships them, or train/obtain a commercially licensed recognition model and compile it the same way.

## Changing the model

Put the new `.dxnn` here, point `REC_MODEL_PATH` at it (and `SIM_THRESHOLD` at its measured threshold), restart.
Every student's face template is rebuilt automatically in the background (the template signature includes the
model). To go back, point `REC_MODEL_PATH` at the old file and restart.

## CPU fallback

Without the NPU (`FACE_BACKEND=cpu`, or no `/dev/dxrt0`), the server runs `det_10g.onnx` + `w600k_r50.onnx` from
`FACE_MODELS_DIR` on ONNX Runtime — `scripts/fetch_models.sh` downloads them (~280 MB).
