"""
Load the face model (downloads ~280 MB on first run) and build every student's
face embedding, so cameras start recognising immediately.

  python -m scripts.warm_faces
"""
import os
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)


def run():
    from app import create_app
    from app.models import StudentProfile
    from app.services import face

    if not face.INSIGHTFACE_AVAILABLE:
        print('✗ InsightFace is not installed — face recognition is unavailable.')
        return 1
    app = create_app()
    t = time.time()
    if face.get_engine() is None:
        print(f"✗ Face model failed to load: {face.engine_status()['error']}")
        return 1
    with app.app_context():
        ready, missing = 0, []
        for p in StudentProfile.query.all():
            emb = face.student_embedding(os.path.join(app.config['FACES_DIR'], p.face_folder or ''))
            if emb is None:
                missing.append(f'{p.meal_id} {p.name}')
            else:
                ready += 1
    print(f'✓ Face model ready ({face.GPU_MODE}) — {ready} student(s) ready for recognition ({time.time() - t:.0f}s)')
    if missing:
        print(f'  ! No usable face photo yet: {", ".join(missing[:10])}' + (' …' if len(missing) > 10 else ''))
    return 0


if __name__ == '__main__':
    sys.exit(run())
