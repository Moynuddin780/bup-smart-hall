"""Cook's kitchen dashboard: how many meals to prepare, live served count, daily menu."""
from datetime import date, timedelta

from flask import Blueprint, render_template, request, redirect, url_for, flash
from flask_login import current_user

from app.extensions import db
from app.constants import MEAL_KEYS, HALLS
from app.models import DailyMenu
from app.security import roles_required
from app.services import meals as meal_svc

bp = Blueprint('kitchen', __name__, url_prefix='/kitchen')


def _hall():
    if current_user.role == 'cook':
        return current_user.hall
    h = request.args.get('hall') or request.form.get('hall') or (current_user.writable_halls or [None])[0]
    return h if current_user.can_write_hall(h) else None


@bp.route('/')
@roles_required('cook', 'admin', 'superadmin')
def dashboard():
    hall = _hall()
    if hall not in HALLS:
        flash('Select a hall.', 'warning')
        return redirect(url_for('main.dashboard'))
    today = date.today()
    tomorrow = today + timedelta(days=1)
    week = [meal_svc.day_summary(hall, today - timedelta(days=6 - i)) for i in range(7)]
    menu_dates = [today, tomorrow, today + timedelta(days=2)]
    menus = meal_svc.menus_for(hall, menu_dates)
    menus_json = {d.isoformat(): {m: menus.get((d, m), '') for m in MEAL_KEYS} for d in menu_dates}
    week_json = {'labels': [w['date'].strftime('%a %d') for w in week],
                 'planned': [sum(m['planned'] for m in w['meals']) for w in week],
                 'served': [sum(m['served'] + m['extra'] for m in w['meals']) for w in week]}
    return render_template('kitchen/dashboard.html', hall=hall, today=today, tomorrow=tomorrow,
                           t=meal_svc.day_summary(hall, today), tm=meal_svc.day_summary(hall, tomorrow),
                           menus_json=menus_json, week_json=week_json, menu_dates=menu_dates,
                           next_meal=meal_svc.next_meal())


@bp.route('/menu', methods=['POST'])
@roles_required('cook', 'admin', 'superadmin')
def post_menu():
    hall = _hall()
    if hall not in HALLS:
        flash('Not allowed.', 'danger')
        return redirect(url_for('kitchen.dashboard'))
    try:
        d = date.fromisoformat(request.form.get('date', ''))
    except ValueError:
        flash('Invalid date.', 'danger')
        return redirect(url_for('kitchen.dashboard'))
    for meal in MEAL_KEYS:
        items = request.form.get(meal, '').strip()
        row = DailyMenu.query.filter_by(hall=hall, date=d, meal_type=meal).first()
        if items:
            if not row:
                row = DailyMenu(hall=hall, date=d, meal_type=meal, items=items)
                db.session.add(row)
            row.items, row.posted_by = items[:500], current_user.id
        elif row:
            db.session.delete(row)
    db.session.commit()
    flash(f"Menu for {d.strftime('%A, %d %b')} saved — students can see it now.", 'success')
    return redirect(url_for('kitchen.dashboard', hall=hall if current_user.role != 'cook' else None))
