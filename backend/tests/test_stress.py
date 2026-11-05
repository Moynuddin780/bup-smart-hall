"""Concurrency: cameras running while many clients poll status, stream MJPEG and load pages."""
import os
import threading
import time
import urllib.request

import pytest

from conftest import SAMPLES, at, login
from test_camera_pipeline import A_DIR, HAVE_ENGINE, cam, photo, source  # noqa: F401  (cam fixture)

pytestmark = pytest.mark.skipif(not HAVE_ENGINE or not os.path.isdir(os.path.join(SAMPLES, A_DIR)),
                                reason='needs a face engine and sample photos')


def test_cameras_status_streams_and_pages_under_load(cam):
    cam.clock(at(13, 15))
    source(cam, [(photo(A_DIR), 10), (None, 10)])
    c = cam.client()
    login(c, 'male_admin1', 'male@2024')
    for slot in ('dining_1', 'dining_2'):
        assert c.post(f'/cameras/dining/male/{slot}/start').get_json()['status'] == 'started'
    c.post('/gate/male/start/in')
    cookie = '; '.join(f'{k.name}={k.value}' for k in c.jar)
    errors, counts = [], {'status': 0, 'mjpeg_frames': 0, 'pages': 0}
    stop = time.time() + 15

    def poll(path):
        while time.time() < stop:
            try:
                r = c.get(path)
                assert r.status_code == 200, (path, r.status_code)
                counts['status' if 'status' in path or 'detections' in path else 'pages'] += 1
            except Exception as e:
                errors.append(repr(e))
                return

    def stream(path):
        try:
            req = urllib.request.Request(cam.url + path, headers={'Cookie': cookie})
            resp = urllib.request.urlopen(req, timeout=20)
            buf = b''
            while time.time() < stop:
                chunk = resp.read1(65536)
                if not chunk:
                    break
                buf += chunk
                counts['mjpeg_frames'] += chunk.count(b'--frame')
            resp.close()
        except Exception as e:
            errors.append(repr(e))

    threads = [threading.Thread(target=poll, args=(p,)) for p in
               ['/cameras/dining/male/dining_1/status', '/cameras/dining/male/dining_2/status', '/gate/male/detections/in',
                '/cameras/api/status', '/dashboard', '/meals/report?meal=lunch', '/cameras/dining/male/today']]
    threads += [threading.Thread(target=stream, args=(p,)) for p in
                ['/cameras/dining/male/dining_1/feed', '/cameras/dining/male/dining_2/feed', '/gate/male/feed/in',
                 '/cameras/dining/male/dining_1/feed']]
    for t in threads:
        t.start()
    for t in threads:
        t.join(40)
    assert not errors, errors[:3]
    assert not any(t.is_alive() for t in threads), 'a request hung'
    assert counts['status'] > 50 and counts['pages'] > 20 and counts['mjpeg_frames'] > 40, counts
    for slot in ('dining_1', 'dining_2'):
        assert c.post(f'/cameras/dining/male/{slot}/stop').get_json()['status'] == 'stopped'
    assert c.post('/gate/male/stop/in').get_json()['status'] == 'stopped'
    assert cam.proc.poll() is None                       # still running, no crash
