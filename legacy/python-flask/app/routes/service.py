"""
Meal distribution counter.

Flow: distributor opens the meal (Breakfast/Lunch/Dinner) when its time comes →
types a student's meal ID → sees the student's photo + today's entitlement →
marks served. Counters (expected / served / remaining / extra) update instantly.
"""
from datetime import date, datetime, timedelta

from flask import Blueprint, render_template, request, jsonify, redirect, url_for, flash, abort
from flask_login import current_user

from app.extensions import db
from app.constants import HALLS, MEAL_KEYS, MEALS
from app.models import MealRecord, StudentProfile, User, ServiceSession
from app.security import roles_required
from app.services import meals as meal_svc

bp = Blueprint('service', __name__, url_prefix='/serve')

ROLES = ('distributor', 'admin', 'superadmin')
UNDO_WINDOW = timedelta(minutes=15)


def _hall():
    if current_user.role == 'distributor':
        return current_user.hall
    h = request.args.get('hall') or (request.get_json(silent=True) or {}).get('hall') \
        or (current_user.writable_halls or [None])[0]
    if h not in HALLS or not current_user.can_write_hall(h):
        abort(403)
    return h


def _session_or_error(hall, meal):
    s = meal_svc.open_session(hall, date.today(), meal)
    if not s or not s.is_open:
        return None, (jsonify({'ok': False, 'msg': f'{MEALS[meal]["label"]} service is not running. Start it first.'}), 409)
    return s, None


def _student_payload(p, meal):
    st = meal_svc.student_meal_state(p, date.today(), meal)
    r = st['record']
    return {
        'id': p.id, 'user_id': p.user_id, 'name': p.name, 'meal_id': p.meal_id,
        'student_id': p.student_id, 'room': p.room_no or '—', 'department': p.department or '',
        'batch': p.batch or '', 'photo': url_for('main.user_photo', user_id=p.user_id),
        'meal_on': st['meal_on'], 'dining_enabled': st['dining_enabled'],
        'served': bool(r),
        'served_at': r.served_at.strftime('%I:%M %p') if r else None,
        'served_by': (r.server.full_name if r and r.server else ('Camera' if r and r.method == 'camera' else None)),
        'served_extra': bool(r and not r.entitled),
        'seen_at': st['visit'].seen_at.strftime('%I:%M %p') if st['visit'] else None,
    }


def _stats(hall, meal):
    s = meal_svc.day_summary(hall, date.today())
    m = next(x for x in s['meals'] if x['key'] == meal)
    return {k: m[k] for k in ('planned', 'served', 'extra', 'remaining', 'pct')}


@bp.route('/')
@roles_required(*ROLES)
def home():
    hall = _hall()
    today = date.today()
    sessions = {s.meal_type: s for s in ServiceSession.query.filter_by(hall=hall, date=today).all()}
    return render_template('service/home.html', hall=hall, summary=meal_svc.day_summary(hall, today),
                           sessions=sessions, serviceable=meal_svc.serviceable_meal(),
                           grace=meal_svc.get_grace_minutes())


@bp.route('/<meal>/start', methods=['POST'])
@roles_required(*ROLES)
def start(meal):
    if meal not in MEAL_KEYS:
        abort(404)
    hall = _hall()
    allowed = meal_svc.serviceable_meal()
    if meal != allowed and current_user.role == 'distributor':
        s, e = meal_svc.get_schedule()[meal]
        flash(f"{MEALS[meal]['label']} can be started only during its time "
              f"({s:%I:%M %p} – {e:%I:%M %p}, ±{meal_svc.get_grace_minutes()} min).", 'warning')
        return redirect(url_for('service.home'))
    meal_svc.start_session(hall, meal, current_user)
    return redirect(url_for('service.console', meal=meal, hall=hall if current_user.role != 'distributor' else None))


@bp.route('/<meal>')
@roles_required(*ROLES)
def console(meal):
    if meal not in MEAL_KEYS:
        abort(404)
    hall = _hall()
    s = meal_svc.open_session(hall, date.today(), meal)
    if not s:
        flash(f"Start {MEALS[meal]['label']} service first.", 'warning')
        return redirect(url_for('service.home', hall=hall if current_user.role != 'distributor' else None))
    return render_template('service/console.html', hall=hall, meal=meal, sess=s, stats=_stats(hall, meal))


