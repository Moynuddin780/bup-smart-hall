"""Small JSON endpoints shared across pages."""
from datetime import date

from flask import Blueprint, jsonify, request
from flask_login import login_required, current_user

from app.extensions import db
from app.constants import MEALS
from app.models import User, StudentProfile
from app.security import roles_required
from app.services import meals as meal_svc

bp = Blueprint('api', __name__, url_prefix='/api')


@bp.route('/clock')
@login_required
def clock():
    cur = meal_svc.current_meal()
    nxt, at = meal_svc.next_meal()
    first = meal_svc.first_editable_date()
    return jsonify({'current_meal': cur, 'current_label': MEALS[cur]['label'] if cur else None,
                    'next_meal': nxt, 'next_at': at.isoformat() if at else None,
                    'next_cutoff': meal_svc.cutoff_for(first).isoformat()})


@bp.route('/students/search')
@roles_required('superadmin', 'admin', 'provost', 'registrar')
def search_students():
    q = request.args.get('q', '').strip()
    hall = request.args.get('hall', '')
    halls = [hall] if hall in current_user.readable_halls else current_user.readable_halls
    if len(q) < 2:
        return jsonify([])
    like = f'%{q}%'
    rows = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
            .filter(StudentProfile.hall.in_(halls), User.is_active.is_(True))
            .filter(User.full_name.ilike(like) | StudentProfile.student_id.ilike(like)
                    | StudentProfile.meal_id.ilike(like))
            .limit(20).all())
    return jsonify([{'student_id': p.student_id, 'name': p.name, 'room_no': p.room_no or '',
                     'meal_id': p.meal_id} for p in rows])


@bp.route('/students/<int:pid>/meals', methods=['POST'])
@roles_required('superadmin', 'admin')
def override_meal(pid):
    """Hall admin override — not bound by the 2 AM deadline."""
    p = db.session.get(StudentProfile, pid)
    if not p or not current_user.can_write_hall(p.hall):
        return jsonify({'ok': False, 'msg': 'Not allowed.'}), 403
    data = request.get_json(silent=True) or {}
    try:
        d = date.fromisoformat(data.get('date', ''))
    except ValueError:
        return jsonify({'ok': False, 'msg': 'Invalid date.'}), 400
    ok, msg = meal_svc.set_pref(p.user_id, d, data.get('meal'), bool(data.get('value')), current_user,
                                enforce_cutoff=False)
    return jsonify({'ok': ok, 'msg': msg}), (200 if ok else 400)
