"""Notice board: programs and announcements posted by the hall office; everyone else reads."""
from datetime import date, datetime

from flask import Blueprint, render_template, request, redirect, url_for, flash, abort, send_file
from flask_login import login_required, current_user
from sqlalchemy import or_

from app.extensions import db
from app.constants import HALLS, MONITOR_ROLES, NOTICE_CATEGORIES
from app.models import Announcement, User
from app.security import roles_required
from app.services import attachments, notify

bp = Blueprint('board', __name__, url_prefix='/board')


def viewer_halls(user):
    return user.readable_halls if user.is_monitor else ([user.hall] if user.hall in HALLS else [])


def visible_query(user):
    q = Announcement.query.filter(or_(Announcement.hall.is_(None), Announcement.hall.in_(viewer_halls(user))))
    if not user.is_monitor:
        q = q.filter(or_(Announcement.expires_on.is_(None), Announcement.expires_on >= date.today()))
    return q


def can_manage(a):
    u = current_user
    return (u.role == 'superadmin' or a.created_by == u.id
            or (u.role in MONITOR_ROLES and a.hall is not None and u.can_write_hall(a.hall)))


def upcoming_events(user, limit=4):
    return (visible_query(user).filter(Announcement.event_at >= datetime.now())
            .order_by(Announcement.event_at).limit(limit).all())


def latest(user, limit=3):
    return (visible_query(user).order_by(Announcement.pinned.desc(), Announcement.created_at.desc())
            .limit(limit).all())


def _get(nid):
    a = db.session.get(Announcement, nid) or abort(404)
    if a.hall is not None and a.hall not in viewer_halls(current_user):
        abort(403)
    return a


@bp.route('/')
@login_required
def index():
    cat = request.args.get('category', '')
    q = visible_query(current_user)
    if cat in NOTICE_CATEGORIES:
        q = q.filter(Announcement.category == cat)
    page = request.args.get('page', 1, type=int)
    pg = (q.order_by(Announcement.pinned.desc(), Announcement.created_at.desc())
          .paginate(page=page, per_page=20, error_out=False))
    return render_template('board/index.html', pg=pg, cat=cat, categories=NOTICE_CATEGORIES,
                           events=upcoming_events(current_user, 6), can_post=current_user.is_monitor,
                           can_manage=can_manage)


def _save(a):
    f = request.form
    title, body = f.get('title', '').strip()[:200], f.get('body', '').strip()
    target = f.get('hall', '')
    halls = current_user.readable_halls
    if target == 'all' and len(halls) == len(HALLS):
        hall = None
    elif target in halls:
        hall = target
    else:
        hall = halls[0] if len(halls) == 1 else False
    if not title or not body or hall is False:
        return 'Title, details and the hall are required.'
    event_at = None
    if f.get('event_date'):
        try:
            event_at = datetime.fromisoformat(f'{f["event_date"]}T{f.get("event_time") or "00:00"}')
        except ValueError:
            return 'Invalid program date or time.'
    try:
        expires_on = date.fromisoformat(f['expires_on']) if f.get('expires_on') else None
    except ValueError:
        return 'Invalid "show until" date.'
    a.title, a.body, a.hall = title, body[:10000], hall
    a.category = f.get('category') if f.get('category') in NOTICE_CATEGORIES else 'general'
    a.event_at, a.venue = event_at, f.get('venue', '').strip()[:120] or None
    a.pinned, a.expires_on, a.updated_at = bool(f.get('pinned')), expires_on, datetime.now()
    up = request.files.get('attachment')
    if up and up.filename:
        name = attachments.save(up, 'notice', allow_pdf=True)
        if not name:
            return 'The attachment must be a PDF or an image (JPG/PNG/WEBP).'
        attachments.remove(a.attachment)
        a.attachment, a.attachment_name = name, up.filename[-255:]
    elif f.get('remove_attachment') and a.attachment:
        attachments.remove(a.attachment)
        a.attachment = a.attachment_name = None
    return None


@bp.route('/new', methods=['GET', 'POST'])
@roles_required(*MONITOR_ROLES)
def new():
    a = Announcement(created_by=current_user.id)
    if request.method == 'POST':
        err = _save(a)
        if err:
            flash(err, 'warning')
            return render_template('board/form.html', a=a, form=request.form, categories=NOTICE_CATEGORIES)
        db.session.add(a)
        db.session.flush()
        n = 0
        if request.form.get('notify'):
            q = User.query.filter(User.is_active.is_(True),
                                  User.hall.in_([a.hall] if a.hall else list(HALLS)))
            n = notify.send([u.id for u in q.all()], f'📢 {a.title}', a.body[:500] + ('…' if len(a.body) > 500 else ''),
                            type='alert' if a.category == 'urgent' else 'info',
                            link=url_for('board.index', _anchor=f'n{a.id}'), sender=current_user)
        db.session.commit()
        flash('Notice published' + (f' and {n} people notified.' if n else '.'), 'success')
        return redirect(url_for('board.index', _anchor=f'n{a.id}'))
    return render_template('board/form.html', a=None, form={}, categories=NOTICE_CATEGORIES)


@bp.route('/<int:nid>/edit', methods=['GET', 'POST'])
@roles_required(*MONITOR_ROLES)
def edit(nid):
    a = _get(nid)
    if not can_manage(a):
        abort(403)
    if request.method == 'POST':
        err = _save(a)
        if err:
            flash(err, 'warning')
            return render_template('board/form.html', a=a, form=request.form, categories=NOTICE_CATEGORIES)
        db.session.commit()
        flash('Notice updated.', 'success')
        return redirect(url_for('board.index', _anchor=f'n{a.id}'))
    return render_template('board/form.html', a=a, form={}, categories=NOTICE_CATEGORIES)


@bp.route('/<int:nid>/delete', methods=['POST'])
@roles_required(*MONITOR_ROLES)
def delete(nid):
    a = _get(nid)
    if not can_manage(a):
        abort(403)
    attachments.remove(a.attachment)
    db.session.delete(a)
    db.session.commit()
    flash('Notice deleted.', 'info')
    return redirect(url_for('board.index'))


@bp.route('/<int:nid>/file')
@login_required
def file(nid):
    a = _get(nid)
    if not a.attachment or (a.expired and not current_user.is_monitor):
        abort(404)
    try:
        return send_file(attachments.path_of(a.attachment), download_name=a.attachment_name or a.attachment,
                         as_attachment=request.args.get('download') == '1', max_age=300)
    except FileNotFoundError:
        abort(404)
