"""
InsightFace engine (shared by gate cameras and dining cameras).

- Only the detection + recognition models are loaded (landmark / age models are
  skipped — they are not needed and would roughly double the CPU cost).
- Per-student embeddings are cached next to the photos (embedding.npy + .sig)
  and rebuilt only when the photo set changes, so starting a camera is fast.
- `gallery_version()` changes whenever photos / students change; running
  cameras notice it and reload their face database without a restart.
"""
import glob
import hashlib
import os
import threading
import warnings

import numpy as np

from app.constants import ALLOWED_IMG

warnings.filterwarnings('ignore', category=FutureWarning, module='insightface')

try:
    import cv2
    CV2_AVAILABLE = True
except ImportError:  # pragma: no cover
    cv2 = None
    CV2_AVAILABLE = False

try:
    import onnxruntime as ort
    ort.set_default_logger_severity(3)
    if 'CUDAExecutionProvider' in ort.get_available_providers():
        PROVIDERS, GPU_MODE = ['CUDAExecutionProvider', 'CPUExecutionProvider'], 'CUDA'
    else:
        PROVIDERS, GPU_MODE = ['CPUExecutionProvider'], 'CPU'
except Exception:  # pragma: no cover
    PROVIDERS, GPU_MODE = ['CPUExecutionProvider'], 'CPU'

try:
    from insightface.app import FaceAnalysis
    from insightface.app.common import Face
    INSIGHTFACE_AVAILABLE = True
except Exception:  # pragma: no cover
    INSIGHTFACE_AVAILABLE = False

MIN_FACE_PX = 20          # faces narrower than this are too small to identify at all
SMALL_FACE_PX = 40        # below this, demand a clearer lead over the 2nd-best student
MARGIN = 0.08             # best match must beat the 2nd best by this much …
SMALL_FACE_MARGIN = 0.15  # … or by this much for small (far-away) faces

_engine = None
_engine_lock = threading.Lock()
_engine_error = None
_version = 0
_version_lock = threading.Lock()
_folder_locks = {}


def get_engine():
    """Load the model once (downloads buffalo_l on first use)."""
    global _engine, _engine_error
    if _engine is not None or not INSIGHTFACE_AVAILABLE:
        return _engine
    with _engine_lock:
        if _engine is None:
            try:
                fa = FaceAnalysis(name='buffalo_l', providers=PROVIDERS,
                                  allowed_modules=['detection', 'recognition'])
                fa.prepare(ctx_id=0, det_size=(320, 320))
                _engine, _engine_error = fa, None
            except Exception as e:  # pragma: no cover
                _engine_error = f'{type(e).__name__}: {e}'
                print(f'[FaceEngine] init failed: {_engine_error}')
    return _engine


def engine_status():
    return {'available': INSIGHTFACE_AVAILABLE, 'loaded': _engine is not None,
            'gpu': GPU_MODE, 'error': _engine_error}


def detect(img, det_size=320):
    """Detect faces at the given detector resolution and compute embeddings.

    Same result as FaceAnalysis.get(), but the detector size can differ per
    camera (close-range gate vs. a wide dining hall view).
    """
    fa = get_engine()
    if fa is None:
        return []
    bboxes, kpss = fa.det_model.detect(img, input_size=(det_size, det_size), max_num=0, metric='default')
    faces = []
    rec = fa.models.get('recognition')
    for i in range(bboxes.shape[0]):
        f = Face(bbox=bboxes[i, :4], kps=None if kpss is None else kpss[i], det_score=float(bboxes[i, 4]))
        f.too_small = (f.bbox[2] - f.bbox[0]) < MIN_FACE_PX
        if rec is not None and not f.too_small and f.kps is not None:
            rec.get(img, f)
        faces.append(f)
    return faces


# ─────────────────────────── gallery versioning ───────────────────────────
def gallery_version():
    return _version


def invalidate():
    """Call after photos / students change; cameras reload their faces."""
    global _version
    with _version_lock:
        _version += 1


# ─────────────────────────── embeddings ───────────────────────────
def _image_files(folder):
    return sorted(f for ext in ALLOWED_IMG for f in glob.glob(os.path.join(folder, f'*.{ext}')))


def _signature(files):
    h = hashlib.sha1(b'v2-det640')       # bump when the embedding method changes
    for f in files:
        st = os.stat(f)
        h.update(f'{os.path.basename(f)}:{st.st_size}:{int(st.st_mtime)}'.encode())
    return h.hexdigest()


def _folder_lock(folder):
    with _version_lock:
        return _folder_locks.setdefault(folder, threading.Lock())


def student_embedding(folder, max_images=10):
    """Average normalised embedding for a face folder (cached on disk)."""
    if not folder or not os.path.isdir(folder):
        return None
    with _folder_lock(folder):
        files = _image_files(folder)[:max_images]
        if not files:
            return None
        sig = _signature(files)
        npy, sig_file = os.path.join(folder, 'embedding.npy'), os.path.join(folder, 'embedding.sig')
        if os.path.isfile(npy) and os.path.isfile(sig_file):
            try:
                with open(sig_file) as fh:
                    if fh.read().strip() == sig:
                        return np.load(npy)
            except Exception:
                pass
        if get_engine() is None or not CV2_AVAILABLE:
            return None
        embs = []
        for f in files:
            img = cv2.imread(f)
            if img is None:
                continue
            faces = [x for x in detect(img, 640) if getattr(x, 'normed_embedding', None) is not None]
            if faces:
                face = max(faces, key=lambda x: (x.bbox[2] - x.bbox[0]) * (x.bbox[3] - x.bbox[1]))
                embs.append(face.normed_embedding)
        if not embs:
            return None
        avg = np.mean(embs, axis=0)
        avg = avg / np.linalg.norm(avg)
        try:
            np.save(npy, avg)
            with open(sig_file, 'w') as fh:
                fh.write(sig)
        except OSError:
            pass
        return avg


class Gallery:
    """Vectorised matcher over a hall's known students."""

    def __init__(self, entries):
        self.entries = entries   # [{'user_id','student_id','name','meal_id'}]
        self.matrix = (np.stack([e.pop('embedding') for e in entries]).astype(np.float32)
                       if entries else np.zeros((0, 512), dtype=np.float32))

    def __len__(self):
        return len(self.entries)

    def match(self, emb, threshold, margin=0.0):
        """(entry | None, best_similarity). A hit must pass the threshold AND beat the
        second-best student by `margin`, so look-alikes are reported as Unknown."""
        if not len(self.entries) or emb is None:
            return None, 0.0
        sims = self.matrix @ emb
        i = int(np.argmax(sims))
        best = float(sims[i])
        second = float(np.partition(sims, -2)[-2]) if len(sims) > 1 else -1.0
        ok = best >= threshold and best - second >= margin
        return (self.entries[i], best) if ok else (None, best)


def build_gallery(profiles, faces_root):
    entries = []
    for p in profiles:
        emb = student_embedding(os.path.join(faces_root, p.face_folder or ''))
        if emb is not None:
            entries.append({'user_id': p.user_id, 'student_id': p.student_id,
                            'name': p.name, 'meal_id': p.meal_id, 'embedding': emb})
    return Gallery(entries)


def warm_student_async(folder):
    """Rebuild a student's embedding in the background, then tell cameras to reload."""
    def _run():
        try:
            student_embedding(folder)
        finally:
            invalidate()
    if INSIGHTFACE_AVAILABLE:
        threading.Thread(target=_run, daemon=True).start()
    else:
        invalidate()
