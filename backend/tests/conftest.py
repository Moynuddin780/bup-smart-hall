"""
Black-box tests for the C++ server: every test starts the real binary on a free port with its own
temporary database and data folders (SMARTHALL_TESTING=1 enables the /__test__ hooks).

    cd backend && ../.venv/bin/python -m pytest -q tests
"""
import http.cookiejar
import json
import os
import socket
import sqlite3
import subprocess
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from datetime import date, datetime, time as dtime, timedelta

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
BIN = os.environ.get('SMARTHALL_BIN', os.path.join(ROOT, 'backend', 'build', 'smarthall'))
SAMPLES = os.path.join(ROOT, 'data', 'faces')


class Resp:
    def __init__(self, status, headers, body, url):
        self.status_code, self.headers, self.data, self.url = status, headers, body, url

    @property
    def text(self):
        return self.data.decode('utf-8', 'replace')

    @property
    def mimetype(self):
        return (self.headers.get('Content-Type') or '').split(';')[0].strip()

    def get_json(self):
        return json.loads(self.data)


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


class Client:
    """A tiny Flask-test-client lookalike over real HTTP."""

    def __init__(self, base):
        self.base = base
        self.jar = http.cookiejar.CookieJar()
        self.op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar), _NoRedirect)

    def open(self, method, path, data=None, json_body=None, files=None, follow_redirects=False, headers=None):
        h = dict(headers or {})
        body = None
        if files:
            bnd = 'B' + uuid.uuid4().hex
            parts = []
            for k, v in (data or {}).items():
                for x in (v if isinstance(v, list) else [v]):
                    parts.append(f'--{bnd}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{x}\r\n'.encode())
            for k, (fn, content) in files.items():
                parts.append(f'--{bnd}\r\nContent-Disposition: form-data; name="{k}"; filename="{fn}"\r\n'
                             f'Content-Type: application/octet-stream\r\n\r\n'.encode() + content + b'\r\n')
            body = b''.join(parts) + f'--{bnd}--\r\n'.encode()
            h['Content-Type'] = 'multipart/form-data; boundary=' + bnd
        elif json_body is not None:
            body = json.dumps(json_body).encode()
            h['Content-Type'] = 'application/json'
        elif data is not None:
            body = urllib.parse.urlencode(data, doseq=True).encode()
            h['Content-Type'] = 'application/x-www-form-urlencoded'
        url = path if path.startswith('http') else self.base + path
        req = urllib.request.Request(url, data=body, headers=h, method=method)
        try:
            r = self.op.open(req, timeout=120)
            resp = Resp(r.status, r.headers, r.read(), url)
        except urllib.error.HTTPError as e:
            resp = Resp(e.code, e.headers, e.read(), url)
        if follow_redirects and resp.status_code in (301, 302, 303, 307, 308):
            loc = urllib.parse.urljoin(url, resp.headers['Location'])
            return self.open('GET', loc, follow_redirects=True)
        return resp

    def get(self, path, **kw):
        return self.open('GET', path, **kw)

    def post(self, path, data=None, json=None, files=None, **kw):
        if data is None and json is None and files is None:
            data = {}
        return self.open('POST', path, data=data, json_body=json, files=files, **kw)


class Server:
    def __init__(self, tmp, csrf=False):
        self.tmp = tmp
        self.db_path = str(tmp / 'test.db')
        self.data = tmp / 'data'
        s = socket.socket()
        s.bind(('127.0.0.1', 0))
        self.port = s.getsockname()[1]
        s.close()
        env = dict(os.environ, SMARTHALL_TESTING='1', SMARTHALL_CSRF='1' if csrf else '0',
                   DATABASE_PATH=self.db_path, SMARTHALL_DATA=str(self.data), PORT=str(self.port), HOST='127.0.0.1',
                   SMARTHALL_INSTANCE=str(tmp / 'instance'))
        self.log = open(tmp / 'server.log', 'wb')
        self.proc = subprocess.Popen([BIN], env=env, stdout=self.log, stderr=subprocess.STDOUT, cwd=str(tmp))
        self.url = f'http://127.0.0.1:{self.port}'
        for _ in range(200):
            try:
                urllib.request.urlopen(self.url + '/login', timeout=1)
                break
            except Exception:
                if self.proc.poll() is not None:
                    raise RuntimeError('server exited: ' + (tmp / 'server.log').read_text())
                time.sleep(0.05)
        self._admin = None

    def client(self):
        return Client(self.url)

    def db(self):
        c = sqlite3.connect(self.db_path, timeout=30)
        c.row_factory = sqlite3.Row
        return c

    def sql(self, query, *args):
        with self.db() as c:
            return c.execute(query, args).fetchall()

    def exec(self, query, *args):
        c = self.db()
        c.execute(query, args)
        c.commit()
        c.close()

    def clock(self, dt=None):
        """Pin the server clock (None = real time)."""
        r = self.client().post('/__test__/clock', json={'now': dt.isoformat() if dt else None})
        assert r.status_code == 200

    def superadmin(self):
        if self._admin is None:
            self._admin = self.client()
            login(self._admin, 'superadmin', 'hallguard@2024')
        return self._admin

    def stop(self):
        self.proc.terminate()
        try:
            self.proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.log.close()


@pytest.fixture()
def server(tmp_path):
    if not os.path.exists(BIN):
        pytest.skip(f'build the server first: {BIN}')
    s = Server(tmp_path)
    yield s
    s.stop()


@pytest.fixture()
def csrf_server(tmp_path):
    if not os.path.exists(BIN):
        pytest.skip(f'build the server first: {BIN}')
    s = Server(tmp_path, csrf=True)
    yield s
    s.stop()


def login(c, u, p):
    return c.post('/login', data={'username': u, 'password': p}, follow_redirects=True)


def at(h, m=0, day=0):
    return datetime.combine(date.today() + timedelta(days=day), dtime(h, m))


def make_student(server, sid='2154901129', name='Moynuddin Al Masum', hall='male', since=None, room='207'):
    """Create a student through the admin UI; returns (profile_id, user_id, meal_id)."""
    r = server.superadmin().post('/students/add', data={'student_id': sid, 'full_name': name, 'room_no': room,
                                                        'department': 'ICT', 'hall': hall})
    assert r.status_code == 302, r.text[:500]
    server.exec('UPDATE users SET must_change_password = 0 WHERE username = ?', sid)
    if since:
        server.exec('UPDATE student_profiles SET created_at = ? WHERE student_id = ?',
                    datetime.combine(since, dtime()).strftime('%Y-%m-%d %H:%M:%S.%f'), sid)
    row = server.sql('SELECT id, user_id, meal_id FROM student_profiles WHERE student_id = ?', sid)[0]
    return row['id'], row['user_id'], row['meal_id']


def set_pref(server, user_id, d, meal, value):
    """Directly store a meal choice (like meal_svc.set_pref(..., enforce_cutoff=False))."""
    rows = server.sql('SELECT id FROM meal_preferences WHERE user_id = ? AND date = ?', user_id, d.isoformat())
    if not rows:
        server.exec('INSERT INTO meal_preferences (user_id, date, breakfast, lunch, dinner, updated_at) VALUES (?,?,1,1,1,?)',
                    user_id, d.isoformat(), datetime.now().strftime('%Y-%m-%d %H:%M:%S.%f'))
    server.exec(f'UPDATE meal_preferences SET {meal} = ? WHERE user_id = ? AND date = ?', 1 if value else 0, user_id, d.isoformat())
