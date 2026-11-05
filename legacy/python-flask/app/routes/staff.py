"""
Staff accounts.
- Super admin: every staff role in any hall.
- Hall admin: cooks and meal distributors of their own hall.
"""
from flask import Blueprint, render_template, request, redirect, url_for, flash, abort
from flask_login import current_user

from app.extensions import db
from app.constants import HALLS, ROLES, STAFF_ROLES
from app.models import User
from app.security import roles_required

bp = Blueprint('staff', __name__, url_prefix='/staff')


def manageable_roles():
    return STAFF_ROLES if current_user.role == 'superadmin' else ['cook', 'distributor']


def _can_manage(u):
    if u.role not in manageable_roles() or u.id == current_user.id:
        return False
    return current_user.role == 'superadmin' or u.hall == current_user.hall


@bp.route('/')
@roles_required('superadmin', 'admin')
def index():
    q = User.query.filter(User.role.in_(manageable_roles()))
    if current_user.role == 'admin':
        q = q.filter(User.hall == current_user.hall)
    users = q.order_by(User.role, User.hall, User.full_name).all()
    groups = [(r, ROLES[r], [u for u in users if u.role == r]) for r in manageable_roles()]
    return render_template('staff/index.html', groups=groups)


def _apply(u, f, creating):
    u.full_name = f.get('full_name', '').strip() or u.full_name or u.username
    u.email = f.get('email', '').strip() or None
    u.phone = f.get('phone', '').strip() or None
    role = f.get('role', u.role)
    if role not in manageable_roles():
        return 'Invalid role.'
    u.role = role
    if ROLES[role]['hall_bound']:
        hall = f.get('hall') if current_user.role == 'superadmin' else current_user.hall
        if hall not in HALLS:
            return 'Select a hall for this role.'
        u.hall = hall
    else:
        u.hall = None
    pw = f.get('password', '')
    if creating and len(pw) < 6:
        return 'Password must be at least 6 characters.'
    if pw:
        if len(pw) < 6:
            return 'Password must be at least 6 characters.'
        u.set_password(pw)
    return None


@bp.route('/add', methods=['GET', 'POST'])
@roles_required('superadmin', 'admin')
def add():
    if request.method == 'POST':
        uname = request.form.get('username', '').strip()
        if not uname or User.query.filter_by(username=uname).first():
            flash('Username is empty or already taken.', 'danger')
            return render_template('staff/form.html', u=None, roles=manageable_roles(), form=request.form)
        u = User(username=uname, role=request.form.get('role', ''), full_name='')
        err = _apply(u, request.form, creating=True)
        if err:
            flash(err, 'danger')
            return render_template('staff/form.html', u=None, roles=manageable_roles(), form=request.form)
        db.session.add(u)
        db.session.commit()
        flash(f'{u.role_label} account “{uname}” created.', 'success')
        return redirect(url_for('staff.index'))
    return render_template('staff/form.html', u=None, roles=manageable_roles(),
                           form={'role': request.args.get('role', '')})


@bp.route('/<int:uid>/edit', methods=['GET', 'POST'])
@roles_required('superadmin', 'admin')
def edit(uid):
    u = db.session.get(User, uid) or abort(404)
    if not _can_manage(u):
        abort(403)
    if request.method == 'POST':
        err = _apply(u, request.form, creating=False)
        u.is_active = request.form.get('active') == 'on'
        if err:
            db.session.rollback()
            flash(err, 'danger')
        else:
            db.session.commit()
            flash('Account updated.', 'success')
            return redirect(url_for('staff.index'))
    return render_template('staff/form.html', u=u, roles=manageable_roles(), form={})


@bp.route('/<int:uid>/delete', methods=['POST'])
@roles_required('superadmin', 'admin')
def delete(uid):
    u = db.session.get(User, uid) or abort(404)
    if not _can_manage(u):
        abort(403)
    db.session.delete(u)
    db.session.commit()
    flash('Account deleted.', 'success')
    return redirect(url_for('staff.index'))
