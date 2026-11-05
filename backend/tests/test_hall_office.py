"""Complaints, notice board, meal rate & bills (ported from the Python suite)."""
import io
from datetime import date, datetime, timedelta

import pytest

from conftest import login, make_student, set_pref


def jpeg():
    from PIL import Image
    buf = io.BytesIO()
    Image.new('RGB', (64, 64), 'blue').save(buf, 'JPEG')
    return buf.getvalue()


def inbox(server, uid):
    return [r['title'] for r in server.sql('SELECT title FROM notifications WHERE user_id = ?', uid)]


# ─────────────────────────── complaints ───────────────────────────
def test_complaint_lifecycle(server):
    pid, uid, _ = make_student(server, '501', 'Rahim')
    s = server.client()
    login(s, '501', '501')
    r = s.post('/complaints/mine', data={'category': 'electricity', 'subject': 'Fan not working', 'description': 'Since Monday.',
                                         'urgent': 'on'}, files={'photo': ('fan.jpg', jpeg())}, follow_redirects=True)
    assert 'C-00001' in r.text
    c = server.sql('SELECT * FROM complaints')[0]
    assert (c['status'], c['priority'], c['location'], c['hall']) == ('pending', 'urgent', 'Room 207', 'male')
    assert c['photo']
    cid = c['id']
    assert s.get(f'/complaints/{cid}/photo').mimetype == 'image/jpeg'

    # every monitor role of the hall can see it; only hall admins change it
    for user, pw in (('superadmin', 'hallguard@2024'), ('provost_male', 'provost@2024'), ('registrar', 'registrar@2024')):
        m = server.client()
        login(m, user, pw)
        assert 'Fan not working' in m.get('/complaints/').text, user
        assert m.get('/complaints/export').data.startswith('﻿'.encode())
    p = server.client()
    login(p, 'provost_male', 'provost@2024')
    assert p.post(f'/complaints/{cid}/update', data={'status': 'resolved'}).status_code == 302
    assert server.sql('SELECT status FROM complaints WHERE id = ?', cid)[0]['status'] == 'pending'
    f = server.client()
    login(f, 'female_admin1', 'female@2024')
    assert f.get(f'/complaints/{cid}').status_code == 403
    assert 'Fan not working' not in f.get('/complaints/').text

    a = server.client()
    login(a, 'male_admin1', 'male@2024')
    assert a.get('/dashboard').status_code == 200
    a.post(f'/complaints/{cid}/update', data={'status': 'in_progress', 'priority': 'urgent', 'note': 'Electrician tomorrow'})
    r = a.post(f'/complaints/{cid}/update', data={'status': 'resolved', 'priority': 'urgent', 'next': '//evil.com'})
    assert r.headers['Location'] == f'/complaints/{cid}'          # no open redirect
    c = server.sql('SELECT * FROM complaints WHERE id = ?', cid)[0]
    assert c['status'] == 'resolved' and c['resolved_at'] and c['admin_note'] == 'Electrician tomorrow'
    assert server.sql('SELECT COUNT(*) n FROM complaint_updates WHERE complaint_id = ?', cid)[0]['n'] == 3
    titles = inbox(server, uid)
    assert 'In process: Fan not working' in titles and '✅ Solved: Fan not working' in titles

    r = s.post(f'/complaints/{cid}/reopen', data={'note': 'Still noisy'}, follow_redirects=True)   # still broken
    assert 'reopened' in r.text
    assert server.sql('SELECT status FROM complaints WHERE id = ?', cid)[0]['status'] == 'pending'

    make_student(server, '502')
    o = server.client()
    login(o, '502', '502')
    assert o.get(f'/complaints/{cid}').status_code == 403


