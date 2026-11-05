"""Meal overview, attendance report and monthly statement for hall management."""
import csv
import io
from datetime import date, timedelta

from flask import Blueprint, render_template, request, Response, jsonify, redirect, url_for, flash, abort
from flask_login import current_user

from app.extensions import db
from app.constants import HALLS, MEAL_KEYS, MEALS, MEAL_STATUS
from app.models import User, StudentProfile, MealRecord, MealPreference
from app.security import roles_required, hall_arg
from app.services import meals as meal_svc

bp = Blueprint('meals', __name__, url_prefix='/meals')

READERS = ('superadmin', 'admin', 'provost', 'registrar', 'cook')


def _halls():
    if current_user.role == 'cook':
        return [current_user.hall], current_user.hall
    return hall_arg()


def _parse_date(s, default):
    try:
        return date.fromisoformat(s)
    except (TypeError, ValueError):
        return default


@bp.route('/')
@roles_required(*READERS)
def overview():
    halls, hall_filter = _halls()
    today = date.today()
    d = _parse_date(request.args.get('date'), today)
    data = []
    for h in halls:
        week = [meal_svc.day_summary(h, today + timedelta(days=i)) for i in range(0, 7)]
        data.append({'hall': h, 'day': meal_svc.day_summary(h, d), 'week': week})
    return render_template('meals/overview.html', data=data, d=d, today=today, hall_filter=hall_filter)


CATEGORIES = [
    ('served',  'Served at counter',          'fa-circle-check',         '#15803d'),
    ('came',    'Came to eat (dining camera) — not marked at counter', 'fa-video', '#1d4ed8'),
    ('no_meal', 'Came WITHOUT meal (dining camera)', 'fa-user-xmark',    '#b91c1c'),
    ('extra',   'Extra — served while meal was OFF', 'fa-triangle-exclamation', '#b45309'),
    ('absent',  'Did not come — meal was ON',  'fa-user-clock',           '#92400e'),
    ('off',     'Meal OFF',                    'fa-power-off',            '#4a5572'),
]


def _report_args():
    halls, hall_filter = _halls()
    hall = hall_filter or halls[0]
    d = _parse_date(request.args.get('date') or request.form.get('date'), date.today())
    meal = request.args.get('meal') or request.form.get('meal') or meal_svc.serviceable_meal() or 'lunch'
    return hall, d, (meal if meal in MEAL_KEYS else 'lunch')


@bp.route('/report')
@roles_required(*READERS)
def report():
    hall, d, meal = _report_args()
    rows = meal_svc.attendance(hall, d, meal)
    groups = {k: [r for r in rows if r['cat'] == k] for k, *_ in CATEGORIES}
    stats = {
        'planned': sum(1 for r in rows if r['on']),
        'came': sum(1 for r in rows if r['on'] and (r['record'] or r['visit'])),
        'served': len(groups['served']),
        'seen': sum(1 for r in rows if r['visit']),
        'no_meal': sum(1 for r in rows if r['visit'] and not r['visit'].entitled),
        'extra': len(groups['extra']),
        'absent': len(groups['absent']),
    }
    return render_template('meals/report.html', hall=hall, d=d, meal=meal, groups=groups,
                           categories=CATEGORIES, stats=stats,
                           can_write=current_user.can_write_hall(hall))


@bp.route('/report/mark', methods=['POST'])
@roles_required('superadmin', 'admin')
def manual_mark():
    """Hall office records a meal by hand (e.g. counter was offline) — SmartDine's manual record."""
    hall, d, meal = _report_args()
    p = db.session.get(StudentProfile, request.form.get('profile_id', type=int) or 0)
    if not p or p.hall != hall or not current_user.can_write_hall(hall):
        abort(403)
    rec, created, msg = meal_svc.record_meal(p, d, meal, actor=current_user, method='manual',
                                             allow_extra=request.form.get('extra') == '1',
                                             notes='recorded from meal report')
    flash(f'{p.name}: {MEALS[meal]["label"]} recorded ({MEAL_STATUS[rec.status]["label"]}).' if created
          else f'{p.name}: {msg}', 'success' if created else 'warning')
    return redirect(url_for('meals.report', hall=hall if current_user.role == 'superadmin' else None,
                            date=d.isoformat(), meal=meal))


@bp.route('/report/export')
@roles_required(*READERS)
def report_export():
    hall, d, meal = _report_args()
    labels = {k: label for k, label, *_ in CATEGORIES}
    out = io.StringIO()
    w = csv.writer(out)
    w.writerow(['Meal ID', 'Student ID', 'Name', 'Room', 'Meal', 'Result', 'Seen by camera at', 'Camera',
                'Served at', 'Method', 'Served by'])
    for row in meal_svc.attendance(hall, d, meal):
        p, r, v = row['p'], row['record'], row['visit']
        w.writerow([p.meal_id, p.student_id, p.name, p.room_no or '', 'ON' if row['on'] else 'OFF',
                    labels[row['cat']], v.seen_at.strftime('%H:%M:%S') if v else '', v.camera if v else '',
                    r.served_at.strftime('%H:%M:%S') if r else '', r.method if r else '',
                    r.server.full_name if r and r.server else ''])
    return Response(out.getvalue(), mimetype='text/csv', headers={
        'Content-Disposition': f'attachment; filename=meal_report_{hall}_{meal}_{d}.csv'})


@bp.route('/monthly')
@roles_required('superadmin', 'admin', 'provost', 'registrar')
def monthly():
    halls, hall_filter = hall_arg()
    hall = hall_filter or halls[0]
    m = request.args.get('month') or date.today().strftime('%Y-%m')
    try:
        y, mo = map(int, m.split('-'))
        date(y, mo, 1)
    except ValueError:
        y, mo = date.today().year, date.today().month
    st = meal_svc.monthly_statement(hall, y, mo)
    if request.args.get('export'):
        out = io.StringIO()
        w = csv.writer(out)
        w.writerow(['Meal ID', 'Student ID', 'Name', 'Room', 'Meals ON (billable)', 'Meals OFF', 'Taken',
                    'Missed', 'Seen by dining camera', 'Came without meal'])
        for r in st['rows']:
            p = r['profile']
            w.writerow([p.meal_id, p.student_id, p.name, p.room_no or '', r['meals_on'], r['meals_off'],
                        r['taken'], r['missed'], r['seen'], r['no_meal']])
        return Response(out.getvalue(), mimetype='text/csv', headers={
            'Content-Disposition': f'attachment; filename=meal_statement_{hall}_{y}-{mo:02d}.csv'})
    return render_template('meals/monthly.html', hall=hall, st=st, month=f'{y}-{mo:02d}')


@bp.route('/api/summary')
@roles_required(*READERS, 'distributor')
def api_summary():
    hall = request.args.get('hall') or current_user.hall
    if current_user.role in ('cook', 'distributor'):
        hall = current_user.hall
    elif hall not in current_user.readable_halls:
        return jsonify({'ok': False}), 403
    d = _parse_date(request.args.get('date'), date.today())
    s = meal_svc.day_summary(hall, d)
    return jsonify({'ok': True, 'locked': s['locked'], 'students': s['students'],
                    'meals': {m['key']: {k: m[k] for k in ('planned', 'served', 'extra', 'remaining', 'pct')}
                              for m in s['meals']}})
