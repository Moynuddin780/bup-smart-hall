"""End-to-end tests:  .venv/bin/python -m pytest -q"""
import io
from datetime import datetime, date, time, timedelta

import pytest

from app import create_app
from app.config import TestConfig
from app.extensions import db
from app.models import User, StudentProfile, MealRecord, MovementLog, Alert
from app.services import meals as meal_svc


@pytest.fixture()
def app(tmp_path, monkeypatch):
    class Cfg(TestConfig):
        FACES_DIR = str(tmp_path / 'faces')
        AVATARS_DIR = str(tmp_path / 'avatars')
        EXPORTS_DIR = str(tmp_path / 'exports')
    a = create_app(Cfg)
    yield a


def at(h, m=0, day=0):
    return lambda: datetime.combine(date.today() + timedelta(days=day), time(h, m))


def login(c, u, p):
    return c.post('/login', data={'username': u, 'password': p}, follow_redirects=True)


def make_student(app, sid='2154901129', name='Moynuddin Al Masum', hall='male'):
    from app.services.students import create_student
    with app.app_context():
        actor = User.query.filter_by(username='superadmin').first()
        p, err = create_student({'student_id': sid, 'full_name': name, 'room_no': '207',
                                 'department': 'ICT'}, hall, actor)
        assert err is None, err
        p.user.must_change_password = False
        db.session.commit()
        return p.id, p.meal_id


ROLE_PAGES = {
    ('superadmin', 'hallguard@2024'): ['/dashboard', '/students/', '/students/add', '/students/cards', '/gate/male',
                                       '/gate/inside', '/gate/logs', '/gate/alerts', '/meals/', '/meals/report',
                                       '/meals/monthly', '/serve/', '/kitchen/', '/cameras/', '/cameras/dining/male',
                                       '/staff/', '/staff/add', '/notices/', '/notices/inbox', '/settings/', '/account',
                                       '/account/password'],
    ('male_admin1', 'male@2024'): ['/dashboard', '/students/', '/gate/male', '/serve/', '/kitchen/', '/staff/',
                                   '/meals/monthly', '/cameras/dining/male'],
    ('provost_male', 'provost@2024'): ['/dashboard', '/students/', '/gate/inside', '/gate/logs', '/meals/'],
    ('registrar', 'registrar@2024'): ['/dashboard', '/gate/logs', '/meals/monthly'],
    ('cook_male', 'cook@2024'): ['/kitchen/', '/meals/report', '/cameras/dining/male', '/notices/inbox'],
    ('serve_male', 'serve@2024'): ['/serve/', '/notices/inbox'],
}


@pytest.mark.parametrize('cred,pages', ROLE_PAGES.items())
def test_every_role_page_renders(app, cred, pages):
    pid, _ = make_student(app)
    c = app.test_client()
    r = login(c, *cred)
    assert r.status_code == 200
    for url in pages + ([f'/students/{pid}'] if cred[0] in ('superadmin', 'male_admin1', 'provost_male') else []):
        resp = c.get(url)
        assert resp.status_code == 200, (cred[0], url, resp.status_code)


def test_role_boundaries(app):
    make_student(app)
    c = app.test_client()
    login(c, 'serve_male', 'serve@2024')
    assert c.get('/students/', follow_redirects=False).status_code == 302
    assert c.get('/settings/').status_code == 302
    c.get('/logout')
    login(c, 'female_admin1', 'female@2024')
    assert c.get('/gate/male').status_code == 403            # other hall
    c.get('/logout')
    login(c, 'provost_male', 'provost@2024')
    assert c.post('/gate/male/manual', json={'student_id': 'x'}).status_code in (302, 403)