# ─────────────────────────── notice board ───────────────────────────
def test_notice_board_visibility_and_posting(server):
    _, male_uid, _ = make_student(server, '601', hall='male')
    _, female_uid, _ = make_student(server, '602', hall='female')
    pv = server.client()
    login(pv, 'provost_male', 'provost@2024')
    r = pv.post('/board/new', data={'hall': 'male', 'category': 'event', 'title': 'Cultural night', 'body': 'All residents are invited.',
                                    'event_date': '2099-12-16', 'event_time': '18:30', 'venue': 'Auditorium', 'notify': 'on'},
                files={'attachment': ('notice.pdf', b'%PDF-1.4 test notice')}, follow_redirects=True)
    assert 'Cultural night' in r.text and 'notified' in r.text
    rg = server.client()
    login(rg, 'registrar', 'registrar@2024')
    rg.post('/board/new', data={'hall': 'all', 'category': 'general', 'title': 'Eid vacation', 'body': 'Halls close.'})
    rg.post('/board/new', data={'hall': 'all', 'title': 'Old notice', 'body': 'x', 'expires_on': '2000-01-01'})

    assert '📢 Cultural night' in inbox(server, male_uid)
    assert '📢 Cultural night' not in inbox(server, female_uid)

    m = server.client()
    login(m, '601', '601')
    page = m.get('/board/').text
    assert 'Cultural night' in page and 'Eid vacation' in page and 'Old notice' not in page
    assert 'Cultural night' in m.get('/me/').text                  # upcoming program on the dashboard
    nid = server.sql("SELECT id FROM announcements WHERE title = 'Cultural night'")[0]['id']
    assert m.get(f'/board/{nid}/file').data.startswith(b'%PDF')
    assert m.get('/board/new').status_code == 302                  # students only read

    w = server.client()
    login(w, '602', '602')
    page = w.get('/board/').text
    assert 'Cultural night' not in page and 'Eid vacation' in page
    assert w.get(f'/board/{nid}/file').status_code == 403

    a = server.client()
    login(a, 'male_admin1', 'male@2024')
    assert a.get(f'/board/{nid}/edit').status_code == 200
    fa = server.client()
    login(fa, 'female_admin1', 'female@2024')
    assert fa.post(f'/board/{nid}/delete').status_code == 403
    for u, p in (('cook_male', 'cook@2024'), ('serve_male', 'serve@2024')):
        c = server.client()
        login(c, u, p)
        assert 'Cultural night' in c.get('/board/').text


# ─────────────────────────── meal rate & bills ───────────────────────────
def billing(server, month):
    return server.client().get(f'/__test__/billing?hall=male&month={month}').get_json()


