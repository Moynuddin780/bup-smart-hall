"""Complaints: students report problems; the hall office tracks them pending → in process → solved."""
import csv
import io
from datetime import datetime, timedelta

from flask import Blueprint, render_template, request, redirect, url_for, flash, abort, Response, send_file
from flask_login import login_required, current_user
from sqlalchemy import func

from app.extensions import db
from app.constants import (COMPLAINT_CATEGORIES, COMPLAINT_STATUS, COMPLAINT_PRIORITY, COMPLAINT_OVERDUE_DAYS,
                           COMPLAINT_REOPEN_DAYS)
from app.models import Complaint, ComplaintUpdate, StudentProfile, User
from app.security import roles_required, hall_arg, safe_next
from app.services import attachments, notify

bp = Blueprint('complaints', __name__, url_prefix='/complaints')

READERS = ('superadmin', 'admin', 'provost', 'registrar')


def _get(cid):
    c = db.session.get(Complaint, cid) or abort(404)
    if current_user.role == 'student':
        if c.user_id != current_user.id:
            abort(403)
    elif current_user.role not in READERS or not current_user.can_read_hall(c.hall):
        abort(403)
    return c


def can_reopen(c):
    return (c.status == 'resolved' and c.resolved_at is not None
            and datetime.now() - c.resolved_at <= timedelta(days=COMPLAINT_REOPEN_DAYS))


# ─────────────────────────── students ───────────────────────────
@bp.route('/mine', methods=['GET', 'POST'])
@roles_required('student')
def mine():
    p = current_user.student
    if request.method == 'POST':
        subject = request.form.get('subject', '').strip()[:150]
        description = request.form.get('description', '').strip()
        category = request.form.get('category', 'other')
        if not subject or not description or category not in COMPLAINT_CATEGORIES:
            flash('Choose a category and write a subject and the details.', 'warning')
            return redirect(url_for('complaints.mine'))
        c = Complaint(user_id=current_user.id, hall=p.hall, category=category, subject=subject,
                      description=description[:4000],
                      location=request.form.get('location', '').strip()[:80] or (f'Room {p.room_no}' if p.room_no else None),
                      priority='urgent' if request.form.get('urgent') else 'normal')
        db.session.add(c)
        db.session.flush()
        photo = request.files.get('photo')
        if photo and photo.filename:
            c.photo = attachments.save(photo, f'cmp{c.id}')
            if not c.photo:
                flash('The photo was skipped — please attach a JPG/PNG image.', 'warning')
        db.session.add(ComplaintUpdate(complaint=c, status='pending', note='Complaint submitted.', by_id=current_user.id))
        db.session.commit()
        flash(f'Complaint {c.ticket} submitted. You will get a notification when the hall office updates it.', 'success')
        return redirect(url_for('complaints.detail', cid=c.id))
    rows = Complaint.query.filter_by(user_id=current_user.id).order_by(Complaint.created_at.desc()).all()
    return render_template('complaints/mine.html', rows=rows, p=p, categories=COMPLAINT_CATEGORIES)


@bp.route('/<int:cid>/reopen', methods=['POST'])
@roles_required('student')
def reopen(cid):
    c = _get(cid)
    if not can_reopen(c):
        flash('This complaint can no longer be reopened — please submit a new one.', 'warning')
        return redirect(url_for('complaints.detail', cid=cid))
    note = request.form.get('note', '').strip()[:1000] or 'The problem is not solved yet.'
    c.status, c.resolved_at, c.updated_at = 'pending', None, datetime.now()
    db.session.add(ComplaintUpdate(complaint=c, status='pending', note=f'Reopened by student: {note}',
                                   by_id=current_user.id))
    db.session.commit()
    flash(f'{c.ticket} reopened. The hall office will look at it again.', 'info')
    return redirect(url_for('complaints.detail', cid=cid))


# ─────────────────────────── hall office ───────────────────────────
def _filtered():
    halls, hall_filter = hall_arg()
    q = Complaint.query.join(User, Complaint.user_id == User.id).filter(Complaint.hall.in_(halls))
    status = request.args.get('status', 'open')
    if status == 'open':
        q = q.filter(Complaint.status.in_(('pending', 'in_progress')))
    elif status in COMPLAINT_STATUS:
        q = q.filter(Complaint.status == status)
    category = request.args.get('category', '')
    if category in COMPLAINT_CATEGORIES:
        q = q.filter(Complaint.category == category)
    text = request.args.get('q', '').strip()
    if text:
        like = f'%{text}%'
        q = q.outerjoin(StudentProfile, StudentProfile.user_id == User.id).filter(
            Complaint.subject.ilike(like) | Complaint.description.ilike(like) | User.full_name.ilike(like)
            | StudentProfile.student_id.ilike(like) | Complaint.location.ilike(like))
    order = {'urgent': 0, 'high': 1, 'normal': 2}
    rows = q.order_by(Complaint.created_at.desc()).all()
    if status in ('open', 'pending', 'in_progress'):
        rows.sort(key=lambda c: (order.get(c.priority, 3), c.created_at))   # most urgent, oldest first
    return halls, hall_filter, rows, {'status': status, 'category': category, 'q': text}


