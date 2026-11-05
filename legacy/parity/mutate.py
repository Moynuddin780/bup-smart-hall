"""POST parity: run the same actions (forms, uploads, JSON APIs) against both apps and compare every response."""
import difflib, io, json, re, sqlite3, sys, uuid
from datetime import date, timedelta
sys.path.insert(0, sys.argv[0].rsplit('/', 1)[0])
from run_lib import Client, norm

DB = sys.argv[1]
c = sqlite3.connect(DB)
PID = c.execute("select id from student_profiles where student_id='2154901129'").fetchone()[0]
PID2 = c.execute("select id from student_profiles where hall='male' and student_id!='2154901129' order by id limit 1").fetchone()[0]
CID = c.execute('select id from complaints order by id limit 1').fetchone()[0]
AID = c.execute("select id from alerts where resolved=0 order by id limit 1").fetchone()[0]
TODAY, TOM = date.today(), date.today() + timedelta(days=1)
MONTH = TODAY.strftime('%Y-%m')
from PIL import Image
buf = io.BytesIO(); Image.new('RGB', (64, 48), 'green').save(buf, 'JPEG'); JPG = buf.getvalue()

total = bad = 0
def compare(label, ra, rb):
    global total, bad
    total += 1
    (sa, ha, ta), (sb, hb, tb) = ra, rb
    probs = []
    if sa != sb: probs.append(f'status py={sa} cpp={sb}')
    if ha.get('Location') != hb.get('Location'): probs.append(f'location py={ha.get("Location")} cpp={hb.get("Location")}')
    cta, ctb = (ha.get('Content-Type') or '').split(';')[0], (hb.get('Content-Type') or '').split(';')[0]
    if cta != ctb: probs.append(f'content-type py={cta} cpp={ctb}')
    if cta == 'application/json':
        try:
            ja, jb = json.loads(ta), json.loads(tb)
            if ja != jb: probs.append('json py : ' + json.dumps(ja, sort_keys=True)[:700] + '\n    cpp: ' + json.dumps(jb, sort_keys=True)[:700])
        except Exception as e: probs.append(f'json error {e}: py={ta[:200]!r} cpp={tb[:200]!r}')
    elif sa < 300 and norm(ta) != norm(tb):
        d = list(difflib.unified_diff(norm(ta).splitlines(), norm(tb).splitlines(), 'py', 'cpp', n=0, lineterm=''))
        probs.append('body (%d diff lines)\n' % len(d) + '\n'.join('    ' + l[:240] for l in d[2:30]))
    if probs:
        bad += 1
        print(f'✗ {label}\n  ' + '\n  '.join(probs))

class Pair:
    def __init__(self):
        from run_lib import PY, CPP
        self.a, self.b = Client(PY), Client(CPP)
    def do(self, label, path, data=None, js=None, files=None, follow=True):
        ra = self.a.req(path, data, js, files=files); rb = self.b.req(path, data, js, files=files)
        compare(label, ra, rb)
        loc = ra[1].get('Location')
        if follow and loc and ra[0] in (301, 302, 303, 307, 308) and loc == rb[1].get('Location'):
            compare(label + ' → ' + loc, self.a.req(loc), self.b.req(loc))
        return ra
    def login(self, u, p):
        self.a.req('/login'); self.b.req('/login')
        return self.do(f'login {u}', '/login', {'username': u, 'password': p})

# ── anonymous ──
anon = Pair()
anon.do('anon dashboard', '/dashboard', follow=False)
anon.do('anon inbox (login_required)', '/notices/inbox')
anon.a.req('/login'); anon.b.req('/login')
anon.do('login wrong password', '/login', {'username': 'superadmin', 'password': 'nope'})
anon.do('login next=', '/login?next=/billing/', {'username': 'registrar', 'password': 'registrar@2024'}, follow=False)

# ── student ──
s = Pair(); s.login('M1001', 'student123')
s.do('toggle tomorrow lunch off', '/me/meals', js={'date': TOM.isoformat(), 'meal': 'lunch', 'value': False})
s.do('toggle bad date', '/me/meals', js={'date': 'x'})
s.do('toggle today locked', '/me/meals', js={'date': TODAY.isoformat(), 'meal': 'lunch', 'value': True})
s.do('toggle bad meal', '/me/meals', js={'date': TOM.isoformat(), 'meal': 'brunch', 'value': True})
s.do('range off', '/me/meals/range', {'start': (TOM + timedelta(days=2)).isoformat(), 'end': (TOM + timedelta(days=4)).isoformat(), 'breakfast': 'on', 'value': 'off'})
s.do('range invalid', '/me/meals/range', {'start': 'x', 'end': TOM.isoformat(), 'value': 'on'})
s.do('range no meals', '/me/meals/range', {'start': TOM.isoformat(), 'end': TOM.isoformat(), 'value': 'on'})
s.do('profile details', '/me/profile', {'phone': '01711', 'email': 'me@x.bd', 'guardian_name': 'Abba', 'guardian_phone': '', 'home_address': 'Dhaka', 'blood_group': 'X+'})
s.do('avatar upload', '/me/profile', {'action': 'avatar'}, files={'avatar': ('me.jpg', JPG)})
s.do('complaint new', '/complaints/mine', {'category': 'water', 'subject': 'No water', 'description': 'Since morning', 'urgent': 'on'}, files={'photo': ('p.jpg', JPG)})
s.do('complaint invalid', '/complaints/mine', {'category': 'water', 'subject': '', 'description': 'x'})
s.do('reopen not allowed', f'/complaints/{CID}/reopen', {'note': 'still'})
s.do('pw wrong current', '/account/password', {'current_password': 'x', 'new_password': 'abcdef', 'confirm_password': 'abcdef'})
s.do('pw mismatch', '/account/password', {'current_password': 'student123', 'new_password': 'abcdefg', 'confirm_password': 'abcdef'})
s.do('pw short', '/account/password', {'current_password': 'student123', 'new_password': 'abc', 'confirm_password': 'abc'})
s.do('student forbidden page', '/billing/', follow=True)

