import os
from datetime import date, timedelta

from flask import Blueprint, render_template, redirect, url_for, send_from_directory, current_app, abort, Response
from flask_login import login_required, current_user

from app.extensions import db
from app.constants import HALLS
from app.models import User, StudentProfile, Alert, ServiceSession, DiningVisit, MealRecord, Complaint
from app.security import roles_required, home_for
from app.services import meals as meal_svc, movement, students as student_svc, billing

bp = Blueprint('main', __name__)

DEFAULT_AVATAR_SVG = '''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 120 120">
<rect width="120" height="120" fill="#e8ecf6"/><circle cx="60" cy="46" r="22" fill="#b7c1da"/>
<path d="M18 112c4-24 22-36 42-36s38 12 42 36z" fill="#b7c1da"/></svg>'''


@bp.route('/')
def index():
    if current_user.is_authenticated:
        return redirect(home_for(current_user))
    return redirect(url_for('auth.login'))


@bp.route('/dashboard')
@roles_required('superadmin', 'admin', 'provost', 'registrar')
def dashboard():
    today = date.today()
    halls = current_user.readable_halls
    cards = []
    month = billing.this_month()
    for h in halls:
        bill = billing.compute(h, month)['summary']
        cards.append({
            'complaints': dict(db.session.query(Complaint.status, db.func.count(Complaint.id))
                               .filter(Complaint.hall == h, Complaint.status.in_(('pending', 'in_progress')))
                               .group_by(Complaint.status).all()),
            'bill': bill,
            'hall': h, 'info': HALLS[h],
            'gate': movement.hall_stats(h),
            'today': meal_svc.day_summary(h, today),
            'tomorrow': meal_svc.day_summary(h, today + timedelta(days=1)),
            'series': movement.daily_series(h),
            'sessions': ServiceSession.query.filter_by(hall=h, date=today).all(),
        })
    alerts = (Alert.query.filter(Alert.hall.in_(halls), Alert.resolved.is_(False))
              .order_by(Alert.created_at.desc()).limit(5).all())
    # SmartDine's "unauthorized" list: came to dining without a meal, or served extra — last 7 days
    since = today - timedelta(days=6)
    no_meal = (DiningVisit.query.filter(DiningVisit.hall.in_(halls), DiningVisit.entitled.is_(False),
                                        DiningVisit.date >= since)
               .order_by(DiningVisit.seen_at.desc()).limit(10).all())
    extra = (MealRecord.query.filter(MealRecord.hall.in_(halls), MealRecord.entitled.is_(False),
                                     MealRecord.date >= since)
             .order_by(MealRecord.served_at.desc()).limit(10).all())
    return render_template('dashboard.html', cards=cards, recent=movement.recent(halls, 12),
                           alerts=alerts, today=today, no_meal=no_meal, extra=extra)


# ─────────────────────────── media (served only to signed-in users) ───────────────────────────
def _can_view_student(profile):
    u = current_user
    if u.role == 'student':
        return u.id == profile.user_id
    if u.role in ('cook', 'distributor'):
        return u.hall == profile.hall
    return u.can_read_hall(profile.hall)


@bp.route('/media/user/<int:user_id>/photo')
@login_required
def user_photo(user_id):
    u = db.session.get(User, user_id) or abort(404)
    if u.student and not _can_view_student(u.student):
        abort(403)
    kind, name = student_svc.photo_source(u)
    if kind == 'avatar':
        resp = send_from_directory(current_app.config['AVATARS_DIR'], name)
    elif kind == 'face':
        resp = send_from_directory(student_svc.face_dir(u.student), name)
    else:
        resp = Response(DEFAULT_AVATAR_SVG, mimetype='image/svg+xml')
    resp.headers['Cache-Control'] = 'private, max-age=300'
    return resp


@bp.route('/media/face/<int:profile_id>/<path:filename>')
@login_required
def face_photo(profile_id, filename):
    p = db.session.get(StudentProfile, profile_id) or abort(404)
    if current_user.role == 'student' or not current_user.can_read_hall(p.hall):
        abort(403)
    folder = student_svc.face_dir(p)
    if not os.path.isfile(os.path.join(folder, os.path.basename(filename))):
        abort(404)
    return send_from_directory(folder, os.path.basename(filename))
