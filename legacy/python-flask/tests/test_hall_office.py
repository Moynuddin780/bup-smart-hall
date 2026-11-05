"""Complaints, notice board, meal rate & bills:  .venv/bin/python -m pytest -q tests/test_hall_office.py"""
import io
from datetime import date, datetime, timedelta

import pytest

from app import create_app
from app.config import TestConfig
from app.extensions import db
from app.models import User, StudentProfile, Complaint, Notification, Announcement, MealRecord, BillingMonth
from app.services import meals as meal_svc, billing


@pytest.fixture()
def app(tmp_path):
    class Cfg(TestConfig):
        FACES_DIR = str(tmp_path / 'faces')
        AVATARS_DIR = str(tmp_path / 'avatars')
        EXPORTS_DIR = str(tmp_path / 'exports')
        ATTACH_DIR = str(tmp_path / 'attachments')
    yield create_app(Cfg)


def login(c, u, p):
    return c.post('/login', data={'username': u, 'password': p}, follow_redirects=True)


def make_student(app, sid, name='Student', hall='male', since=None):
    from app.services.students import create_student
    with app.app_context():
        actor = User.query.filter_by(username='superadmin').first()
        p, err = create_student({'student_id': sid, 'full_name': name, 'room_no': '207'}, hall, actor)
        assert err is None, err
        p.user.must_change_password = False
        if since:
            p.created_at = datetime.combine(since, datetime.min.time())
        db.session.commit()
        return p.id, p.user_id


def jpeg():
    from PIL import Image
    buf = io.BytesIO()
    Image.new('RGB', (64, 64), 'blue').save(buf, 'JPEG')
    buf.seek(0)
    return buf


def inbox(app, uid):
    with app.app_context():
        return [n.title for n in Notification.query.filter_by(user_id=uid).all()]


# ─────────────────────────── complaints ───────────────────────────
def test_complaint_lifecycle(app):
    pid, uid = make_student(app, '501', 'Rahim')
    s = app.test_client()
    login(s, '501', '501')
    r = s.post('/complaints/mine', data={'category': 'electricity', 'subject': 'Fan not working',
                                         'description': 'Since Monday.', 'urgent': 'on', 'photo': (jpeg(), 'fan.jpg')},
               content_type='multipart/form-data', follow_redirects=True)
    assert b'C-00001' in r.data
    with app.app_context():
        c = Complaint.query.one()
        assert (c.status, c.priority, c.location, c.hall) == ('pending', 'urgent', 'Room 207', 'male')
        assert c.photo
        cid = c.id
    assert s.get(f'/complaints/{cid}/photo').mimetype == 'image/jpeg'

    # every monitor role of the hall can see it; only hall admins change it
    for user, pw in (('superadmin', 'hallguard@2024'), ('provost_male', 'provost@2024'), ('registrar', 'registrar@2024')):
        m = app.test_client()
        login(m, user, pw)
        assert b'Fan not working' in m.get('/complaints/').data, user
        assert m.get('/complaints/export').data.startswith('﻿'.encode())
    p = app.test_client()
    login(p, 'provost_male', 'provost@2024')
    assert p.post(f'/complaints/{cid}/update', data={'status': 'resolved'}).status_code == 302
    with app.app_context():
        assert db.session.get(Complaint, cid).status == 'pending'
    f = app.test_client()
    login(f, 'female_admin1', 'female@2024')
    assert f.get(f'/complaints/{cid}').status_code == 403
    assert b'Fan not working' not in f.get('/complaints/').data

    a = app.test_client()
    login(a, 'male_admin1', 'male@2024')
    assert a.get('/dashboard').status_code == 200
    a.post(f'/complaints/{cid}/update', data={'status': 'in_progress', 'priority': 'urgent', 'note': 'Electrician tomorrow'})
    a.post(f'/complaints/{cid}/update', data={'status': 'resolved', 'priority': 'urgent', 'next': '//evil.com'})
    with app.app_context():
        c = db.session.get(Complaint, cid)
        assert c.status == 'resolved' and c.resolved_at and c.admin_note == 'Electrician tomorrow'
        assert len(c.updates) == 3
    titles = inbox(app, uid)
    assert 'In process: Fan not working' in titles and '✅ Solved: Fan not working' in titles

    # student says it is still broken
    r = s.post(f'/complaints/{cid}/reopen', data={'note': 'Still noisy'}, follow_redirects=True)
    assert b'reopened' in r.data
    with app.app_context():
        assert db.session.get(Complaint, cid).status == 'pending'

    # another student cannot open it
    make_student(app, '502')
    o = app.test_client()
    login(o, '502', '502')
    assert o.get(f'/complaints/{cid}').status_code == 403


