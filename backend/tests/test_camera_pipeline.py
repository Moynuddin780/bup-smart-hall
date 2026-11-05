"""
Camera pipeline tests with the real face engine and real student photos.

A test frame source (/__test__/camera-source) replays photos as if they came from a camera, so the
full chain (frames → detection → recognition → confirmation → database) runs without RTSP.
test_gstreamer_* drive the real GStreamer pipeline with a generated H.264 video file.
Runs on the DeepX NPU when present (else the CPU engine); skipped without a face engine or sample photos.
"""
import os
import shutil
import subprocess
import time
from datetime import date

import pytest

from conftest import ROOT, SAMPLES, at, login, make_student, set_pref

A_DIR, B_DIR = '2154901129_Moynuddin_Al_Masum', '2214881001_Hasibur_Rahman_Siam'
NPU_MODELS = [os.path.join(ROOT, 'models', m) for m in ('scrfd-10g_640x640.dxnn', 'arcface_w600k_r50_112x112.dxnn')]
ONNX_MODEL = os.path.expanduser('~/.insightface/models/buffalo_l/w600k_r50.onnx')
HAVE_ENGINE = (os.path.exists('/dev/dxrt0') and all(map(os.path.exists, NPU_MODELS))) or os.path.exists(ONNX_MODEL)
pytestmark = pytest.mark.skipif(
    not HAVE_ENGINE or not all(os.path.isdir(os.path.join(SAMPLES, d)) for d in (A_DIR, B_DIR)),
    reason='needs a face engine (DeepX NPU + models/*.dxnn, or the buffalo_l ONNX models) and sample photos in data/faces')


def photo(folder):
    files = sorted(f for f in os.listdir(os.path.join(SAMPLES, folder)) if f.startswith('img'))
    return os.path.join(SAMPLES, folder, files[-1])


@pytest.fixture()
def cam(server):
    for sid, name, src in (('2154901129', 'Moynuddin Al Masum', A_DIR), ('2214881001', 'Hasibur Rahman Siam', B_DIR)):
        make_student(server, sid, name)
        dest = server.data / 'faces' / src
        dest.mkdir(parents=True, exist_ok=True)
        for f in os.listdir(os.path.join(SAMPLES, src)):
            if f.startswith('img'):
                shutil.copy(os.path.join(SAMPLES, src, f), dest)
    return server


def source(server, script=None, error=None):
    body = {'error': error} if error else {'script': [{'image': img, 'repeat': n} for img, n in script]}
    assert server.client().post('/__test__/camera-source', json=body).get_json()['ok']


def admin(server):
    c = server.client()
    login(c, 'male_admin1', 'male@2024')
    return c


def wait_for(fn, timeout=60, step=0.5):
    end = time.time() + timeout
    while time.time() < end:
        v = fn()
        if v:
            return v
        time.sleep(step)
    return fn()


def uid(server, sid):
    return server.sql('SELECT id FROM users WHERE username = ?', sid)[0]['id']


def count(server, table):
    return server.sql(f'SELECT COUNT(*) n FROM {table}')[0]['n']


def test_dining_camera_records_who_came_and_who_came_without_meal(cam):
    cam.clock(at(13, 15))                                      # lunch time
    a_uid, b_uid = uid(cam, '2154901129'), uid(cam, '2214881001')
    set_pref(cam, b_uid, date.today(), 'lunch', False)        # B: lunch OFF
    source(cam, [(photo(A_DIR), 15), (None, 5), (photo(B_DIR), 15), (None, 5)])
    c = admin(cam)
    assert c.post('/cameras/dining/male/dining_1/start').get_json()['status'] == 'started'

    st = wait_for(lambda: (lambda d: d if len(d['detections']) >= 2 else None)(
        c.get('/cameras/dining/male/dining_1/status').get_json()), timeout=90)
    assert st and st['state'] == 'live' and st['gallery'] == 2
    results = {d['student_id']: d for d in st['detections']}
    assert results['2154901129']['kind'] == 'ok' and 'meal ON' in results['2154901129']['result']
    assert results['2214881001']['kind'] == 'bad' and 'NO MEAL' in results['2214881001']['result']

    visits = {r['user_id']: r for r in cam.sql('SELECT * FROM dining_visits')}
    assert visits[a_uid]['entitled'] == 1 and visits[a_uid]['meal_type'] == 'lunch'
    assert visits[b_uid]['entitled'] == 0                     # came without a meal → flagged
    assert cam.sql("SELECT COUNT(*) n FROM alerts WHERE kind = 'dining' AND user_id = ?", b_uid)[0]['n'] == 1
    assert count(cam, 'meal_records') == 0                    # the camera never marks "served"
    today = c.get('/cameras/dining/male/today').get_json()
    assert today['seen'] == 2 and today['no_meal_count'] == 1
    assert [x['name'] for x in today['no_meal']] == ['Hasibur Rahman Siam']

    time.sleep(3)                                             # keeps seeing them: still one visit each
    assert count(cam, 'dining_visits') == 2

    rep = c.get('/meals/report?meal=lunch').text
    assert 'Came WITHOUT meal' in rep and 'Hasibur Rahman Siam' in rep and 'Came to eat' in rep

    d = cam.client()                                          # the counter is not blocked by the camera sighting
    login(d, 'serve_male', 'serve@2024')
    d.post('/serve/lunch/start')
    res = d.get('/serve/lunch/lookup?q=1001').get_json()['results'][0]
    assert res['served'] is False and res['seen_at']
    pid = cam.sql("SELECT id FROM student_profiles WHERE student_id = '2154901129'")[0]['id']
    assert d.post('/serve/lunch/mark', json={'profile_id': pid}).get_json()['ok']

    r = c.post('/cameras/dining/male/dining_1/stop').get_json()
    assert r['status'] == 'stopped' and r['recognised'] == 2


