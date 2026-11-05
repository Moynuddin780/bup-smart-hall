"""Prepare a comparison database: known passwords for the demo accounts and some data on every page."""
import random, sqlite3, sys
from datetime import date, datetime, timedelta
from werkzeug.security import generate_password_hash

db = sqlite3.connect(sys.argv[1])
now = datetime.now().replace(microsecond=0)
today = date.today()
fmt = lambda dt: dt.strftime('%Y-%m-%d %H:%M:%S.%f')
PW = {'superadmin': 'hallguard@2024', 'male_admin1': 'male@2024', 'female_admin1': 'female@2024', 'provost_male': 'provost@2024',
      'registrar': 'registrar@2024', 'cook_male': 'cook@2024', 'serve_male': 'serve@2024'}
for u, p in PW.items():
    db.execute('update users set password_hash=?, must_change_password=0, is_active=1 where username=?', (generate_password_hash(p), u))
db.execute("update users set password_hash=?, must_change_password=0 where username='2154901129'", (generate_password_hash('student123'),))
db.execute('update camera_configs set enabled=0')          # no live cameras while comparing
uid_of = lambda u: db.execute('select id from users where username=?', (u,)).fetchone()[0]
admin, serve, me = uid_of('male_admin1'), uid_of('serve_male'), uid_of('2154901129')
studs = db.execute("select s.user_id, s.hall from student_profiles s order by s.id").fetchall()
random.seed(7)
for i, (uid, hall) in enumerate(studs):
    for k in range(3):
        ts = now - timedelta(hours=5 * k + i, minutes=7 * i)
        db.execute('insert into movement_logs (user_id, hall, direction, timestamp, confidence, method, logged_by) values (?,?,?,?,?,?,?)',
                   (uid, hall, 'in' if (k + i) % 2 else 'out', fmt(ts), 0.5 + 0.03 * k if k else None, 'face' if k else 'manual', 'superadmin'))
    if i % 3 == 0:
        db.execute('insert or ignore into meal_preferences (user_id, date, breakfast, lunch, dinner, updated_at, updated_by) values (?,?,1,0,1,?,?)',
                   (uid, (today + timedelta(days=1)).isoformat(), fmt(now), uid))
        db.execute('insert or ignore into meal_preferences (user_id, date, breakfast, lunch, dinner, updated_at, updated_by) values (?,?,0,1,1,?,?)',
                   (uid, (today - timedelta(days=2)).isoformat(), fmt(now), uid))
    if i % 2 == 0:
        db.execute("insert or ignore into meal_records (user_id, hall, date, meal_type, status, entitled, method, served_by, served_at) values (?,?,?,?,?,?,?,?,?)",
                   (uid, hall, today.isoformat(), 'breakfast', 'ate_in_dining' if i % 4 else 'unauthorized', 1 if i % 4 else 0, 'counter', serve,
                    fmt(now - timedelta(hours=2, seconds=i))))
    if i % 3 == 1:
        db.execute("insert or ignore into dining_visits (user_id, hall, date, meal_type, entitled, seen_at, camera, confidence) values (?,?,?,?,?,?,?,?)",
                   (uid, hall, today.isoformat(), 'breakfast', 1 if i % 2 else 0, fmt(now - timedelta(hours=2, minutes=5)), 'Dining Cam 1', 0.71))
db.execute("insert into alerts (hall, kind, level, title, message, user_id, created_at, resolved) values ('male','gate','danger','Late-night exit: Test','Test left at 11:50 PM',?,?,0)", (me, fmt(now - timedelta(hours=1))))
db.execute("insert into alerts (hall, kind, level, title, message, user_id, created_at, resolved) values ('male','dining','warning','Came to dining without meal: X','Seen by cam',?,?,1)", (me, fmt(now - timedelta(hours=3))))
db.execute("insert or ignore into service_sessions (hall, date, meal_type, started_by, started_at) values ('male', ?, 'breakfast', ?, ?)", (today.isoformat(), serve, fmt(now - timedelta(hours=3))))
for d in (today, today + timedelta(days=1)):
    db.execute("insert or ignore into daily_menus (hall, date, meal_type, items, posted_by, updated_at) values ('male', ?, 'lunch', 'Polao, roast & doi', ?, ?)", (d.isoformat(), admin, fmt(now)))
db.execute("insert into notifications (user_id, sender_id, title, message, type, is_read, created_at) values (?, ?, 'Water off', 'Tank cleaning', 'warning', 0, ?)", (me, admin, fmt(now - timedelta(minutes=30))))
for i, (cat, subj, pri, st) in enumerate([('electricity', 'Ceiling fan not working', 'urgent', 'pending'), ('water', 'No water in washroom', 'high', 'in_progress'),
                                          ('internet', 'Wi-Fi slow', 'normal', 'resolved')]):
    uid, hall = studs[i]
    db.execute("insert into complaints (user_id, hall, category, subject, description, location, priority, status, admin_note, created_at, updated_at, handled_by) "
               "values (?,?,?,?,?,?,?,?,?,?,?,?)", (uid, hall, cat, subj, 'Details', 'Room 207', pri, st, None if st == 'pending' else 'Assigned',
                                                     fmt(now - timedelta(days=4 - i)), fmt(now - timedelta(hours=5)), None if st == 'pending' else admin))
    cid = db.execute('select last_insert_rowid()').fetchone()[0]
    db.execute("insert into complaint_updates (complaint_id, status, note, by_id, created_at) values (?, 'pending', 'Complaint submitted.', ?, ?)", (cid, uid, fmt(now - timedelta(days=4 - i))))
db.execute("insert into announcements (hall, category, title, body, event_at, venue, pinned, created_by, created_at, updated_at) values ('male','event','Cultural night','All invited',?,'Auditorium',1,?,?,?)",
           (fmt(now + timedelta(days=6)), admin, fmt(now), fmt(now)))
db.execute("insert into announcements (hall, category, title, body, pinned, created_by, created_at, updated_at) values (NULL,'urgent','Water supply off','Store water',0,?,?,?)", (uid_of('superadmin'), fmt(now), fmt(now)))
first = today.replace(day=1)
d = first
while d <= today:
    for scope, item, q, u, pr in (('breakfast', 'Egg', 30, 'pcs', 12), ('lunch', 'Chicken', 6, 'kg', 210), ('dinner', 'Fish', 5, 'kg', 320), ('day', 'Spices', 1, 'lot', 150)):
        db.execute("insert into expenses (hall, date, scope, item, quantity, unit, unit_price, amount, created_by, created_at) values ('male',?,?,?,?,?,?,?,?,?)",
                   (d.isoformat(), scope, item, q, u, pr, q * pr, admin, fmt(now)))
    d += timedelta(days=1)
db.execute("insert into expenses (hall, date, scope, item, quantity, unit, unit_price, amount, created_by, created_at) values ('male',?,'month','Rice',200,'kg',72,14400,?,?)", (first.isoformat(), admin, fmt(now)))
db.execute("insert into payments (user_id, hall, month, amount, method, reference, received_by, created_at) values (?, 'male', ?, 1500, 'bkash', 'TX9K2L', ?, ?)", (me, first.strftime('%Y-%m'), admin, fmt(now)))
db.commit()
print('comparison database ready:', len(studs), 'students')
