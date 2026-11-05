"""Weekly food routine on every dashboard, today's menu for students and cooks, and what cooks may open."""
from datetime import datetime

import pytest

from conftest import login, make_student

SATURDAY = datetime(2026, 10, 10, 9, 0)          # breakfast time on a Saturday
SAT_BREAKFAST, SAT_LUNCH = 'সুজি, রুটি', 'রুই মাছ/মৌসুমি সবজি দিয়ে, ডাল, ভাত'
FRI_LUNCH = 'রোস্ট, বুটের ডাল, পোলাও, লেবু'


def client(server, user, pw):
    c = server.client()
    login(c, user, pw)
    return c


def denied(resp, home):
    """Wrong role → sent back to the user's home page with a flash; wrong hall → 403."""
    return resp.status_code == 403 or (resp.status_code == 302 and resp.headers['Location'] == home)


def routine(server, hall):
    return {(r['weekday'], r['meal_type']): r['items']
            for r in server.sql('SELECT weekday, meal_type, items FROM food_routines WHERE hall = ?', hall)}


def test_both_halls_start_with_the_male_hall_routine(server):
    male, female = routine(server, 'male'), routine(server, 'female')
    assert len(male) == 21 and male == female
    assert male[(5, 'breakfast')] == SAT_BREAKFAST and male[(4, 'lunch')] == FRI_LUNCH and male[(0, 'dinner')] == 'তেহারি, লেবু'


@pytest.mark.parametrize('user, pw, page', [
    ('superadmin', 'hallguard@2024', '/dashboard'), ('male_admin1', 'male@2024', '/dashboard'),
    ('provost_male', 'provost@2024', '/dashboard'), ('registrar', 'registrar@2024', '/dashboard'),
    ('cook_male', 'cook@2024', '/kitchen/'), ('serve_male', 'serve@2024', '/serve/'), ('2154901129', '2154901129', '/me/'),
])
def test_every_dashboard_shows_the_routine_table(server, user, pw, page):
    make_student(server)
    server.clock(SATURDAY)
    html = client(server, user, pw).get(page).text
    assert 'Food routine' in html and 'class="tbl routine"' in html
    assert FRI_LUNCH in html and '1:00 PM – 3:00 PM' in html          # meal times in the header
    assert '<tr class="today"><th scope="row">Saturday' in html
    # today's menu (with the meal times on each tile) only for students and cooks
    assert ('class="menu-line' in html) == (user in ('cook_male', '2154901129'))
    if user in ('cook_male', '2154901129'):
        assert f'<span class="bn">{SAT_BREAKFAST}</span>' in html


def test_superadmin_sees_both_halls_and_can_edit(server):
    html = server.superadmin().get('/dashboard').text
    assert 'data-routine-tab="male"' in html and 'data-routine-tab="female"' in html
    assert '/routine/female' in html


def test_admin_edits_own_hall_routine_only(server):
    make_student(server, sid='2311000001', name='Female Student', hall='female')
    server.clock(SATURDAY)
    c = client(server, 'female_admin1', 'female@2024')
    assert denied(c.get('/routine/male'), '')
    form = {f'{m}_{wd}': items for (wd, m), items in routine(server, 'female').items()}
    form['breakfast_5'] = 'পরোটা, ডিম'
    r = c.post('/routine/female', data=form, follow_redirects=True)
    assert r.status_code == 200 and 'food routine saved' in r.text
    assert routine(server, 'female')[(5, 'breakfast')] == 'পরোটা, ডিম'
    assert routine(server, 'male')[(5, 'breakfast')] == SAT_BREAKFAST       # the other hall is untouched
    me = client(server, '2311000001', '2311000001').get('/me/').text
    assert 'পরোটা, ডিম' in me
    for user, pw, home in (('provost_female', 'provost@2024', '/dashboard'), ('cook_female', 'cook@2024', '/kitchen/'),
                           ('2311000001', '2311000001', '/me/')):
        assert denied(client(server, user, pw).get('/routine/female'), home)


def test_todays_menu_follows_the_routine_unless_the_kitchen_posts_one(server):
    make_student(server)
    server.clock(SATURDAY)
    cook = client(server, 'cook_male', 'cook@2024')
    student = client(server, '2154901129', '2154901129')
    html = student.get('/me/').text
    assert f'<span class="bn">{SAT_BREAKFAST}</span>' in html and '8:00 AM – 10:00 AM' in html

    # posting the routine's own text keeps following the routine; a different text is today's special
    cook.post('/kitchen/menu', data={'date': '2026-10-10', 'breakfast': SAT_BREAKFAST, 'lunch': 'বিরিয়ানি'})
    assert server.sql("SELECT meal_type, items FROM daily_menus")[0]['items'] == 'বিরিয়ানি'
    assert len(server.sql("SELECT * FROM daily_menus")) == 1
    for html in (student.get('/me/').text, cook.get('/kitchen/').text):
        assert '<span class="bn">বিরিয়ানি</span>' in html and "Today's special" in html
        assert f'<span class="bn">{SAT_BREAKFAST}</span>' in html
    assert SAT_LUNCH in cook.get('/kitchen/').text                         # still in the weekly table


def test_cooks_have_no_meal_report_or_dining_cameras(server):
    make_student(server)
    c = client(server, 'cook_male', 'cook@2024')
    for url in ('/meals/report', '/meals/report/export', '/meals/', '/cameras/dining/male', '/cameras/dining/male/today',
                '/cameras/dining/male/dining_1/status', '/cameras/dining/male/dining_1/feed'):
        assert denied(c.get(url), '/kitchen/'), url
    assert denied(c.post('/cameras/dining/male/dining_1/start'), '/kitchen/')
    html = c.get('/kitchen/').text
    assert 'Meal Report' not in html and 'Dining Cameras' not in html and '/cameras/dining' not in html
    assert 'seen by camera' not in html
    assert c.get('/meals/api/summary').get_json()['ok']                    # the kitchen's live counts still work
