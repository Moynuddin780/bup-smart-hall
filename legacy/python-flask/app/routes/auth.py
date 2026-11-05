from datetime import datetime
from urllib.parse import urlparse

from flask import Blueprint, render_template, redirect, url_for, flash, request
from flask_login import login_user, logout_user, login_required, current_user

from app.extensions import db
from app.models import User
from app.security import home_for
from app.services import students as student_svc

bp = Blueprint('auth', __name__)


@bp.route('/login', methods=['GET', 'POST'])
def login():
    if current_user.is_authenticated:
        return redirect(home_for(current_user))
    if request.method == 'POST':
        ident = request.form.get('username', '').strip()
        pw = request.form.get('password', '')
        user = User.query.filter((User.username == ident) | (User.email == ident)).first()
        if user is None and ident:
            # students may also sign in with their meal ID
            from app.models import StudentProfile
            sp = StudentProfile.query.filter(StudentProfile.meal_id == ident.upper()).first()
            user = sp.user if sp else None
        if user and user.is_active and user.check_password(pw):
            user.last_login = datetime.now()
            db.session.commit()
            login_user(user, remember=bool(request.form.get('remember')))
            nxt = request.args.get('next', '')
            if nxt and urlparse(nxt).netloc == '' and nxt.startswith('/'):
                return redirect(nxt)
            return redirect(home_for(user))
        flash('Invalid username or password.', 'danger')
    return render_template('auth/login.html')


@bp.route('/logout')
def logout():
    logout_user()
    flash('You have been signed out.', 'info')
    return redirect(url_for('auth.login'))


@bp.route('/account/password', methods=['GET', 'POST'])
@login_required
def change_password():
    if request.method == 'POST':
        cur = request.form.get('current_password', '')
        new = request.form.get('new_password', '')
        conf = request.form.get('confirm_password', '')
        if not current_user.check_password(cur):
            flash('Current password is incorrect.', 'danger')
        elif len(new) < 6:
            flash('New password must be at least 6 characters.', 'warning')
        elif new != conf:
            flash('New passwords do not match.', 'warning')
        elif new == cur:
            flash('Choose a password different from the current one.', 'warning')
        else:
            current_user.set_password(new)
            current_user.must_change_password = False
            db.session.commit()
            flash('Password updated successfully.', 'success')
            return redirect(home_for(current_user))
    return render_template('auth/change_password.html')


@bp.route('/account', methods=['GET', 'POST'])
@login_required
def account():
    if current_user.role == 'student':
        return redirect(url_for('student.profile'))
    if request.method == 'POST':
        action = request.form.get('action')
        if action == 'avatar':
            if student_svc.save_avatar(current_user, request.files.get('avatar')):
                flash('Profile picture updated.', 'success')
            else:
                flash('Please choose a valid image (JPG/PNG/WEBP).', 'warning')
        elif action == 'remove_avatar':
            student_svc.remove_avatar(current_user)
            flash('Profile picture removed.', 'info')
        else:
            current_user.full_name = request.form.get('full_name', current_user.full_name).strip() or current_user.full_name
            current_user.email = request.form.get('email', '').strip() or None
            current_user.phone = request.form.get('phone', '').strip() or None
            flash('Profile saved.', 'success')
        db.session.commit()
        return redirect(url_for('auth.account'))
    return render_template('auth/account.html')