# ─────────────────────────── notice board ───────────────────────────
def test_notice_board_visibility_and_posting(app):
    _, male_uid = make_student(app, '601', hall='male')
    _, female_uid = make_student(app, '602', hall='female')
    pv = app.test_client()
    login(pv, 'provost_male', 'provost@2024')
    pdf = io.BytesIO(b'%PDF-1.4 test notice')
    r = pv.post('/board/new', data={'hall': 'male', 'category': 'event', 'title': 'Cultural night',
                                    'body': 'All residents are invited.', 'event_date': '2099-12-16',
                                    'event_time': '18:30', 'venue': 'Auditorium', 'notify': 'on',
                                    'attachment': (pdf, 'notice.pdf')},
                content_type='multipart/form-data', follow_redirects=True)
    assert b'Cultural night' in r.data and b'notified' in r.data
    rg = app.test_client()
    login(rg, 'registrar', 'registrar@2024')
    rg.post('/board/new', data={'hall': 'all', 'category': 'general', 'title': 'Eid vacation', 'body': 'Halls close.'})
    rg.post('/board/new', data={'hall': 'all', 'title': 'Old notice', 'body': 'x', 'expires_on': '2000-01-01'})

    assert '📢 Cultural night' in inbox(app, male_uid)
    assert '📢 Cultural night' not in inbox(app, female_uid)

    m = app.test_client()
    login(m, '601', '601')
    page = m.get('/board/').data
    assert b'Cultural night' in page and b'Eid vacation' in page and b'Old notice' not in page
    assert b'Cultural night' in m.get('/me/').data                    # upcoming program on the dashboard
    with app.app_context():
        nid = Announcement.query.filter_by(title='Cultural night').one().id
    assert m.get(f'/board/{nid}/file').data.startswith(b'%PDF')
    assert m.get('/board/new').status_code == 302                   # students only read

    w = app.test_client()
    login(w, '602', '602')
    page = w.get('/board/').data
    assert b'Cultural night' not in page and b'Eid vacation' in page
    assert w.get(f'/board/{nid}/file').status_code == 403

    # a hall admin may edit notices of their hall; the other hall's admin may not
    a = app.test_client()
    login(a, 'male_admin1', 'male@2024')
    assert a.get(f'/board/{nid}/edit').status_code == 200
    fa = app.test_client()
    login(fa, 'female_admin1', 'female@2024')
    assert fa.post(f'/board/{nid}/delete').status_code == 403
    for u, p in (('cook_male', 'cook@2024'), ('serve_male', 'serve@2024')):
        c = app.test_client()
        login(c, u, p)
        assert b'Cultural night' in c.get('/board/').data


