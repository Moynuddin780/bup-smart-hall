"""
Camera pipeline tests with the real face engine and real student photos.

A fake capture replays photos as if they came from a camera, so the full chain
(frames → detection → recognition → confirmation → database) runs without RTSP.
Skipped automatically when InsightFace or the sample photos are not available.
"""
import os
import shutil
import time
from datetime import datetime, date, time as dtime

import pytest

from app import create_app
from app.config import TestConfig
from app.extensions import db
from app.models import (User, StudentProfile, DiningVisit, MovementLog, Alert, CameraConfig, MealRecord)
from app.services import cameras, face, meals as meal_svc, pipelines

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SAMPLES = os.path.join(ROOT, 'data', 'faces')
A_DIR, B_DIR = '2154901129_Moynuddin_Al_Masum', '2214881001_Hasibur_Rahman_Siam'

pytestmark = pytest.mark.skipif(
    not face.INSIGHTFACE_AVAILABLE or not all(os.path.isdir(os.path.join(SAMPLES, d)) for d in (A_DIR, B_DIR)),
    reason='needs InsightFace and sample student photos in data/faces')


class FakeCapture:
    """Behaves like cv2.VideoCapture; plays a script of (frame, repeat) forever."""

    def __init__(self, script):
        self.frames = [f for f, n in script for _ in range(n)]
        self.i, self.open = 0, True

    def isOpened(self):
        return self.open

    def read(self):
        time.sleep(0.04)
        if not self.open:
            return False, None
        f = self.frames[self.i % len(self.frames)]
        self.i += 1
        return True, f

    def release(self):
        self.open = False


def photo(folder):
    import cv2
    path = os.path.join(SAMPLES, folder, sorted(f for f in os.listdir(os.path.join(SAMPLES, folder)) if f.startswith('img'))[-1])
    img = cv2.imread(path)
    return cv2.resize(img, (960, int(img.shape[0] * 960 / img.shape[1])))


def blank():
    import numpy as np
    return np.full((540, 960, 3), 90, dtype='uint8')


@pytest.fixture()
def app(tmp_path, monkeypatch):
    class Cfg(TestConfig):
        SQLALCHEMY_DATABASE_URI = f'sqlite:///{tmp_path / "t.db"}'
        FACES_DIR = str(tmp_path / 'faces')
        AVATARS_DIR = str(tmp_path / 'avatars')
        EXPORTS_DIR = str(tmp_path / 'exports')
    a = create_app(Cfg)
    from app.services.students import create_student, face_dir
    with a.app_context():
        actor = User.query.filter_by(username='superadmin').first()
        for sid, name, src in (('2154901129', 'Moynuddin Al Masum', A_DIR), ('2214881001', 'Hasibur Rahman Siam', B_DIR)):
            p, err = create_student({'student_id': sid, 'full_name': name}, 'male', actor)
            assert err is None
            p.user.must_change_password = False
            dest = face_dir(p, create=True)
            for f in os.listdir(os.path.join(SAMPLES, src)):
                if f.startswith('img'):
                    shutil.copy(os.path.join(SAMPLES, src, f), dest)
        db.session.commit()
    yield a
    cameras.stop_all()


def at(h, m=0):
    return lambda: datetime.combine(date.today(), dtime(h, m))


def admin(app):
    c = app.test_client()
    c.post('/login', data={'username': 'male_admin1', 'password': 'male@2024'})
    return c


def wait_for(fn, timeout=60, step=0.5):
    end = time.time() + timeout
    while time.time() < end:
        v = fn()
        if v:
            return v
        time.sleep(step)
    return fn()


def uid(app, sid):
    with app.app_context():
        return User.query.filter_by(username=sid).first().id


def test_dining_camera_records_who_came_and_who_came_without_meal(app, monkeypatch):
    monkeypatch.setattr(meal_svc, 'now', at(13, 15))             # lunch time
    a_uid, b_uid = uid(app, '2154901129'), uid(app, '2214881001')
    with app.app_context():
        meal_svc.set_pref(b_uid, date.today(), 'lunch', False, None, enforce_cutoff=False)   # B: lunch OFF
    monkeypatch.setattr(cameras, 'open_capture',
                        lambda url, *a: (FakeCapture([(photo(A_DIR), 15), (blank(), 5), (photo(B_DIR), 15), (blank(), 5)]), None))
    c = admin(app)
    assert c.post('/cameras/dining/male/dining_1/start').get_json()['status'] == 'started'

    st = wait_for(lambda: (lambda d: d if len(d['detections']) >= 2 else None)(
        c.get('/cameras/dining/male/dining_1/status').get_json()), timeout=90)
    assert st and st['state'] == 'live' and st['gallery'] == 2
    results = {d['student_id']: d for d in st['detections']}
    assert results['2154901129']['kind'] == 'ok' and 'meal ON' in results['2154901129']['result']
    assert results['2214881001']['kind'] == 'bad' and 'NO MEAL' in results['2214881001']['result']

    with app.app_context():
        visits = {v.user_id: v for v in DiningVisit.query.all()}
        assert visits[a_uid].entitled is True and visits[a_uid].meal_type == 'lunch'
        assert visits[b_uid].entitled is False                     # came without a meal → flagged
        assert Alert.query.filter_by(kind='dining', user_id=b_uid).count() == 1
        assert MealRecord.query.count() == 0                       # the camera never marks "served"
        s = meal_svc.day_summary('male', date.today())
        lunch = next(m for m in s['meals'] if m['key'] == 'lunch')
        assert lunch['seen'] == 2 and lunch['no_meal'] == 1 and lunch['served'] == 0

    time.sleep(3)                                                  # keeps seeing them: still one visit each
    with app.app_context():
        assert DiningVisit.query.count() == 2

    rep = c.get('/meals/report?meal=lunch').data.decode()
    assert 'Came WITHOUT meal' in rep and 'Hasibur Rahman Siam' in rep and 'Came to eat' in rep
    today = c.get('/cameras/dining/male/today').get_json()
    assert [x['name'] for x in today['no_meal']] == ['Hasibur Rahman Siam']

    # the counter is not blocked by the camera sighting
    d = app.test_client()
    d.post('/login', data={'username': 'serve_male', 'password': 'serve@2024'})
    d.post('/serve/lunch/start')
    res = d.get('/serve/lunch/lookup?q=1001').get_json()['results'][0]
    assert res['served'] is False and res['seen_at']
    with app.app_context():
        pid = StudentProfile.query.filter_by(student_id='2154901129').first().id
    assert d.post('/serve/lunch/mark', json={'profile_id': pid}).get_json()['ok']

    r = c.post('/cameras/dining/male/dining_1/stop').get_json()
    assert r['status'] == 'stopped' and r['recognised'] == 2


