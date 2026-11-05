"""End-to-end tests of the core app (ported from the Python suite)."""
import hashlib
import io
from datetime import date, datetime, time, timedelta

import pytest

from conftest import at, login, make_student, set_pref

ROLE_PAGES = {
    ('superadmin', 'hallguard@2024'): ['/dashboard', '/students/', '/students/add', '/students/cards', '/gate/male',
                                       '/gate/inside', '/gate/logs', '/gate/alerts', '/meals/', '/meals/report',
                                       '/meals/monthly', '/serve/', '/kitchen/', '/cameras/', '/cameras/dining/male',
                                       '/staff/', '/staff/add', '/notices/', '/notices/inbox', '/settings/', '/account',
                                       '/account/password', '/complaints/', '/board/', '/board/new', '/billing/', '/billing/bills'],
    ('male_admin1', 'male@2024'): ['/dashboard', '/students/', '/gate/male', '/serve/', '/kitchen/', '/staff/', '/routine/male',
                                   '/meals/monthly', '/cameras/dining/male', '/complaints/', '/billing/'],
    ('provost_male', 'provost@2024'): ['/dashboard', '/students/', '/gate/inside', '/gate/logs', '/meals/', '/board/new'],
    ('registrar', 'registrar@2024'): ['/dashboard', '/gate/logs', '/meals/monthly', '/billing/bills'],
    ('cook_male', 'cook@2024'): ['/kitchen/', '/notices/inbox', '/board/'],
    ('serve_male', 'serve@2024'): ['/serve/', '/notices/inbox', '/board/'],
}


@pytest.mark.parametrize('cred,pages', ROLE_PAGES.items(), ids=[k[0] for k in ROLE_PAGES])
def test_every_role_page_renders(server, cred, pages):
    pid, _, _ = make_student(server)
    c = server.client()
    r = login(c, *cred)
    assert r.status_code == 200
    for url in pages + ([f'/students/{pid}'] if cred[0] in ('superadmin', 'male_admin1', 'provost_male') else []):
        resp = c.get(url)
        assert resp.status_code == 200, (cred[0], url, resp.status_code)
        assert 'Server error' not in resp.text, (cred[0], url)


def test_role_boundaries(server):
    make_student(server)
    c = server.client()
    login(c, 'serve_male', 'serve@2024')
    assert c.get('/students/').status_code == 302
    assert c.get('/settings/').status_code == 302
    c.get('/logout')
    login(c, 'female_admin1', 'female@2024')
    assert c.get('/gate/male').status_code == 403            # other hall
    c.get('/logout')
    login(c, 'provost_male', 'provost@2024')
    assert c.post('/gate/male/manual', json={'student_id': 'x'}).status_code in (302, 403)


def test_student_first_login_and_planner(server):
    server.superadmin().post('/students/add', data={'student_id': '2214881001', 'full_name': 'Hasibur Rahman', 'hall': 'male'})
    c = server.client()
    r = login(c, '2214881001', '2214881001')
    assert 'First sign-in' in r.text                          # forced password change
    r = c.post('/account/password', data={'current_password': '2214881001', 'new_password': 'secret123',
                                          'confirm_password': 'secret123'}, follow_redirects=True)
    assert 'Plan your meals' in r.text

    server.clock(at(21))                                       # 9 PM
    tomorrow = (date.today() + timedelta(days=1)).isoformat()
    r = c.post('/me/meals', json={'date': tomorrow, 'meal': 'lunch', 'value': False})
    assert r.get_json()['ok'] is True
    server.clock(at(1, 59, day=1))                             # 01:59 next day — still allowed
    r = c.post('/me/meals', json={'date': tomorrow, 'meal': 'dinner', 'value': False})
    assert r.get_json()['ok'] is True
    server.clock(at(2, 0, day=1))                              # 02:00 — locked
    r = c.post('/me/meals', json={'date': tomorrow, 'meal': 'breakfast', 'value': False})
    assert r.status_code == 409 and 'locked' in r.get_json()['msg']

    a = server.client()
    login(a, 'male_admin1', 'male@2024')
    s = a.get(f'/meals/api/summary?hall=male&date={tomorrow}').get_json()
    assert {k: v['planned'] for k, v in s['meals'].items()} == {'breakfast': 1, 'lunch': 0, 'dinner': 0}
    assert s['students'] == 1


def test_student_profile_avatar(server):
    from PIL import Image
    make_student(server, sid='111')
    c = server.client()
    login(c, '111', '111')
    buf = io.BytesIO()
    Image.new('RGB', (800, 600), 'red').save(buf, 'JPEG')
    r = c.post('/me/profile', data={'action': 'avatar'}, files={'avatar': ('me.jpg', buf.getvalue())}, follow_redirects=True)
    assert 'Profile picture updated' in r.text
    row = server.sql("SELECT id, avatar FROM users WHERE username = '111'")[0]
    assert row['avatar']
    photo = c.get(f"/media/user/{row['id']}/photo")
    assert photo.mimetype == 'image/jpeg'
    assert Image.open(io.BytesIO(photo.data)).size == (512, 512)