@bp.route('/')
@roles_required(*READERS)
def index():
    halls, hall_filter, rows, f = _filtered()
    counts = dict(db.session.query(Complaint.status, func.count(Complaint.id))
                  .filter(Complaint.hall.in_([hall_filter] if hall_filter else halls))
                  .group_by(Complaint.status).all())
    overdue_before = datetime.now() - timedelta(days=COMPLAINT_OVERDUE_DAYS)
    return render_template('complaints/index.html', rows=rows, f=f, hall_filter=hall_filter, counts=counts,
                           overdue_before=overdue_before, categories=COMPLAINT_CATEGORIES)


@bp.route('/export')
@roles_required(*READERS)
def export():
    _, hall_filter, rows, f = _filtered()
    out = io.StringIO()
    out.write('﻿')                           # Excel opens UTF-8 correctly
    w = csv.writer(out)
    w.writerow(['Ticket', 'Submitted', 'Hall', 'Student ID', 'Student', 'Room', 'Category', 'Subject', 'Details',
                'Location', 'Priority', 'Status', 'Hall office reply', 'Handled by', 'Solved at'])
    for c in rows:
        sp = c.student.student if c.student else None
        w.writerow([c.ticket, c.created_at.strftime('%Y-%m-%d %H:%M'), c.hall, sp.student_id if sp else '',
                    c.student.full_name if c.student else '', sp.room_no if sp else '',
                    COMPLAINT_CATEGORIES.get(c.category, {}).get('label', c.category), c.subject, c.description,
                    c.location or '', COMPLAINT_PRIORITY.get(c.priority, {}).get('label', c.priority),
                    COMPLAINT_STATUS[c.status]['label'], c.admin_note or '',
                    c.handler.full_name if c.handler else '', c.resolved_at.strftime('%Y-%m-%d %H:%M') if c.resolved_at else ''])
    return Response(out.getvalue(), mimetype='text/csv', headers={
        'Content-Disposition': f'attachment; filename=complaints_{hall_filter or "all"}_{datetime.now():%Y%m%d}.csv'})


@bp.route('/<int:cid>')
@login_required
def detail(cid):
    c = _get(cid)
    return render_template('complaints/detail.html', c=c, statuses=COMPLAINT_STATUS, priorities=COMPLAINT_PRIORITY,
                           categories=COMPLAINT_CATEGORIES, can_write=current_user.can_write_hall(c.hall),
                           can_reopen=current_user.id == c.user_id and can_reopen(c))


@bp.route('/<int:cid>/update', methods=['POST'])
@roles_required('superadmin', 'admin')
def update(cid):
    c = _get(cid)
    if not current_user.can_write_hall(c.hall):
        abort(403)
    status = request.form.get('status', c.status)
    note = request.form.get('note', '').strip()[:2000]
    priority = request.form.get('priority', c.priority)
    if status not in COMPLAINT_STATUS or priority not in COMPLAINT_PRIORITY:
        abort(400)
    changed = status != c.status
    if not changed and not note and priority == c.priority:
        flash('Nothing to update.', 'info')
        return redirect(safe_next(url_for('complaints.detail', cid=cid)))
    c.priority, c.updated_at, c.handled_by = priority, datetime.now(), current_user.id
    if note:
        c.admin_note = note
    if changed:
        c.status = status
        c.resolved_at = datetime.now() if status == 'resolved' else None
    db.session.add(ComplaintUpdate(complaint=c, status=status if changed else None,
                                   note=note or None, by_id=current_user.id))
    if changed or note:
        label = COMPLAINT_STATUS[c.status]['label']
        title = {'resolved': f'✅ Solved: {c.subject}', 'in_progress': f'In process: {c.subject}',
                 'rejected': f'Closed: {c.subject}'}.get(status, f'Update on {c.ticket}') if changed \
            else f'Reply on {c.ticket}: {c.subject}'
        msg = (f'Your complaint {c.ticket} is now "{label}".' if changed else f'The hall office replied on {c.ticket}.') \
            + (f'\n\n{note}' if note else '') \
            + ('\n\nIf the problem is still there, you can reopen it within '
               f'{COMPLAINT_REOPEN_DAYS} days.' if c.status == 'resolved' else '')
        notify.send([c.user_id], title, msg, type='success' if c.status == 'resolved' else 'info',
                    link=url_for('complaints.detail', cid=c.id), sender=current_user)
    db.session.commit()
    flash(f'{c.ticket} updated — {COMPLAINT_STATUS[c.status]["label"]}. The student was notified.' if changed or note
          else f'{c.ticket} updated.', 'success')
    return redirect(safe_next(url_for('complaints.detail', cid=cid)))


@bp.route('/<int:cid>/photo')
@login_required
def photo(cid):
    c = _get(cid)
    if not c.photo:
        abort(404)
    try:
        return send_file(attachments.path_of(c.photo), max_age=300)
    except FileNotFoundError:
        abort(404)