# ─────────────────────────── meal rate & bills ───────────────────────────
def test_meal_rate_and_bill_math(app, monkeypatch):
    month = (date.today().replace(day=1) - timedelta(days=1)).replace(day=1)     # last month: every day billed
    days = len(billing.month_dates(month))
    pa, ua = make_student(app, '701', 'Alpha', since=month - timedelta(days=5))
    pb, ub = make_student(app, '702', 'Beta', since=month - timedelta(days=5))
    make_student(app, '703', 'Newcomer')                                          # joined today → nothing last month
    with app.app_context():
        meal_svc.set_pref(ub, month, 'lunch', False, None, enforce_cutoff=False)

    a = app.test_client()
    login(a, 'male_admin1', 'male@2024')
    key = month.strftime('%Y-%m')
    d1 = month.isoformat()

    def add(scope, rows):
        return a.post('/billing/expenses', data={'hall': 'male', 'month': key, 'date': d1, 'scope': scope,
                                                 'item': [r[0] for r in rows], 'quantity': [r[1] for r in rows],
                                                 'unit': ['kg'] * len(rows), 'unit_price': [r[2] for r in rows],
                                                 'amount': [r[3] for r in rows]}, follow_redirects=True).data

    assert b'item(s) added' in add('breakfast', [('Egg', '20', '10', '')])           # qty × price = 200
    add('lunch', [('Chicken', '', '', '300'), ('', '', '', '')])                       # blank row ignored
    add('day', [('Spices', '', '', '90')])
    meals_in_month = 6 * days - 1
    add('month', [('Rice', '', '', str(2 * meals_in_month))])                          # 2 Tk per meal

    with app.app_context():
        data = billing.compute('male', month)
        rows = {r['profile'].student_id: r for r in data['rows']}
        # day 1: breakfast 200/2 + lunch 300/1 (Beta's was OFF) + 90/5 per meal + 2 shared
        assert data['days'][0]['meals']['lunch']['rate'] == pytest.approx(300 + 18 + 2)
        assert data['days'][0]['meals']['breakfast']['rate'] == pytest.approx(100 + 18 + 2)
        assert rows['701']['total'] == pytest.approx(454 + 2 * 3 * days)
        assert rows['702']['total'] == pytest.approx(136 + 2 * (3 * days - 1))
        assert rows['703']['total'] == 0
        assert sum(r['total'] for r in data['rows']) == pytest.approx(data['summary']['cost_total'])

    a.post('/billing/month', data={'hall': 'male', 'month': key, 'action': 'fixed', 'fixed_charge': '100'})
    a.post('/billing/payments', data={'hall': 'male', 'month': key, 'profile_id': pa, 'amount': '500', 'method': 'bkash',
                                      'reference': 'TRX1'})
    with app.app_context():
        r = next(x for x in billing.compute('male', month)['rows'] if x['profile'].id == pa)
        assert r['paid'] == 500 and r['due'] == pytest.approx(454 + 6 * days + 100 - 500)
    assert any(t.startswith('Payment received') for t in inbox(app, ua))

    r = a.post('/billing/month', data={'hall': 'male', 'month': key, 'action': 'close'}, follow_redirects=True)
    assert b'Bills sent to 2 student(s)' in r.data
    assert any(t.startswith('Meal bill for') for t in inbox(app, ub))
    assert b'is closed' in add('lunch', [('Fish', '', '', '50')])

    for url in (f'/billing/?hall=male&month={key}', f'/billing/?month={key}&day={d1}',
                f'/billing/bills?month={key}', f'/billing/bills?month={key}&show=due', f'/students/{pa}?month={key}'):
        assert a.get(url).status_code == 200, url
    csv_text = a.get(f'/billing/bills?month={key}&export=1').data.decode('utf-8-sig')
    assert 'Alpha' in csv_text and 'Due (Tk)' in csv_text

    s = app.test_client()
    login(s, '701', '701')
    page = s.get(f'/me/profile?month={key}').data.decode()
    assert 'Meal bill' in page and f'{454 + 6 * days + 100:,.2f}' in page and 'Final' in page
    assert s.get('/me/').status_code == 200
    assert s.get('/billing/').status_code == 302                                     # students can't open admin pages

    # provost / registrar read, never write
    for u, p in (('provost_male', 'provost@2024'), ('registrar', 'registrar@2024')):
        c = app.test_client()
        login(c, u, p)
        assert c.get(f'/billing/?month={key}').status_code == 200
        assert c.post('/billing/month', data={'hall': 'male', 'month': key, 'action': 'reopen'}).status_code == 302
    with app.app_context():
        assert BillingMonth.query.filter_by(hall='male', month=key).one().closed


def test_extra_meal_is_billed_and_future_days_are_not(app, monkeypatch):
    month = date.today().replace(day=1)
    pa, ua = make_student(app, '801', since=month - timedelta(days=1))
    with app.app_context():
        meal_svc.set_pref(ua, month, 'dinner', False, None, enforce_cutoff=False)
        db.session.add(MealRecord(user_id=ua, hall='male', date=month, meal_type='dinner', status='unauthorized',
                                  entitled=False, method='counter'))
        db.session.commit()
        data = billing.compute('male', month)
        assert (month, 'dinner') in data['billed'][ua]
        assert data['rows'][0]['meals'] == 3 * date.today().day
        p = db.session.get(StudentProfile, pa)
        bill = billing.student_bill(p, month)
        assert all(not d['billed'] for d in bill['days'] if d['date'] > date.today())
