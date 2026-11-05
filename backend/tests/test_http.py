"""HTTP behaviour: CSRF, sessions, static files, error pages, routing."""
import re

from conftest import login


def token(text):
    m = re.search(r'name="csrf_token" value="([^"]+)"', text)
    return m.group(1) if m else ''


def test_csrf_is_enforced(csrf_server):
    c = csrf_server.client()
    page = c.get('/login').text
    r = c.post('/login', data={'username': 'superadmin', 'password': 'hallguard@2024'})
    assert r.status_code == 400 and 'Session expired' in r.text          # no token
    r = c.post('/login', data={'username': 'superadmin', 'password': 'hallguard@2024', 'csrf_token': token(page)})
    assert r.status_code == 302 and r.headers['Location'] == '/dashboard'
    meta = re.search(r'name="csrf-token" content="([^"]+)"', c.get('/dashboard').text).group(1)
    assert c.post('/api/students/1/meals', json={'date': 'x'}).status_code == 400                       # JSON without header
    r = c.open('POST', '/api/students/999/meals', json_body={'date': 'x'}, headers={'X-CSRFToken': meta})
    assert r.status_code == 403 and r.get_json() == {'ok': False, 'msg': 'Not allowed.'}


def test_session_cookie_and_logout(server):
    c = server.client()
    r = c.post('/login', data={'username': 'cook_male', 'password': 'cook@2024'})
    cookie = r.headers['Set-Cookie']
    assert 'HttpOnly' in cookie and 'SameSite=Lax' in cookie and 'Max-Age' not in cookie
    r = c.post('/login', data={'username': 'cook_male', 'password': 'cook@2024', 'remember': 'on'})
    assert r.headers['Location'] == '/kitchen/'                          # already signed in → home
    c.get('/logout')
    assert c.get('/kitchen/').status_code == 302
    r = server.client().post('/login', data={'username': 'cook_male', 'password': 'cook@2024', 'remember': 'on'})
    assert 'Max-Age=31536000' in r.headers['Set-Cookie']


def test_static_files_and_errors(server):
    c = server.client()
    r = c.get('/static/css/app.css')
    assert r.status_code == 200 and r.mimetype == 'text/css' and 'BUP Smart Hall' in r.text
    lm = r.headers['Last-Modified']
    assert c.get('/static/css/app.css', headers={'If-Modified-Since': lm}).status_code == 304
    assert c.get('/static/../backend/CMakeLists.txt').status_code == 404
    login(c, 'superadmin', 'hallguard@2024')
    r = c.get('/no/such/page')
    assert r.status_code == 404 and 'Not found' in r.text
    r = c.get('/api/nothing')
    assert r.status_code == 404 and r.get_json() == {'ok': False, 'msg': 'The page you are looking for does not exist.'}
    r = c.get('/students')
    assert r.status_code == 308 and r.headers['Location'] == '/students/'
    assert c.post('/dashboard').status_code == 405


def test_student_meal_id_login_and_next(server):
    from conftest import make_student
    make_student(server)
    c = server.client()
    r = c.get('/notices/inbox')
    assert r.headers['Location'] == '/login?next=%2Fnotices%2Finbox'
    r = c.post('/login?next=/me/history', data={'username': 'm1001', 'password': '2154901129'})
    assert r.headers['Location'] == '/me/history'
    r = server.client().post('/login?next=//evil.com', data={'username': '2154901129', 'password': '2154901129'})
    assert r.headers['Location'] == '/me/'