def test_dining_camera_started_before_meal_records_once_meal_begins(cam):
    cam.clock(at(12, 0))                                      # before the lunch window (13:00 − 30 min)
    source(cam, [(photo(A_DIR), 10)])
    c = admin(cam)
    c.post('/cameras/dining/male/dining_2/start')
    st = wait_for(lambda: (lambda d: d if d['detections'] else None)(
        c.get('/cameras/dining/male/dining_2/status').get_json()), timeout=90)
    assert st['detections'][0]['kind'] == 'muted' and 'Outside meal time' in st['detections'][0]['result']
    assert count(cam, 'dining_visits') == 0
    cam.clock(at(13, 5))                                      # lunch starts — same session keeps running
    assert wait_for(lambda: count(cam, 'dining_visits'), timeout=30)
    v = cam.sql('SELECT * FROM dining_visits')[0]
    assert v['meal_type'] == 'lunch' and v['entitled'] == 1
    c.post('/cameras/dining/male/dining_2/stop')


def test_gate_camera_saves_immediately_and_rearms(cam):
    cam.client().post('/__test__/gate-rearm', json={'seconds': 2})
    source(cam, [(photo(A_DIR), 12), (None, 90)])            # ~0.5 s face, ~3.6 s empty
    c = admin(cam)
    assert c.post('/gate/male/start/in').get_json()['status'] == 'started'
    assert wait_for(lambda: count(cam, 'movement_logs') >= 1, timeout=90)   # saved while still running
    assert wait_for(lambda: count(cam, 'movement_logs') >= 2, timeout=30)   # came back after > re-arm time
    st = c.get('/gate/male/detections/in').get_json()
    assert st['saved'] >= 2 and all(d['result'] == 'Entry saved' for d in st['detections'])
    assert {r['direction'] for r in cam.sql('SELECT direction FROM movement_logs')} == {'in'}
    r = c.post('/gate/male/stop/in').get_json()
    assert r['status'] == 'stopped' and r['saved'] >= 2


def test_camera_error_is_reported_clearly(cam):
    source(cam, error='Wrong camera username or password (401 Unauthorized).')
    c = admin(cam)
    c.post('/gate/male/start/out')
    st = wait_for(lambda: (lambda d: d if d['state'] == 'error' else None)(
        c.get('/gate/male/detections/out').get_json()), timeout=30)
    assert st and '401' in st['error']


def test_always_on_supervisor_starts_and_stops(cam):
    source(cam, [(None, 5)])
    cam.exec("UPDATE camera_configs SET url = 'rtsp://example/stream', enabled = 1 WHERE hall = 'male' AND slot = 'dining_3'")
    s = cam.client().post('/__test__/supervise').get_json()['sessions']
    assert s['male:dining_3']['auto'] and s['male:dining_3']['alive']
    cam.exec("UPDATE camera_configs SET enabled = 0 WHERE hall = 'male' AND slot = 'dining_3'")
    assert 'male:dining_3' not in cam.client().post('/__test__/supervise').get_json()['sessions']


def test_camera_runs_the_chosen_stream_at_the_chosen_resolution(cam):
    source(cam, [(None, 5)])                                   # 960×540 frames
    c = admin(cam)
    url = 'rtsp://admin:pw@192.168.68.101:554/Streaming/Channels/101'
    c.post('/cameras/api/config', json={'male': {'gate_in': {'url': url, 'enabled': False, 'stream': 'sub', 'resolution': '640x360'}}})
    assert c.post('/gate/male/start/in').get_json()['status'] == 'started'
    st = wait_for(lambda: (lambda d: d if d['state'] == 'live' else None)(c.get('/gate/male/detections/in').get_json()), timeout=30)
    assert st and st['info'] == 'TEST 960×540 → 640×360'
    opened = cam.client().get('/__test__/camera-source').get_json()
    assert opened['url'] == url[:-3] + '102' and (opened['width'], opened['height']) == (640, 360)
    sub = c.get('/cameras/api/config').get_json()['male']['gate_in']['sub']   # learned from the running camera
    assert sub['size'] == '960x540' and [r['value'] for r in sub['resolutions']][:3] == ['960x540', '854x480', '640x360']

    r = c.post('/cameras/api/config', json={'male': {'gate_in': {'url': url, 'stream': 'sub', 'resolution': ''}}}).get_json()
    assert r['restarted'] == 1                                 # back to "Auto" → restarted, scaled to ≤ 1280 px
    opened = wait_for(lambda: (lambda o: o if o['width'] == 0 else None)(cam.client().get('/__test__/camera-source').get_json()))
    assert opened and opened['max_width'] == 1280
    c.post('/gate/male/stop/in')