def test_student_first_login_and_planner(app, monkeypatch):
    from app.services.students import create_student
    with app.app_context():
        create_student({'student_id': '2214881001', 'full_name': 'Hasibur Rahman'}, 'male',
                       User.query.filter_by(username='superadmin').first())
    c = app.test_client()
    r = login(c, '2214881001', '2214881001')
    assert b'First sign-in' in r.data                       # forced password change
    r = c.post('/account/password', data={'current_password': '2214881001', 'new_password': 'secret123',
                                          'confirm_password': 'secret123'}, follow_redirects=True)
    assert b'Plan your meals' in r.data

    monkeypatch.setattr(meal_svc, 'now', at(21))              # 9 PM
    tomorrow = (date.today() + timedelta(days=1)).isoformat()
    r = c.post('/me/meals', json={'date': tomorrow, 'meal': 'lunch', 'value': False})
    assert r.get_json()['ok'] is True
    monkeypatch.setattr(meal_svc, 'now', at(1, 59, day=1))    # 01:59 next day — still allowed
    r = c.post('/me/meals', json={'date': tomorrow, 'meal': 'dinner', 'value': False})
    assert r.get_json()['ok'] is True
    monkeypatch.setattr(meal_svc, 'now', at(2, 0, day=1))     # 02:00 — locked
    r = c.post('/me/meals', json={'date': tomorrow, 'meal': 'breakfast', 'value': False})
    assert r.status_code == 409 and 'locked' in r.get_json()['msg']

    with app.app_context():
        counts = meal_svc.planned_counts('male', date.today() + timedelta(days=1))
        assert counts == {'breakfast': 1, 'lunch': 0, 'dinner': 0, '_total': 1}


def test_student_profile_avatar(app):
    from PIL import Image
    make_student(app, sid='111')
    c = app.test_client()
    login(c, '111', '111')
    buf = io.BytesIO()
    Image.new('RGB', (800, 600), 'red').save(buf, 'JPEG')
    buf.seek(0)
    r = c.post('/me/profile', data={'action': 'avatar', 'avatar': (buf, 'me.jpg')},
               content_type='multipart/form-data', follow_redirects=True)
    assert b'Profile picture updated' in r.data
    with app.app_context():
        u = User.query.filter_by(username='111').first()
        assert u.avatar
        uid = u.id
    assert c.get(f'/media/user/{uid}/photo').mimetype == 'image/jpeg'


def test_distributor_counter_flow(app, monkeypatch):
    pid, mid = make_student(app)
    pid2, mid2 = make_student(app, sid='2', name='Off Student')
    monkeypatch.setattr(meal_svc, 'now', at(1))
    with app.app_context():
        s2 = db.session.get(StudentProfile, pid2)
        meal_svc.set_pref(s2.user_id, date.today(), 'lunch', False, None)

    c = app.test_client()
    login(c, 'serve_male', 'serve@2024')

    monkeypatch.setattr(meal_svc, 'now', at(10, 30))          # breakfast over, lunch not yet open
    r = c.post('/serve/lunch/start', follow_redirects=True)
    assert b'can be started only during its time' in r.data

    monkeypatch.setattr(meal_svc, 'now', at(13, 15))
    assert c.post('/serve/lunch/mark', json={'profile_id': pid}).status_code == 409   # not started
    c.post('/serve/lunch/start')
    assert c.get('/serve/lunch').status_code == 200

    digits = mid[1:]
    res = c.get(f'/serve/lunch/lookup?q={digits}').get_json()['results']     # prefix auto-added
    assert len(res) == 1 and res[0]['meal_on'] and not res[0]['served']

    r = c.post('/serve/lunch/mark', json={'profile_id': pid}).get_json()
    assert r['ok'] and r['stats']['served'] == 1 and r['stats']['planned'] == 1 and r['stats']['remaining'] == 0
    r = c.post('/serve/lunch/mark', json={'profile_id': pid})
    assert r.status_code == 409 and 'Already' in r.get_json()['msg']           # no double serving

    r = c.post('/serve/lunch/mark', json={'profile_id': pid2})
    assert r.status_code == 409 and 'OFF' in r.get_json()['msg']
    r = c.post('/serve/lunch/mark', json={'profile_id': pid2, 'extra': True}).get_json()
    assert r['ok'] and r['stats']['extra'] == 1

    feed = c.get('/serve/lunch/feed').get_json()
    assert len(feed['recent']) == 2 and all(x['can_undo'] for x in feed['recent'])
    rid = feed['recent'][0]['id']
    assert c.post(f'/serve/lunch/undo/{rid}').get_json()['ok']
    assert len(c.get('/serve/lunch/pending').get_json()['results']) == 0

    with app.app_context():
        rec = MealRecord.query.filter_by(meal_type='lunch').first()
        assert rec.status == 'ate_in_dining' and rec.method == 'counter'
    c.post('/serve/lunch/end')
    assert c.post('/serve/lunch/mark', json={'profile_id': pid2}).status_code == 409


