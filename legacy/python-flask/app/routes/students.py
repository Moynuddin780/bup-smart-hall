"""Student management (admins write own hall; provost/registrar read)."""
from datetime import date, timedelta

from flask import Blueprint, render_template, redirect, url_for, flash, request, abort
from flask_login import current_user

from app.extensions import db
from app.constants import HALLS, FACULTIES, BLOOD_GROUPS, MEAL_KEYS
from app.models import (User, StudentProfile, MovementLog, MealRecord, MealPreference, Alert, Notification, DiningVisit,
                        Complaint, Payment)
from app.security import roles_required, require_hall_read, require_hall_write, hall_arg
from app.services import students as student_svc, meals as meal_svc, movement, face, billing, attachments

bp = Blueprint('students', __name__, url_prefix='/students')

READERS = ('superadmin', 'admin', 'provost', 'registrar')
WRITERS = ('superadmin', 'admin')


def _get(pid):
    p = db.session.get(StudentProfile, pid) or abort(404)
    require_hall_read(p.hall)
    return p


@bp.route('/')
@roles_required(*READERS)
def index():
    halls, hall_filter = hall_arg()
    q = request.args.get('q', '').strip()
    status = request.args.get('status', '')
    query = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
             .filter(StudentProfile.hall.in_(halls)))
    if q:
        like = f'%{q}%'
        query = query.filter(User.full_name.ilike(like) | StudentProfile.student_id.ilike(like)
                             | StudentProfile.meal_id.ilike(like) | StudentProfile.department.ilike(like)
                             | (StudentProfile.room_no == q))
    if status == 'active':
        query = query.filter(User.is_active.is_(True))
    elif status == 'inactive':
        query = query.filter(User.is_active.is_(False))
    elif status == 'nophotos':
        query = query.filter((StudentProfile.face_count == 0) | StudentProfile.face_count.is_(None))
    students = query.order_by(StudentProfile.hall, User.full_name).all()
    inside = set()
    for h in halls:
        inside |= {uid for uid, l in movement.last_direction_map(h).items() if l.direction == 'in'}
    return render_template('students/index.html', students=students, q=q, hall_filter=hall_filter,
                           status=status, inside=inside)


@bp.route('/add', methods=['GET', 'POST'])
@roles_required(*WRITERS)
def add():
    if request.method == 'POST':
        hall = request.form.get('hall', '') if current_user.role == 'superadmin' else current_user.hall
        require_hall_write(hall)
        profile, err = student_svc.create_student(request.form, hall, current_user)
        if err:
            flash(err, 'danger')
            return render_template('students/form.html', s=None, form=request.form,
                                   faculties=FACULTIES, blood_groups=BLOOD_GROUPS)
        saved = student_svc.save_face_photos(profile, request.files.getlist('photos'))
        db.session.commit()
        if saved:
            face.warm_student_async(student_svc.face_dir(profile))
        flash(f'Student {profile.name} added — Meal ID {profile.meal_id}. '
              f'Login: {profile.student_id} / initial password '
              f'{"(as set)" if request.form.get("password") else profile.student_id}.', 'success')
        return redirect(url_for('students.photos', pid=profile.id))
    suggested = {h: student_svc.next_meal_id(h) for h in current_user.writable_halls}
    return render_template('students/form.html', s=None, form={}, faculties=FACULTIES,
                           blood_groups=BLOOD_GROUPS, suggested=suggested)


@bp.route('/<int:pid>')
@roles_required(*READERS)
def detail(pid):
    p = _get(pid)
    logs = (MovementLog.query.filter_by(user_id=p.user_id)
            .order_by(MovementLog.timestamp.desc()).limit(200).all())
    records = (MealRecord.query.filter_by(user_id=p.user_id)
               .order_by(MealRecord.date.desc(), MealRecord.served_at.desc()).limit(60).all())
    visits = (DiningVisit.query.filter_by(user_id=p.user_id)
              .order_by(DiningVisit.date.desc(), DiningVisit.seen_at.desc()).limit(60).all())
    dates = meal_svc.planning_dates()
    prefs = meal_svc.get_pref_map(p.user_id, dates)
    month = date.today().replace(day=1)
    month_records = MealRecord.query.filter(MealRecord.user_id == p.user_id, MealRecord.date >= month).count()
    away = movement.away_duration(p.user_id, p.hall)
    complaints = Complaint.query.filter_by(user_id=p.user_id).order_by(Complaint.created_at.desc()).limit(20).all()
    return render_template('students/detail.html', p=p, logs=logs, records=records, visits=visits,
                           dates=dates, prefs=prefs, month_records=month_records,
                           away=movement.fmt_delta(away), photos=student_svc.list_face_photos(p),
                           can_write=current_user.can_write_hall(p.hall), complaints=complaints,
                           bill=billing.student_bill(p, billing.parse_month(request.args.get('month'))))


