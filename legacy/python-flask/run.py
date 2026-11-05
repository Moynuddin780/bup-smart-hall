#!/usr/bin/env python3
"""Start BUP Smart Hall:  python run.py   →  http://localhost:5000"""
import os
import signal
import sys

from app import create_app
from app.services import face, cameras, pipelines

app = create_app()

if __name__ == '__main__':
    port = int(os.environ.get('PORT', 5000))
    print('=' * 60)
    print('  BUP Smart Hall — Gate · Dining · Residents')
    print('  Bangladesh University of Professionals')
    print(f"  Face engine : {'InsightFace (' + face.GPU_MODE + ')' if face.INSIGHTFACE_AVAILABLE else 'NOT INSTALLED'}")
    print(f"  FFmpeg      : {cameras.FFMPEG_BIN or 'not found — sudo apt install ffmpeg'}")
    print(f'  Open        : http://localhost:{port}')
    print('=' * 60)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))   # stop cameras cleanly (atexit) on service stop
    if os.environ.get('FLASK_DEBUG') != '1' or os.environ.get('WERKZEUG_RUN_MAIN') == 'true':
        pipelines.start_supervisor(app)          # starts "Always on" cameras, restarts failed ones
    app.run(host='0.0.0.0', port=port, debug=os.environ.get('FLASK_DEBUG') == '1', threaded=True)