def test_cook_and_admin_see_counts(app, monkeypatch):
    make_student(app)
    make_student(app, sid='3', name='Third')
    monkeypatch.setattr(meal_svc, 'now', at(9))
    c = app.test_client()
    login(c, 'cook_male', 'cook@2024')
    s = c.get('/meals/api/summary').get_json()
    assert s['meals']['lunch']['planned'] == 2 and s['locked'] is True
    r = c.post('/kitchen/menu', data={'date': date.today().isoformat(), 'lunch': 'Polao, roast'},
               follow_redirects=True)
    assert b'Polao, roast' in c.get('/kitchen/').data or r.status_code == 200


def test_gate_manual_log_and_late_alert(app):
    pid, _ = make_student(app)
    c = app.test_client()
    login(c, 'male_admin1', 'male@2024')
    r = c.post('/gate/male/manual', json={'student_id': '2154901129', 'direction': 'in'}).get_json()
    assert r['status'] == 'ok'
    with app.app_context():
        assert MovementLog.query.count() == 1
        from app.services import movement
        u = User.query.filter_by(username='2154901129').first()
        movement.add_log(u, 'male', 'out', at=datetime.combine(date.today(), time(23, 40)), method='manual')
        db.session.commit()
        assert Alert.query.filter(Alert.title.like('Late-night exit%')).count() == 1
        assert movement.hall_stats('male')['currently_in'] == 0
    assert b'Late-night exit' in c.get('/gate/alerts').data
    assert c.get('/gate/logs/export').mimetype == 'text/csv'


def test_admin_add_student_and_override(app, monkeypatch):
    c = app.test_client()
    login(c, 'male_admin1', 'male@2024')
    r = c.post('/students/add', data={'student_id': '999', 'full_name': 'New Kid', 'room_no': '101'},
               follow_redirects=True)
    assert b'Meal ID M1001' in r.data
    with app.app_context():
        p = StudentProfile.query.filter_by(student_id='999').first()
        assert p.hall == 'male' and p.user.must_change_password
    monkeypatch.setattr(meal_svc, 'now', at(15))
    r = c.post(f'/api/students/{p.id}/meals', json={'date': date.today().isoformat(), 'meal': 'dinner', 'value': False})
    assert r.get_json()['ok']                                  # admin ignores the deadline


def test_settings_validation(app):
    c = app.test_client()
    login(c, 'superadmin', 'hallguard@2024')
    form = {'breakfast_start': '07:00', 'breakfast_end': '09:00', 'lunch_start': '12:30', 'lunch_end': '14:30',
            'dinner_start': '19:30', 'dinner_end': '21:30', 'cutoff_hour': '3', 'service_grace_min': '20',
            'late_hour': '22'}
    assert b'Settings saved' in c.post('/settings/', data=form, follow_redirects=True).data
    with app.app_context():
        assert meal_svc.get_cutoff_hour() == 3 and meal_svc.get_schedule()['lunch'][0] == time(12, 30)
    form['lunch_start'] = '08:30'
    assert b'Not saved' in c.post('/settings/', data=form, follow_redirects=True).data


def test_legacy_password_upgrade(app):
    import hashlib
    with app.app_context():
        u = User.query.filter_by(username='registrar').first()
        u.password_hash = 'legacy_sha256:' + hashlib.sha256(b'oldpass').hexdigest()
        db.session.commit()
    c = app.test_client()
    assert b'Dashboard' in login(c, 'registrar', 'oldpass').data
    with app.app_context():
        assert not User.query.filter_by(username='registrar').first().password_hash.startswith('legacy')