@bp.route('/<int:pid>/edit', methods=['GET', 'POST'])
@roles_required(*WRITERS)
def edit(pid):
    p = _get(pid)
    require_hall_write(p.hall)
    if request.method == 'POST':
        f = request.form
        new_name = f.get('full_name', '').strip()
        if new_name and new_name != p.user.full_name:
            student_svc.rename_face_folder(p, new_name)
            p.user.full_name = new_name
        meal_id = f.get('meal_id', '').strip().upper()
        if meal_id and meal_id != p.meal_id:
            if student_svc.meal_id_taken(meal_id, p.id):
                flash(f'Meal ID {meal_id} is already used.', 'danger')
                return redirect(url_for('students.edit', pid=pid))
            p.meal_id = meal_id
        for field in ('room_no', 'faculty', 'department', 'batch', 'blood_group',
                      'guardian_name', 'guardian_phone', 'home_address'):
            setattr(p, field, f.get(field, '').strip() or None)
        p.user.email = f.get('email', '').strip() or None
        p.user.phone = f.get('phone', '').strip() or None
        p.user.is_active = f.get('active') == 'on'
        p.meal_enabled = f.get('meal_enabled') == 'on'
        db.session.commit()
        face.invalidate()
        flash('Student updated.', 'success')
        return redirect(url_for('students.detail', pid=pid))
    return render_template('students/form.html', s=p, form={}, faculties=FACULTIES, blood_groups=BLOOD_GROUPS)


@bp.route('/<int:pid>/delete', methods=['POST'])
@roles_required(*WRITERS)
def delete(pid):
    p = _get(pid)
    require_hall_write(p.hall)
    name, user = p.name, p.user
    for model in (MovementLog, MealRecord, MealPreference, Alert, Notification, DiningVisit, Payment):
        model.query.filter_by(user_id=user.id).delete()
    for c in Complaint.query.filter_by(user_id=user.id).all():
        attachments.remove(c.photo)
        db.session.delete(c)
    student_svc.delete_face_folder(p)
    student_svc.remove_avatar(user)
    db.session.delete(user)
    db.session.commit()
    face.invalidate()
    flash(f'Student {name} and all their records were deleted.', 'success')
    return redirect(url_for('students.index'))


@bp.route('/<int:pid>/reset-password', methods=['POST'])
@roles_required(*WRITERS)
def reset_password(pid):
    p = _get(pid)
    require_hall_write(p.hall)
    p.user.set_password(p.student_id)
    p.user.must_change_password = True
    db.session.commit()
    flash(f'Password reset. {p.name} can sign in with {p.student_id} / {p.student_id}.', 'info')
    return redirect(url_for('students.detail', pid=pid))


@bp.route('/<int:pid>/photos', methods=['GET', 'POST'])
@roles_required(*WRITERS)
def photos(pid):
    p = _get(pid)
    require_hall_write(p.hall)
    if request.method == 'POST':
        n = student_svc.save_face_photos(p, request.files.getlist('photos'))
        db.session.commit()
        if n:
            face.warm_student_async(student_svc.face_dir(p))
        flash(f'{n} photo(s) uploaded.' if n else 'No valid images were selected.', 'success' if n else 'warning')
        return redirect(url_for('students.photos', pid=pid))
    return render_template('students/photos.html', p=p, photos=student_svc.list_face_photos(p))


@bp.route('/<int:pid>/photos/<path:filename>/delete', methods=['POST'])
@roles_required(*WRITERS)
def delete_photo(pid, filename):
    p = _get(pid)
    require_hall_write(p.hall)
    student_svc.delete_face_photo(p, filename)
    db.session.commit()
    face.warm_student_async(student_svc.face_dir(p))
    flash('Photo deleted.', 'success')
    return redirect(url_for('students.photos', pid=pid))


@bp.route('/cards')
@roles_required(*WRITERS)
def cards():
    """Printable meal ID cards for a hall."""
    halls, hall_filter = hall_arg()
    halls = [h for h in halls if current_user.can_write_hall(h)]
    ids = request.args.getlist('id', type=int)
    q = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
         .filter(StudentProfile.hall.in_(halls), User.is_active.is_(True)))
    if ids:
        q = q.filter(StudentProfile.id.in_(ids))
    return render_template('students/cards.html', students=q.order_by(StudentProfile.meal_id).all())