def test_distributor_counter_flow(server):
    pid, uid, mid = make_student(server)
    pid2, uid2, mid2 = make_student(server, sid='2', name='Off Student')
    set_pref(server, uid2, date.today(), 'lunch', False)

    c = server.client()
    login(c, 'serve_male', 'serve@2024')

    server.clock(at(10, 30))                                   # breakfast over, lunch not yet open
    r = c.post('/serve/lunch/start', follow_redirects=True)
    assert 'can be started only during its time' in r.text

    server.clock(at(13, 15))
    assert c.post('/serve/lunch/mark', json={'profile_id': pid}).status_code == 409   # not started
    c.post('/serve/lunch/start')
    assert c.get('/serve/lunch').status_code == 200

    digits = mid[1:]
    res = c.get(f'/serve/lunch/lookup?q={digits}').get_json()['results']   # prefix auto-added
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

    rec = server.sql("SELECT status, method FROM meal_records WHERE meal_type = 'lunch'")[0]
    assert rec['status'] == 'ate_in_dining' and rec['method'] == 'counter'
    c.post('/serve/lunch/end')
    assert c.post('/serve/lunch/mark', json={'profile_id': pid2}).status_code == 409


def test_cook_and_admin_see_counts(server):
    make_student(server)
    make_student(server, sid='3', name='Third')
    server.clock(at(9))
    c = server.client()
    login(c, 'cook_male', 'cook@2024')
    s = c.get('/meals/api/summary').get_json()
    assert s['meals']['lunch']['planned'] == 2 and s['locked'] is True
    c.post('/kitchen/menu', data={'date': date.today().isoformat(), 'lunch': 'Polao, roast'}, follow_redirects=True)
    assert 'Polao, roast' in c.get('/kitchen/').text


def test_gate_manual_log_and_late_alert(server):
    make_student(server)
    c = server.client()
    login(c, 'male_admin1', 'male@2024')
    r = c.post('/gate/male/manual', json={'student_id': '2154901129', 'direction': 'in'}).get_json()
    assert r['status'] == 'ok'
    assert server.sql('SELECT COUNT(*) n FROM movement_logs')[0]['n'] == 1
    server.clock(at(23, 40))
    c.post('/gate/male/manual', json={'student_id': '2154901129', 'direction': 'out'})
    assert server.sql("SELECT COUNT(*) n FROM alerts WHERE title LIKE 'Late-night exit%'")[0]['n'] == 1
    assert 'Late-night exit' in c.get('/gate/alerts').text
    assert c.get('/gate/logs/export').mimetype == 'text/csv'


def test_admin_add_student_and_override(server):
    c = server.client()
    login(c, 'male_admin1', 'male@2024')
    r = c.post('/students/add', data={'student_id': '999', 'full_name': 'New Kid', 'room_no': '101'}, follow_redirects=True)
    assert 'Meal ID M1001' in r.text
    p = server.sql("SELECT s.id, s.hall, u.must_change_password FROM student_profiles s JOIN users u ON u.id = s.user_id "
                   "WHERE s.student_id = '999'")[0]
    assert p['hall'] == 'male' and p['must_change_password']
    server.clock(at(15))
    r = c.post(f"/api/students/{p['id']}/meals", json={'date': date.today().isoformat(), 'meal': 'dinner', 'value': False})
    assert r.get_json()['ok']                                  # admin ignores the deadline


def test_settings_validation(server):
    c = server.client()
    login(c, 'superadmin', 'hallguard@2024')
    form = {'breakfast_start': '07:00', 'breakfast_end': '09:00', 'lunch_start': '12:30', 'lunch_end': '14:30',
            'dinner_start': '19:30', 'dinner_end': '21:30', 'cutoff_hour': '3', 'service_grace_min': '20',
            'late_hour': '22'}
    assert 'Settings saved' in c.post('/settings/', data=form, follow_redirects=True).text
    rows = {r['key']: r['value'] for r in server.sql('SELECT * FROM settings')}
    assert rows['cutoff_hour'] == '3' and '"12:30"' in rows['meal_schedule']
    form['lunch_start'] = '08:30'
    assert 'Not saved' in c.post('/settings/', data=form, follow_redirects=True).text


def test_legacy_password_upgrade(server):
    server.exec("UPDATE users SET password_hash = ? WHERE username = 'registrar'",
                'legacy_sha256:' + hashlib.sha256(b'oldpass').hexdigest())
    c = server.client()
    assert 'Dashboard' in login(c, 'registrar', 'oldpass').text
    assert not server.sql("SELECT password_hash FROM users WHERE username = 'registrar'")[0]['password_hash'].startswith('legacy')
    c2 = server.client()
    assert 'Dashboard' in login(c2, 'registrar', 'oldpass').text   # the upgraded scrypt hash still works