def test_meal_rate_and_bill_math(server):
    month = (date.today().replace(day=1) - timedelta(days=1)).replace(day=1)       # last month: every day billed
    days = ((month.replace(day=28) + timedelta(days=4)).replace(day=1) - month).days
    pa, ua, _ = make_student(server, '701', 'Alpha', since=month - timedelta(days=5))
    pb, ub, _ = make_student(server, '702', 'Beta', since=month - timedelta(days=5))
    make_student(server, '703', 'Newcomer')                                            # joined today → nothing last month
    set_pref(server, ub, month, 'lunch', False)

    a = server.client()
    login(a, 'male_admin1', 'male@2024')
    key = month.strftime('%Y-%m')
    d1 = month.isoformat()

    def add(scope, rows):
        return a.post('/billing/expenses', data={'hall': 'male', 'month': key, 'date': d1, 'scope': scope,
                                                 'item': [r[0] for r in rows], 'quantity': [r[1] for r in rows],
                                                 'unit': ['kg'] * len(rows), 'unit_price': [r[2] for r in rows],
                                                 'amount': [r[3] for r in rows]}, follow_redirects=True).text

    assert 'item(s) added' in add('breakfast', [('Egg', '20', '10', '')])            # qty × price = 200
    add('lunch', [('Chicken', '', '', '300'), ('', '', '', '')])                        # blank row ignored
    add('day', [('Spices', '', '', '90')])
    meals_in_month = 6 * days - 1
    add('month', [('Rice', '', '', str(2 * meals_in_month))])                           # 2 Tk per meal

    data = billing(server, key)
    rows = data['rows']
    # day 1: breakfast 200/2 + lunch 300/1 (Beta's was OFF) + 90/5 per meal + 2 shared
    assert data['days'][0]['meals']['lunch']['rate'] == pytest.approx(300 + 18 + 2)
    assert data['days'][0]['meals']['breakfast']['rate'] == pytest.approx(100 + 18 + 2)
    assert rows['701']['total'] == pytest.approx(454 + 2 * 3 * days)
    assert rows['702']['total'] == pytest.approx(136 + 2 * (3 * days - 1))
    assert rows['703']['total'] == 0
    assert sum(r['total'] for r in rows.values()) == pytest.approx(data['cost_total'])

    a.post('/billing/month', data={'hall': 'male', 'month': key, 'action': 'fixed', 'fixed_charge': '100'})
    a.post('/billing/payments', data={'hall': 'male', 'month': key, 'profile_id': pa, 'amount': '500', 'method': 'bkash', 'reference': 'TRX1'})
    r = billing(server, key)['rows']['701']
    assert r['paid'] == 500 and r['due'] == pytest.approx(454 + 6 * days + 100 - 500)
    assert any(t.startswith('Payment received') for t in inbox(server, ua))

    r = a.post('/billing/month', data={'hall': 'male', 'month': key, 'action': 'close'}, follow_redirects=True)
    assert 'Bills sent to 2 student(s)' in r.text
    assert any(t.startswith('Meal bill for') for t in inbox(server, ub))
    assert 'is closed' in add('lunch', [('Fish', '', '', '50')])

    for url in (f'/billing/?hall=male&month={key}', f'/billing/?month={key}&day={d1}', f'/billing/bills?month={key}',
                f'/billing/bills?month={key}&show=due', f'/students/{pa}?month={key}'):
        assert a.get(url).status_code == 200, url
    csv_text = a.get(f'/billing/bills?month={key}&export=1').data.decode('utf-8-sig')
    assert 'Alpha' in csv_text and 'Due (Tk)' in csv_text

    s = server.client()
    login(s, '701', '701')
    page = s.get(f'/me/profile?month={key}').text
    assert 'Meal bill' in page and f'{454 + 6 * days + 100:,.2f}' in page and 'Final' in page
    assert s.get('/me/').status_code == 200
    assert s.get('/billing/').status_code == 302                                      # students can't open admin pages

    for u, p in (('provost_male', 'provost@2024'), ('registrar', 'registrar@2024')):   # read, never write
        c = server.client()
        login(c, u, p)
        assert c.get(f'/billing/?month={key}').status_code == 200
        assert c.post('/billing/month', data={'hall': 'male', 'month': key, 'action': 'reopen'}).status_code == 302
    assert billing(server, key)['closed']


def test_extra_meal_is_billed_and_future_days_are_not(server):
    month = date.today().replace(day=1)
    pa, ua, _ = make_student(server, '801', since=month - timedelta(days=1))
    set_pref(server, ua, month, 'dinner', False)
    server.exec("INSERT INTO meal_records (user_id, hall, date, meal_type, status, entitled, method, served_at) "
                "VALUES (?, 'male', ?, 'dinner', 'unauthorized', 0, 'counter', ?)", ua, month.isoformat(),
                datetime.now().strftime('%Y-%m-%d %H:%M:%S.%f'))
    data = billing(server, month.strftime('%Y-%m'))
    assert data['rows']['801']['meals'] == 3 * date.today().day
    page_days = [d for d in data['days'] if d['date'] > date.today().isoformat()]
    s = server.client()
    login(s, '801', '801')
    html = s.get('/me/profile').text
    assert 'Meal bill' in html
    assert all(d['meals']['breakfast']['count'] >= 1 for d in page_days)   # future days are planned, not billed
