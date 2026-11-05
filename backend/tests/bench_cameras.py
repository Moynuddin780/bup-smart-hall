"""
Load benchmark: every camera slot of both halls (12 cameras) runs recognition at once on the face engine.

Each camera replays a student photo at 25 fps through the test frame source, so this measures the
recognition side (detect → track → embed → identify → record) — not video decoding. Prints per-camera
recognition fps and the engine's inference timings, and checks every camera keeps up.

    cd backend && ../.venv/bin/python tests/bench_cameras.py [seconds] [max_fps]
"""
import json
import os
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))
from conftest import SAMPLES, Server, at, login, make_student  # noqa: E402
from test_camera_pipeline import A_DIR, B_DIR, HAVE_ENGINE, photo  # noqa: E402

SLOTS = ['gate_in', 'gate_out', 'dining_1', 'dining_2', 'dining_3', 'dining_4']


def main():
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 30
    if len(sys.argv) > 2:
        os.environ['CAMERA_MAX_FPS'] = sys.argv[2]
    if not HAVE_ENGINE:
        sys.exit('no face engine (NPU models or ONNX models) — nothing to benchmark')
    os.environ['CAMERA_STATS_LOG_S'] = '0'
    with tempfile.TemporaryDirectory() as tmp:
        srv = Server(Path(tmp))
        try:
            for sid, name, src, hall in (('2154901129', 'Moynuddin Al Masum', A_DIR, 'male'),
                                         ('2214881001', 'Hasibur Rahman Siam', B_DIR, 'female')):
                make_student(srv, sid, name, hall=hall)
                dest = srv.data / 'faces' / src
                dest.mkdir(parents=True, exist_ok=True)
                for f in os.listdir(os.path.join(SAMPLES, src)):
                    if f.startswith('img'):
                        (dest / f).write_bytes(Path(SAMPLES, src, f).read_bytes())
            srv.clock(at(13, 15))
            c = srv.client()
            assert c.post('/__test__/camera-source', json={'script': [{'image': photo(A_DIR), 'repeat': 20},
                                                                      {'image': photo(B_DIR), 'repeat': 20}]}).get_json()['ok']
            admin = srv.superadmin()
            for hall in ('male', 'female'):
                for slot in SLOTS:
                    url = f'/gate/{hall}/start/{slot[5:]}' if slot.startswith('gate_') else f'/cameras/dining/{hall}/{slot}/start'
                    assert admin.post(url).get_json()['status'] == 'started', (hall, slot)
            print(f'12 cameras started, warming up 10 s, then measuring {seconds:.0f} s …')
            time.sleep(10)
            h0 = json.load(urllib.request.urlopen(srv.url + '/healthz'))['face_engine']
            t0 = time.time()
            time.sleep(seconds)
            h1 = json.load(urllib.request.urlopen(srv.url + '/healthz'))['face_engine']
            span = time.time() - t0
            rows = []
            for hall in ('male', 'female'):
                for slot in SLOTS:
                    url = f'/gate/{hall}/detections/{slot[5:]}' if slot.startswith('gate_') else f'/cameras/dining/{hall}/{slot}/status'
                    st = admin.get(url).get_json()
                    rows.append((f'{hall}:{slot}', st['state'], st['fps'], st.get('tracks'), st.get('identified'), st['saved']))
            print(f'\nengine: {h1["device"]}')
            det = h1['detections'] - h0['detections']
            emb = h1['embeddings'] - h0['embeddings']
            print(f'  detections  {det / span:6.1f}/s   avg {h1["detect_ms_avg"]} ms (submit → result)')
            print(f'  embeddings  {emb / span:6.1f}/s   avg {h1["embed_batch_ms_avg"]} ms per batch')
            print(f'\n{"camera":18} {"state":8} {"fps":>5} {"tracks":>6} {"known":>5} {"saved":>5}')
            for r in rows:
                print(f'{r[0]:18} {r[1]:8} {r[2]:5} {str(r[3]):>6} {str(r[4]):>5} {r[5]:5}')
            target = float(os.environ.get('CAMERA_MAX_FPS', '10'))
            slow = [r[0] for r in rows if r[2] < 0.8 * target]
            print(f'\ntotal recognition rate {sum(r[2] for r in rows):.1f} fps over 12 cameras (target {target:g} each)')
            print('all cameras keep up' if not slow else f'below 80 % of the target: {", ".join(slow)}')
        finally:
            srv.stop()


if __name__ == '__main__':
    main()
