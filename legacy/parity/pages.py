"""GET parity: fetch the same pages (HTML, JSON, CSV) from the Python app and the C++ app for every role."""
import difflib, json, re, sqlite3, sys
sys.path.insert(0, __file__.rsplit('/', 1)[0])
from run_lib import Client, PY, CPP, norm

DB = sys.argv[1]
ONLY = sys.argv[2] if len(sys.argv) > 2 else None

def ids():
    c = sqlite3.connect(DB)
    one = lambda q: c.execute(q).fetchone()[0]
    return {'pid': one("select id from student_profiles where hall='male' order by id limit 1"),
            'cid': one('select id from complaints order by id limit 1'),
            'nid': one('select id from announcements order by id limit 1'),
            'uid': one("select id from users where role='cook' and hall='male'"),
            'month': __import__('datetime').date.today().strftime('%Y-%m')}

I = ids()
ADMIN_PAGES = ['/', '/dashboard', '/students/', '/students/?q=ma&status=active', '/students/add', '/students/cards', f'/students/{I["pid"]}',
               f'/students/{I["pid"]}/edit', f'/students/{I["pid"]}/photos', '/gate/male', '/gate/inside', '/gate/logs', '/gate/logs?direction=in&page=1',
               '/gate/alerts', '/gate/alerts?show=all&kind=gate', '/meals/', '/meals/?date=2026-10-12', '/meals/report', '/meals/report?meal=breakfast',
               '/meals/monthly', '/serve/', '/kitchen/', '/cameras/', '/cameras/dining/male', '/staff/', '/staff/add?role=cook',
               f'/staff/{I["uid"]}/edit', '/notices/', '/account', '/account/password', '/complaints/', '/complaints/?status=all',
               f'/complaints/{I["cid"]}', '/board/', '/board/new', f'/board/{I["nid"]}/edit', '/billing/', f'/billing/?day={I["month"]}-03',
               '/billing/bills', '/billing/bills?show=due', '/serve/breakfast', '/nonexistent', '/settings/']
JSON = ['/api/clock', '/meals/api/summary?hall=male', '/gate/male/detections/in', '/cameras/api/config', '/cameras/api/status',
        '/serve/breakfast/feed?hall=male', '/serve/breakfast/pending?hall=male', '/serve/breakfast/lookup?q=1001&hall=male',
        '/api/students/search?q=ma', '/cameras/dining/male/today?meal=breakfast']
CSV = ['/gate/logs/export', '/meals/report/export?meal=breakfast', '/meals/monthly?export=1', '/complaints/export?status=all', '/billing/bills?export=1']
ROLES = {
    ('superadmin', 'hallguard@2024'): ADMIN_PAGES + JSON + CSV,
    ('male_admin1', 'male@2024'): ADMIN_PAGES + JSON[:4],
    ('provost_male', 'provost@2024'): ['/dashboard', '/students/', f'/students/{I["pid"]}', '/gate/inside', '/gate/logs', '/meals/', '/complaints/',
                                       '/board/', '/board/new', '/billing/', '/billing/bills', '/settings/', '/gate/male'],
    ('registrar', 'registrar@2024'): ['/dashboard', '/gate/logs', '/meals/monthly', '/complaints/', '/billing/bills', '/board/'],
    ('cook_male', 'cook@2024'): ['/kitchen/', '/meals/report', '/cameras/dining/male', '/notices/inbox', '/board/', '/dashboard'],
    ('serve_male', 'serve@2024'): ['/serve/', '/serve/breakfast', '/notices/inbox', '/board/', '/students/'],
    ('2154901129', 'student123'): ['/me/', '/me/history', '/me/profile', f'/me/profile?month={I["month"]}', '/complaints/mine',
                                   f'/complaints/{I["cid"]}', '/board/', '/notices/inbox', '/dashboard', '/account'],
}
total = bad = 0
for (u, p), pages in ROLES.items():
    if ONLY and u != ONLY: continue
    a, b = Client(PY), Client(CPP)
    ra, rb = a.login(u, p), b.login(u, p)
    if ra[0] != rb[0] or ra[1].get('Location') != rb[1].get('Location'):
        print(f'!! login {u}: py {ra[0]} {ra[1].get("Location")} cpp {rb[0]} {rb[1].get("Location")}'); bad += 1
    for path in pages:
        total += 1
        sa, ha, ta = a.req(path); sb, hb, tb = b.req(path)
        problems = []
        if sa != sb: problems.append(f'status py={sa} cpp={sb}')
        la, lb = ha.get('Location'), hb.get('Location')
        if la != lb: problems.append(f'location py={la} cpp={lb}')
        cta, ctb = (ha.get('Content-Type') or '').split(';')[0], (hb.get('Content-Type') or '').split(';')[0]
        if cta != ctb: problems.append(f'content-type py={cta} cpp={ctb}')
        if cta == 'application/json':
            try:
                ja, jb = json.loads(ta), json.loads(tb)
                if ja != jb: problems.append('json differs:\n    py : ' + json.dumps(ja, sort_keys=True)[:600] + '\n    cpp: ' + json.dumps(jb, sort_keys=True)[:600])
            except Exception as e: problems.append(f'json error {e}')
        elif norm(ta) != norm(tb) and sa < 300:
            diff = list(difflib.unified_diff(norm(ta).splitlines(), norm(tb).splitlines(), 'py', 'cpp', n=0, lineterm=''))
            problems.append('body differs (%d lines):\n' % len(diff) + '\n'.join('    ' + l[:220] for l in diff[2:40]))
        if problems:
            bad += 1
            print(f'✗ [{u}] {path}\n  ' + '\n  '.join(problems))
print(f'\n{total - bad}/{total} identical')
