"""Gate entry/exit (HallGuard): live cameras, manual log, who's inside, logs, alerts."""
import csv
import io
from datetime import datetime, date, time

from flask import (Blueprint, render_template, request, jsonify, abort, Response,
                   flash, redirect, url_for, current_app)
from flask_login import current_user

from app.extensions import db
from app.constants import HALLS
from app.models import User, StudentProfile, MovementLog, Alert, CameraConfig
from app.security import roles_required, require_hall_read, require_hall_write, hall_arg
from app.services import cameras, face, movement, pipelines

bp = Blueprint('gate', __name__, url_prefix='/gate')

READERS = ('superadmin', 'admin', 'provost', 'registrar')
WRITERS = ('superadmin', 'admin')


@bp.route('/<hall>')
@roles_required(*WRITERS)
def console(hall):
    if hall not in HALLS:
        abort(404)
    require_hall_write(hall)
    cams = {c.slot: c for c in CameraConfig.query.filter_by(hall=hall).all()}
    return render_template('gate/console.html', hall=hall, engine=face.engine_status(),
                           cam_in=cameras.mask_url(cams['gate_in'].url if 'gate_in' in cams else ''),
                           cam_out=cameras.mask_url(cams['gate_out'].url if 'gate_out' in cams else ''))


def _check(hall, direction):
    if hall not in HALLS or direction not in ('in', 'out'):
        abort(404)
    require_hall_write(hall)


@bp.route('/<hall>/start/<direction>', methods=['POST'])
@roles_required(*WRITERS)
def start(hall, direction):
    _check(hall, direction)
    _, created = pipelines.start_slot(hall, f'gate_{direction}', started_by=current_user.username)
    return jsonify({'status': 'started' if created else 'already_running'})


@bp.route('/<hall>/stop/<direction>', methods=['POST'])
@roles_required(*WRITERS)
def stop(hall, direction):
    _check(hall, direction)
    s, was_auto = pipelines.stop_slot(hall, f'gate_{direction}')
    return jsonify({'status': 'stopped' if s else 'not_running', 'saved': s.saved if s else 0,
                    'auto_disabled': was_auto})


@bp.route('/<hall>/feed/<direction>')
@roles_required(*WRITERS)
def feed(hall, direction):
    _check(hall, direction)
    return Response(cameras.mjpeg(pipelines.key_for(hall, f'gate_{direction}')),
                    mimetype='multipart/x-mixed-replace; boundary=frame',
                    headers={'Cache-Control': 'no-store', 'X-Accel-Buffering': 'no'})


@bp.route('/<hall>/detections/<direction>')
@roles_required(*WRITERS)
def detections(hall, direction):
    _check(hall, direction)
    return jsonify(pipelines.status(hall, f'gate_{direction}'))


@bp.route('/<hall>/manual', methods=['POST'])
@roles_required(*WRITERS)
def manual(hall):
    require_hall_write(hall)
    data = request.get_json(silent=True) or {}
    sid = (data.get('student_id') or '').strip()
    direction = data.get('direction', 'in')
    if direction not in ('in', 'out'):
        return jsonify({'status': 'error', 'msg': 'Invalid direction.'})
    p = StudentProfile.query.filter_by(student_id=sid, hall=hall).first()
    if not p:
        return jsonify({'status': 'error', 'msg': 'Student not found in this hall.'})
    movement.add_log(p.user, hall, direction, confidence=1.0, method='manual',
                     logged_by=current_user.username)
    db.session.commit()
    return jsonify({'status': 'ok', 'name': p.name})


# ─────────────────────────── monitoring ───────────────────────────
@bp.route('/inside')
@roles_required(*READERS)
def inside():
    halls, hall_filter = hall_arg()
    rows = []
    for h in halls:
        rows += movement.inside_list(h)
    rows.sort(key=lambda l: l.student.full_name if l.student else '')
    return render_template('gate/inside.html', rows=rows, hall_filter=hall_filter)


