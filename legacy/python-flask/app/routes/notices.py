"""Notices: hall admins broadcast; everyone has an inbox."""
from flask import Blueprint, render_template, request, redirect, url_for, flash
from flask_login import login_required, current_user

from app.extensions import db
from app.constants import HALLS
from app.models import User, Notification
from app.security import roles_required

bp = Blueprint('notices', __name__, url_prefix='/notices')

TARGETS = {'all': 'Everyone in the hall', 'student': 'Students only', 'cook': 'Cooks only',
           'distributor': 'Meal distributors only'}


@bp.route('/inbox')
@login_required
def inbox():
    rows = (Notification.query.filter_by(user_id=current_user.id)
            .order_by(Notification.created_at.desc()).limit(100).all())
    unread_ids = [n.id for n in rows if not n.is_read]
    if unread_ids:
        Notification.query.filter(Notification.id.in_(unread_ids)).update({'is_read': True}, synchronize_session=False)
        db.session.commit()
    return render_template('notices/inbox.html', rows=rows, unread_ids=set(unread_ids))


@bp.route('/', methods=['GET', 'POST'])
@roles_required('superadmin', 'admin')
def compose():
    if request.method == 'POST':
        title = request.form.get('title', '').strip()
        message = request.form.get('message', '').strip()
        target = request.form.get('target', 'all')
        halls = request.form.getlist('halls') if current_user.role == 'superadmin' else [current_user.hall]
        halls = [h for h in halls if h in current_user.writable_halls]
        if not title or not message or not halls:
            flash('Title, message and at least one hall are required.', 'warning')
            return redirect(url_for('notices.compose'))
        q = User.query.filter(User.hall.in_(halls), User.is_active.is_(True), User.id != current_user.id)
        if target in ('student', 'cook', 'distributor'):
            q = q.filter(User.role == target)
        n = 0
        for u in q.all():
            db.session.add(Notification(user_id=u.id, sender_id=current_user.id, title=title,
                                        message=message, type=request.form.get('type', 'info')))
            n += 1
        db.session.commit()
        flash(f'Notice sent to {n} user(s).', 'success')
        return redirect(url_for('notices.compose'))
    sent = (db.session.query(Notification.title, Notification.message, Notification.type,
                             db.func.max(Notification.created_at), db.func.count(Notification.id))
            .filter(Notification.sender_id == current_user.id)
            .group_by(Notification.title, Notification.message, Notification.type)
            .order_by(db.func.max(Notification.created_at).desc()).limit(30).all())
    return render_template('notices/compose.html', targets=TARGETS, sent=sent)