def test_mask_and_explain(server):
    c = admin(server)
    url = 'rtsp://admin:L21D9DA6@192.168.0.101:554/cam/realmonitor?channel=1&subtype=0'
    c.post('/cameras/api/config', json={'male': {'dining_4': {'url': url, 'enabled': False}}})
    st = c.get('/cameras/dining/male/dining_4/status').get_json()
    assert st['configured_source'] == 'rtsp://admin:•••@192.168.0.101:554/cam/realmonitor?channel=1&subtype=0'
    r = c.post('/cameras/api/test', json={'url': 'rtsp://user:pw@127.0.0.1:9/stream1'}).get_json()   # nothing listens on :9
    assert r['ok'] is False and 'refused' in r['msg']


# ─────────────────────────── real GStreamer pipeline ───────────────────────────
@pytest.fixture()
def video(tmp_path):
    if not shutil.which('gst-launch-1.0'):
        pytest.skip('gst-launch-1.0 not installed')
    from PIL import Image
    img = Image.open(photo(A_DIR)).convert('RGB')
    img = img.resize((1280, int(img.height * 1280 / img.width) // 2 * 2))
    blank = Image.new('RGB', img.size, (90, 90, 90))
    for i in range(60):
        (img if i < 40 else blank).save(tmp_path / f'f{i:03d}.jpg')
    out = tmp_path / 'clip.mp4'
    src = ['gst-launch-1.0', '-q', 'multifilesrc', f'location={tmp_path}/f%03d.jpg', 'index=0', 'stop-index=59',
           'caps=image/jpeg,framerate=20/1', '!', 'jpegdec', '!', 'videoconvert', '!']
    tail = ['!', 'h264parse', '!', 'video/x-h264,stream-format=avc,alignment=au', '!', 'mp4mux', '!', 'filesink', f'location={out}']
    encoders = [['x264enc', 'speed-preset=ultrafast'],                       # gstreamer1.0-plugins-ugly
                ['video/x-raw,format=NV12', '!', 'vah264enc'],               # Intel iGPU (VA-API)
                ['openh264enc']]
    for enc in encoders:
        if subprocess.run(src + enc + tail, capture_output=True, timeout=120).returncode == 0 and out.exists() and out.stat().st_size:
            return str(out)
    pytest.skip('could not encode a test video (no x264enc / vah264enc / openh264enc, or mp4mux missing)')


def test_gstreamer_file_stream_is_decoded_scaled_and_recognised(cam, video):
    cam.clock(at(13, 15))
    c = admin(cam)
    r = c.post('/cameras/api/test', json={'url': video}).get_json()
    assert r['ok'] and 'H264' in r['msg']
    c.post('/cameras/api/config', json={'male': {'gate_in': {'url': video, 'enabled': False}}})
    assert c.post('/gate/male/start/in').get_json()['status'] == 'started'
    assert wait_for(lambda: count(cam, 'movement_logs') >= 1, timeout=90)
    st = c.get('/gate/male/detections/in').get_json()
    assert st['state'] == 'live' and st['detections'][0]['student_id'] == '2154901129'
    assert st['detections'][0]['confidence'] > 0.6
    assert wait_for(lambda: c.get('/gate/male/detections/in').get_json()['fps'] > 0, timeout=20)   # needs ≥ 3 analysed frames
    c.post('/gate/male/stop/in')


def test_gstreamer_runs_at_the_chosen_resolution(cam, video):
    c = admin(cam)
    r = c.post('/cameras/api/test', json={'url': video, 'stream': 'main'}).get_json()
    assert r['ok'] and r['size'].startswith('1280x') and len(r['resolutions']) >= 3
    assert r['resolutions'][0]['label'].endswith('(camera native)')
    pick = r['resolutions'][1]['value']
    w, h = pick.split('x')
    r = c.post('/cameras/api/test', json={'url': video, 'stream': 'main', 'resolution': pick}).get_json()
    assert r['ok'] and r['msg'].endswith(f'→ {w}×{h}).')
    c.post('/cameras/api/config', json={'male': {'gate_in': {'url': video, 'enabled': False, 'stream': 'main', 'resolution': pick}}})
    assert c.post('/gate/male/start/in').get_json()['status'] == 'started'
    st = wait_for(lambda: (lambda d: d if d['state'] == 'live' and d['info'].endswith(f'→ {w}×{h}') else None)(
        c.get('/gate/male/detections/in').get_json()), timeout=60)
    assert st, c.get('/gate/male/detections/in').get_json()
    c.post('/gate/male/stop/in')