# ── hall admin ──
a = Pair(); a.login('male_admin1', 'male@2024')
r = a.do('add student', '/students/add', {'student_id': '999', 'full_name': 'New Kid', 'room_no': '101', 'faculty': '', 'department': 'CSE'}, files={'photos': ('face.jpg', JPG)})
NEW = int(re.search(r'/students/(\d+)', r[1].get('Location') or '/students/0').group(1))
a.do('add duplicate', '/students/add', {'student_id': '999', 'full_name': 'Again'})
a.do('student detail new', f'/students/{NEW}')
a.do('edit student', f'/students/{NEW}/edit', {'full_name': 'New Kid Two', 'meal_id': 'M1099', 'room_no': '102', 'active': 'on', 'meal_enabled': 'on', 'email': ''})
a.do('edit taken meal id', f'/students/{NEW}/edit', {'full_name': 'New Kid Two', 'meal_id': 'M1001'})
a.do('reset password', f'/students/{NEW}/reset-password', {})
a.do('admin override meal', f'/api/students/{PID}/meals', js={'date': TODAY.isoformat(), 'meal': 'dinner', 'value': False})
a.do('manual gate in', '/gate/male/manual', js={'student_id': '2154901129', 'direction': 'in'})
a.do('manual gate unknown', '/gate/male/manual', js={'student_id': 'zzz', 'direction': 'in'})
a.do('manual gate bad dir', '/gate/male/manual', js={'student_id': '2154901129', 'direction': 'up'})
a.do('resolve alert', f'/gate/alerts/{AID}/resolve', {}, follow=False)
a.do('resolve all', '/gate/alerts/resolve-all', {})
a.do('complaint in process', f'/complaints/{CID}/update', {'status': 'in_progress', 'priority': 'high', 'note': 'Electrician tomorrow'})
a.do('complaint nothing', f'/complaints/{CID}/update', {'status': 'in_progress', 'priority': 'high', 'note': ''})
a.do('complaint solved from table', f'/complaints/{CID}/update', {'status': 'resolved', 'next': '/complaints/?status=all'})
a.do('complaint bad next', f'/complaints/{CID}/update', {'status': 'resolved', 'priority': 'urgent', 'next': '//evil.com'})
a.do('send notice', '/notices/', {'title': 'Water off', 'message': 'Tank cleaning', 'target': 'student', 'type': 'warning'})
a.do('send notice empty', '/notices/', {'title': '', 'message': 'x'})
r = a.do('board new', '/board/new', {'hall': 'male', 'category': 'event', 'title': 'Cultural night', 'body': 'All invited', 'event_date': (TODAY + timedelta(days=5)).isoformat(), 'event_time': '18:30', 'venue': 'Auditorium', 'notify': 'on', 'pinned': 'on'})
NID = int(re.search(r'n(\d+)', r[1].get('Location') or 'n0').group(1))
a.do('board new invalid', '/board/new', {'hall': 'male', 'title': '', 'body': ''})
a.do('board edit', f'/board/{NID}/edit', {'hall': 'male', 'category': 'general', 'title': 'Cultural night (moved)', 'body': 'Moved', 'expires_on': 'bad'})
a.do('board edit ok', f'/board/{NID}/edit', {'hall': 'male', 'category': 'general', 'title': 'Cultural night (moved)', 'body': 'Moved'})
a.do('expenses', '/billing/expenses', {'hall': 'male', 'month': MONTH, 'date': TODAY.isoformat(), 'scope': 'lunch', 'item': ['Chicken', 'Rice', ''], 'quantity': ['6', '', ''], 'unit': ['kg', 'kg', ''], 'unit_price': ['210', '', ''], 'amount': ['', '700', '']})
a.do('expenses bad row', '/billing/expenses', {'hall': 'male', 'month': MONTH, 'date': TODAY.isoformat(), 'scope': 'day', 'item': ['', 'Oil'], 'quantity': ['', ''], 'unit': ['', ''], 'unit_price': ['', ''], 'amount': ['50', '']})
a.do('expenses bad date', '/billing/expenses', {'hall': 'male', 'month': MONTH, 'date': '', 'scope': 'day'})
a.do('fixed charge', '/billing/month', {'hall': 'male', 'month': MONTH, 'action': 'fixed', 'fixed_charge': '100'})
a.do('fixed charge bad', '/billing/month', {'hall': 'male', 'month': MONTH, 'action': 'fixed', 'fixed_charge': 'abc'})
a.do('payment', '/billing/payments', {'hall': 'male', 'month': MONTH, 'profile_id': str(PID), 'amount': '500', 'method': 'bkash', 'reference': 'TX1'})
a.do('payment bad', '/billing/payments', {'hall': 'male', 'month': MONTH, 'profile_id': str(PID), 'amount': '0', 'method': 'bkash'})
a.do('payment from student page', '/billing/payments', {'hall': 'male', 'month': MONTH, 'profile_id': str(PID), 'amount': '10', 'method': 'cash', 'next': 'student'})
a.do('close month', '/billing/month', {'hall': 'male', 'month': MONTH, 'action': 'close'})
a.do('expenses closed', '/billing/expenses', {'hall': 'male', 'month': MONTH, 'date': TODAY.isoformat(), 'scope': 'lunch', 'item': ['Fish'], 'quantity': [''], 'unit': [''], 'unit_price': [''], 'amount': ['50']})
a.do('reopen month', '/billing/month', {'hall': 'male', 'month': MONTH, 'action': 'reopen', 'next': 'bills'})
a.do('kitchen menu', '/kitchen/menu', {'hall': 'male', 'date': TOM.isoformat(), 'breakfast': 'Khichuri', 'lunch': '', 'dinner': 'Fish curry'})
a.do('serve start (admin override)', '/serve/lunch/start?hall=male', {})
a.do('serve lookup', '/serve/lunch/lookup?q=1001&hall=male')
a.do('serve mark', '/serve/lunch/mark?hall=male', js={'profile_id': PID})
a.do('serve mark again', '/serve/lunch/mark?hall=male', js={'profile_id': PID})
a.do('serve mark extra', '/serve/lunch/mark?hall=male', js={'profile_id': PID2, 'extra': True})
a.do('serve feed', '/serve/lunch/feed?hall=male')
a.do('serve pending', '/serve/lunch/pending?hall=male')
a.do('serve end', '/serve/lunch/end?hall=male', {})
a.do('serve mark closed', '/serve/lunch/mark?hall=male', js={'profile_id': PID2})
a.do('manual meal mark', '/meals/report/mark', {'profile_id': str(PID2), 'date': TODAY.isoformat(), 'meal': 'dinner'})
r = a.do('staff add', '/staff/add', {'username': 'cook_x', 'role': 'cook', 'full_name': 'Cook X', 'password': 'secret1'})
a.do('staff add dup', '/staff/add', {'username': 'cook_x', 'role': 'cook', 'password': 'secret1'})
a.do('staff add bad role', '/staff/add', {'username': 'adm_x', 'role': 'admin', 'password': 'secret1'})
CX = c.execute("select max(id) from users").fetchone()[0] + 2
a.do('account update', '/account', {'full_name': 'Male Admin One', 'email': 'a@b.c', 'phone': ''})
a.do('delete student', f'/students/{NEW}/delete', {})