def test_dining_camera_started_before_meal_records_once_meal_begins(app, monkeypatch):
    clock = {'now': at(12, 0)}                                     # before the lunch window (13:00 − 30 min)
    monkeypatch.setattr(meal_svc, 'now', lambda: clock['now']())
    monkeypatch.setattr(cameras, 'open_capture', lambda url, *a: (FakeCapture([(photo(A_DIR), 10)]), None))
    c = admin(app)
    c.post('/cameras/dining/male/dining_2/start')
    st = wait_for(lambda: (lambda d: d if d['detections'] else None)(
        c.get('/cameras/dining/male/dining_2/status').get_json()), timeout=90)
    assert st['detections'][0]['kind'] == 'muted' and 'Outside meal time' in st['detections'][0]['result']
    with app.app_context():
        assert DiningVisit.query.count() == 0
    clock['now'] = at(13, 5)                                       # lunch starts — same session keeps running
    assert wait_for(lambda: _visit_count(app), timeout=30)
    with app.app_context():
        v = DiningVisit.query.one()
        assert v.meal_type == 'lunch' and v.entitled


def _visit_count(app):
    with app.app_context():
        return DiningVisit.query.count()


def test_gate_camera_saves_immediately_and_rearms(app, monkeypatch):
    monkeypatch.setattr(pipelines, 'GATE_REARM_SECONDS', 2)
    monkeypatch.setattr(cameras, 'open_capture',
                        lambda url, *a: (FakeCapture([(photo(A_DIR), 12), (blank(), 90)]), None))   # ~0.5 s face, ~3.6 s empty
    c = admin(app)
    assert c.post('/gate/male/start/in').get_json()['status'] == 'started'
    assert wait_for(lambda: _log_count(app) >= 1, timeout=90)     # saved while still running — no "Stop & Save" needed
    assert wait_for(lambda: _log_count(app) >= 2, timeout=30)     # came back after > re-arm time → new entry
    st = c.get('/gate/male/detections/in').get_json()
    assert st['saved'] >= 2 and all(d['result'] == 'Entry saved' for d in st['detections'])
    with app.app_context():
        assert {l.direction for l in MovementLog.query.all()} == {'in'}
    r = c.post('/gate/male/stop/in').get_json()
    assert r['status'] == 'stopped' and r['saved'] >= 2


def _log_count(app):
    with app.app_context():
        return MovementLog.query.count()


def test_camera_error_is_reported_clearly(app, monkeypatch):
    monkeypatch.setattr(cameras, 'open_capture', lambda url, *a: (None, 'Wrong camera username or password (401 Unauthorized).'))
    c = admin(app)
    c.post('/gate/male/start/out')
    st = wait_for(lambda: (lambda d: d if d['state'] == 'error' else None)(
        c.get('/gate/male/detections/out').get_json()), timeout=30)
    assert st and '401' in st['error']


def test_always_on_supervisor_starts_and_stops(app, monkeypatch):
    monkeypatch.setattr(cameras, 'open_capture', lambda url, *a: (FakeCapture([(blank(), 5)]), None))
    with app.app_context():
        cfg = CameraConfig.query.filter_by(hall='male', slot='dining_3').first()
        cfg.url, cfg.enabled = 'rtsp://example/stream', True
        db.session.commit()
        state = {}
        pipelines.supervise_once(app, state)
        s = cameras.get('male:dining_3')
        assert s and s.auto and s.alive()
        cfg.enabled = False
        db.session.commit()
        pipelines.supervise_once(app, state)
        assert cameras.get('male:dining_3') is None


def test_mask_and_explain():
    assert cameras.mask_url('rtsp://admin:L21D9DA6@192.168.0.101:554/cam/realmonitor?channel=1&subtype=0') == \
        'rtsp://admin:•••@192.168.0.101:554/cam/realmonitor?channel=1&subtype=0'
    assert '401' in cameras.explain('method DESCRIBE failed: 401 Unauthorized')
    assert 'refused' in cameras.explain('Connection to tcp://10.0.0.5:554 failed: Connection refused')