@bp.route('/<meal>/lookup')
@roles_required(*ROLES)
def lookup(meal):
    hall = _hall()
    if meal not in MEAL_KEYS:
        abort(404)
    matches = meal_svc.find_students(hall, request.args.get('q', ''))
    return jsonify({'ok': True, 'results': [_student_payload(p, meal) for p in matches]})


@bp.route('/<meal>/mark', methods=['POST'])
@roles_required(*ROLES)
def mark(meal):
    hall = _hall()
    if meal not in MEAL_KEYS:
        abort(404)
    _, err = _session_or_error(hall, meal)
    if err:
        return err
    data = request.get_json(silent=True) or {}
    p = db.session.get(StudentProfile, int(data.get('profile_id', 0) or 0))
    if not p or p.hall != hall or not p.active:
        return jsonify({'ok': False, 'msg': 'Student not found in this hall.'}), 404
    rec, created, msg = meal_svc.record_meal(p, date.today(), meal, actor=current_user, method='counter',
                                             allow_extra=bool(data.get('extra')))
    if not created:
        return jsonify({'ok': False, 'msg': msg, 'student': _student_payload(p, meal),
                        'stats': _stats(hall, meal)}), 409
    return jsonify({'ok': True, 'msg': f'{p.name} — served.', 'student': _student_payload(p, meal),
                    'record_id': rec.id, 'stats': _stats(hall, meal)})


@bp.route('/<meal>/undo/<int:rid>', methods=['POST'])
@roles_required(*ROLES)
def undo(meal, rid):
    hall = _hall()
    r = db.session.get(MealRecord, rid)
    if not r or r.hall != hall or r.date != date.today() or r.meal_type != meal:
        return jsonify({'ok': False, 'msg': 'Record not found.'}), 404
    if current_user.role == 'distributor' and (r.served_by != current_user.id
                                               or datetime.now() - r.served_at > UNDO_WINDOW):
        return jsonify({'ok': False, 'msg': 'You can undo only your own marks within 15 minutes.'}), 403
    db.session.delete(r)
    db.session.commit()
    return jsonify({'ok': True, 'stats': _stats(hall, meal)})


@bp.route('/<meal>/feed')
@roles_required(*ROLES)
def feed(meal):
    """Live counters + latest served list (polled every few seconds; shared by all counters)."""
    hall = _hall()
    if meal not in MEAL_KEYS:
        abort(404)
    recs = (MealRecord.query.filter_by(hall=hall, date=date.today(), meal_type=meal)
            .order_by(MealRecord.served_at.desc()).limit(25).all())
    s = meal_svc.open_session(hall, date.today(), meal)
    return jsonify({'ok': True, 'open': bool(s and s.is_open), 'stats': _stats(hall, meal), 'recent': [{
        'id': r.id, 'name': r.student.full_name, 'meal_id': r.student.student.meal_id if r.student.student else '',
        'time': r.served_at.strftime('%I:%M:%S %p'), 'extra': not r.entitled, 'method': r.method,
        'by': r.server.full_name if r.server else ('Camera' if r.method == 'camera' else ''),
        'mine': r.served_by == current_user.id,
        'can_undo': current_user.role != 'distributor' or (
            r.served_by == current_user.id and datetime.now() - r.served_at <= UNDO_WINDOW),
        'photo': url_for('main.user_photo', user_id=r.user_id),
    } for r in recs]})


@bp.route('/<meal>/pending')
@roles_required(*ROLES)
def pending(meal):
    """Students whose meal is ON but who have not been served yet."""
    hall = _hall()
    if meal not in MEAL_KEYS:
        abort(404)
    rows = meal_svc.pending_students(hall, date.today(), meal)
    return jsonify({'ok': True, 'results': [{
        'id': row['p'].id, 'name': row['p'].name, 'meal_id': row['p'].meal_id,
        'room': row['p'].room_no or '—', 'photo': url_for('main.user_photo', user_id=row['p'].user_id),
        'seen': row['visit'].seen_at.strftime('%I:%M %p') if row['visit'] else None,
    } for row in rows]})


@bp.route('/<meal>/end', methods=['POST'])
@roles_required(*ROLES)
def end(meal):
    hall = _hall()
    s = meal_svc.open_session(hall, date.today(), meal)
    if s and s.is_open:
        s.ended_at, s.ended_by = datetime.now(), current_user.id
        db.session.commit()
        st = _stats(hall, meal)
        flash(f"{MEALS[meal]['label']} service closed — {st['served']} served, "
              f"{st['remaining']} did not come, {st['extra']} extra.", 'success')
    return redirect(url_for('service.home', hall=hall if current_user.role != 'distributor' else None))