# ── super admin ──
sa = Pair(); sa.login('superadmin', 'hallguard@2024')
form = {'breakfast_start': '07:00', 'breakfast_end': '09:00', 'lunch_start': '12:30', 'lunch_end': '14:30', 'dinner_start': '19:30', 'dinner_end': '21:30', 'cutoff_hour': '3', 'service_grace_min': '20', 'late_hour': '22'}
sa.do('settings save', '/settings/', form)
sa.do('settings overlap', '/settings/', dict(form, lunch_start='08:30'))
sa.do('settings bad hour', '/settings/', dict(form, cutoff_hour='9'))
sa.do('settings reset', '/settings/', {'action': 'reset'})
sa.do('notice all halls', '/notices/', {'title': 'Eid', 'message': 'Holiday', 'target': 'all', 'halls': ['male', 'female'], 'type': 'info'})
sa.do('board all halls', '/board/new', {'hall': 'all', 'category': 'urgent', 'title': 'Water', 'body': 'x' * 600, 'notify': 'on'})
sa.do('staff add provost', '/staff/add', {'username': 'prov_x', 'role': 'provost', 'hall': 'female', 'full_name': '', 'password': 'secret1'})

# ── distributor ──
d = Pair(); d.login('serve_male', 'serve@2024')
d.do('distributor start outside window', '/serve/dinner/start', {})
d.do('distributor home', '/serve/')

# ── student again: notifications, bill ──
s.do('student inbox', '/notices/inbox')
s.do('student profile bill', f'/me/profile?month={MONTH}')
s.do('student dashboard', '/me/')
a.do('board delete', f'/board/{NID}/delete', {})
a.do('dashboard after', '/dashboard')
a.do('complaints after', '/complaints/?status=all')
a.do('billing after', '/billing/bills')
a.do('gate logs after', '/gate/logs')
print(f'\n{total - bad}/{total} identical')
