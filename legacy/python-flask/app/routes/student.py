"""Student self-service: meal on/off planner, meal history, profile & picture, meal bill, notices."""
from datetime import date, timedelta

from flask import Blueprint, render_template, request, redirect, url_for, flash, jsonify
from flask_login import current_user

from app.extensions import db
from app.constants import MEAL_KEYS, MEALS, BLOOD_GROUPS
from app.models import MealRecord, DiningVisit
from app.security import roles_required
from app.services import meals as meal_svc, students as student_svc, billing
from app.routes import board

bp = Blueprint('student', __name__, url_prefix='/me')


def _planner_context():
    p = current_user.student
    dates = meal_svc.planning_dates()
    prefs = meal_svc.get_pref_map(current_user.id, dates)
    menus = meal_svc.menus_for(p.hall, dates)
    records = {(r.date, r.meal_type): r for r in MealRecord.query.filter(
        MealRecord.user_id == current_user.id, MealRecord.date.in_(dates)).all()}
    visits = {(v.date, v.meal_type): v for v in DiningVisit.query.filter(
        DiningVisit.user_id == current_user.id, DiningVisit.date.in_(dates)).all()}
    days = []
    for d in dates:
        days.append({'date': d, 'locked': meal_svc.is_locked(d), 'cutoff': meal_svc.cutoff_for(d),
                     'prefs': prefs[d], 'menus': {m: menus.get((d, m)) for m in MEAL_KEYS},
                     'records': {m: records.get((d, m)) for m in MEAL_KEYS},
                     'visits': {m: visits.get((d, m)) for m in MEAL_KEYS}})
    first_open = meal_svc.first_editable_date()
    return {'p': p, 'days': days, 'next_cutoff': meal_svc.cutoff_for(first_open),
            'next_cutoff_date': first_open, 'schedule': meal_svc.schedule_display(),
            'cutoff_hour': meal_svc.get_cutoff_hour()}


@bp.route('/')
@roles_required('student')
def dashboard():
    ctx = _planner_context()
    month_start = date.today().replace(day=1)
    ctx['month_taken'] = MealRecord.query.filter(MealRecord.user_id == current_user.id,
                                                 MealRecord.date >= month_start).count()
    st = meal_svc.monthly_statement(current_user.hall, month_start.year, month_start.month)
    mine = next((r for r in st['rows'] if r['profile'].user_id == current_user.id), None)
    ctx['month_on'] = mine['meals_on'] if mine else 0
    ctx['bill'] = billing.student_bill(ctx['p'], billing.this_month())['row']
    ctx['notices'] = board.latest(current_user, 3)
    ctx['events'] = board.upcoming_events(current_user, 3)
    return render_template('student/dashboard.html', **ctx)


@bp.route('/meals', methods=['POST'])
@roles_required('student')
def toggle_meal():
    data = request.get_json(silent=True) or {}
    try:
        d = date.fromisoformat(data.get('date', ''))
    except ValueError:
        return jsonify({'ok': False, 'msg': 'Invalid date.'}), 400
    if not current_user.student.meal_enabled:
        return jsonify({'ok': False, 'msg': 'Dining is suspended for your account. Contact the hall office.'}), 403
    ok, msg = meal_svc.set_pref(current_user.id, d, data.get('meal'), bool(data.get('value')), current_user)
    return jsonify({'ok': ok, 'msg': msg, 'value': meal_svc.get_pref_map(current_user.id, [d])[d].get(data.get('meal'))}), \
        (200 if ok else 409)


@bp.route('/meals/range', methods=['POST'])
@roles_required('student')
def meal_range():
    try:
        start = date.fromisoformat(request.form.get('start', ''))
        end = date.fromisoformat(request.form.get('end', ''))
    except ValueError:
        flash('Choose a valid date range.', 'warning')
        return redirect(url_for('student.dashboard'))
    meals = [m for m in MEAL_KEYS if request.form.get(m)]
    value = request.form.get('value') == 'on'
    if end < start or not meals:
        flash('Choose at least one meal and a valid range.', 'warning')
        return redirect(url_for('student.dashboard'))
    end = min(end, date.today() + timedelta(days=30))
    changed, skipped = meal_svc.set_range(current_user.id, start, end, meals, value, current_user)
    # range beyond the weekly planner is allowed for leave (up to 30 days)
    if skipped and not changed:
        flash('Nothing changed — the selected dates are locked.', 'warning')
    else:
        flash(f"Meals turned {'ON' if value else 'OFF'} from {start:%d %b} to {end:%d %b}"
              + (f' ({skipped} locked slot(s) skipped).' if skipped else '.'), 'success')
    return redirect(url_for('student.dashboard'))


@bp.route('/history')
@roles_required('student')
def history():
    page = request.args.get('page', 1, type=int)
    pg = (MealRecord.query.filter_by(user_id=current_user.id)
          .order_by(MealRecord.date.desc(), MealRecord.served_at.desc())
          .paginate(page=page, per_page=30, error_out=False))
    return render_template('student/history.html', pg=pg)


EDITABLE = ('guardian_name', 'guardian_phone', 'home_address', 'blood_group')


@bp.route('/profile', methods=['GET', 'POST'])
@roles_required('student')
def profile():
    p = current_user.student
    if request.method == 'POST':
        action = request.form.get('action')
        if action == 'avatar':
            if student_svc.save_avatar(current_user, request.files.get('avatar')):
                flash('Profile picture updated — distributors will see this photo at the counter.', 'success')
            else:
                flash('Please choose a valid image (JPG/PNG/WEBP).', 'warning')
        elif action == 'remove_avatar':
            student_svc.remove_avatar(current_user)
            flash('Profile picture removed.', 'info')
        else:
            current_user.email = request.form.get('email', '').strip() or None
            current_user.phone = request.form.get('phone', '').strip() or None
            for f in EDITABLE:
                setattr(p, f, request.form.get(f, '').strip() or None)
            if p.blood_group and p.blood_group not in BLOOD_GROUPS:
                p.blood_group = None
            flash('Profile details saved.', 'success')
        db.session.commit()
        return redirect(url_for('student.profile'))
    bill = billing.student_bill(p, billing.parse_month(request.args.get('month')))
    return render_template('student/profile.html', p=p, blood_groups=BLOOD_GROUPS, bill=bill)