def _filtered_logs():
    halls, hall_filter = hall_arg()
    q = MovementLog.query.join(User, MovementLog.user_id == User.id).filter(MovementLog.hall.in_(halls))
    f = {'hall': hall_filter, 'date': request.args.get('date', ''),
         'direction': request.args.get('direction', ''), 'search': request.args.get('search', '').strip(),
         'method': request.args.get('method', '')}
    if f['date']:
        try:
            d = date.fromisoformat(f['date'])
            q = q.filter(MovementLog.timestamp >= datetime.combine(d, time.min),
                         MovementLog.timestamp <= datetime.combine(d, time.max))
        except ValueError:
            pass
    if f['direction'] in ('in', 'out'):
        q = q.filter(MovementLog.direction == f['direction'])
    if f['method'] in ('face', 'manual'):
        q = q.filter(MovementLog.method == f['method'])
    if f['search']:
        like = f"%{f['search']}%"
        q = q.filter(User.full_name.ilike(like) | User.username.ilike(like))
    return q.order_by(MovementLog.timestamp.desc()), f


@bp.route('/logs')
@roles_required(*READERS)
def logs():
    q, f = _filtered_logs()
    page = request.args.get('page', 1, type=int)
    pg = q.paginate(page=page, per_page=50, error_out=False)
    return render_template('gate/logs.html', pg=pg, f=f)


@bp.route('/logs/export')
@roles_required(*READERS)
def export():
    q, _ = _filtered_logs()
    out = io.StringIO()
    w = csv.writer(out)
    w.writerow(['Student ID', 'Name', 'Hall', 'Direction', 'Date', 'Time', 'Method', 'Confidence', 'Logged By'])
    for l in q.all():
        w.writerow([l.student.username, l.student.full_name, HALLS.get(l.hall, {}).get('name', l.hall),
                    'ENTRY' if l.direction == 'in' else 'EXIT', l.timestamp.date().isoformat(), l.time,
                    'Manual' if l.method == 'manual' else 'Face ID',
                    '' if l.method == 'manual' else f'{(l.confidence or 0) * 100:.0f}%', l.logged_by or ''])
    return Response(out.getvalue(), mimetype='text/csv', headers={
        'Content-Disposition': f'attachment; filename=movement_log_{datetime.now():%Y%m%d_%H%M%S}.csv'})


@bp.route('/logs/<int:log_id>/delete', methods=['POST'])
@roles_required(*WRITERS)
def delete_log(log_id):
    log = db.session.get(MovementLog, log_id) or abort(404)
    require_hall_write(log.hall)
    db.session.delete(log)
    db.session.commit()
    flash('Log deleted.', 'success')
    return redirect(request.referrer or url_for('gate.logs'))


@bp.route('/alerts')
@roles_required(*READERS)
def alerts():
    halls, hall_filter = hall_arg()
    show = request.args.get('show', 'open')
    kind = request.args.get('kind', '')
    q = Alert.query.filter(Alert.hall.in_(halls))
    if show == 'open':
        q = q.filter(Alert.resolved.is_(False))
    if kind in ('gate', 'dining'):
        q = q.filter(Alert.kind == kind)
    rows = q.order_by(Alert.created_at.desc()).limit(300).all()
    return render_template('gate/alerts.html', alerts=rows, show=show, kind=kind, hall_filter=hall_filter)


@bp.route('/alerts/<int:aid>/resolve', methods=['POST'])
@roles_required(*WRITERS)
def resolve_alert(aid):
    a = db.session.get(Alert, aid) or abort(404)
    require_hall_write(a.hall)
    a.resolved = True
    db.session.commit()
    return redirect(request.referrer or url_for('gate.alerts'))


@bp.route('/alerts/resolve-all', methods=['POST'])
@roles_required(*WRITERS)
def resolve_all():
    Alert.query.filter(Alert.hall.in_(current_user.writable_halls), Alert.resolved.is_(False)) \
        .update({'resolved': True}, synchronize_session=False)
    db.session.commit()
    flash('All alerts marked as resolved.', 'success')
    return redirect(url_for('gate.alerts'))
