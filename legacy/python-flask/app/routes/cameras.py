"""Camera configuration (gate + dining) and the dining-hall face-recognition monitor."""
from datetime import date

from flask import Blueprint, render_template, request, jsonify, abort, Response
from flask_login import current_user

from app.extensions import db
from app.constants import HALLS
from app.models import CameraConfig
from app.security import roles_required, require_hall_write
from app.services import cameras, face, meals as meal_svc, pipelines

bp = Blueprint('cameras', __name__, url_prefix='/cameras')

WRITERS = ('superadmin', 'admin')
DINING_SLOTS = ['dining_1', 'dining_2', 'dining_3', 'dining_4']
STREAM_HEADERS = {'Cache-Control': 'no-store', 'X-Accel-Buffering': 'no'}


@bp.route('/')
@roles_required(*WRITERS)
def config():
    configs = {h: CameraConfig.query.filter_by(hall=h).order_by(CameraConfig.id).all()
               for h in current_user.writable_halls}
    return render_template('cameras/config.html', configs=configs, engine=face.engine_status(),
                           ffmpeg=bool(cameras.FFMPEG_BIN))


@bp.route('/api/config', methods=['GET', 'POST'])
@roles_required(*WRITERS)
def config_api():
    if request.method == 'GET':
        return jsonify({h: {c.slot: {'url': c.url or '', 'enabled': bool(c.enabled)}
                            for c in CameraConfig.query.filter_by(hall=h).all()}
                        for h in current_user.writable_halls})
    data = request.get_json(silent=True) or {}
    changed = []
    for h, slots in data.items():
        if h not in HALLS or not current_user.can_write_hall(h):
            continue
        for slot, val in (slots or {}).items():
            c = CameraConfig.query.filter_by(hall=h, slot=slot).first()
            if not c:
                continue
            if not isinstance(val, dict):            # older clients send just the URL
                val = {'url': val}
            url = str(val.get('url') or '').strip()
            if url != (c.url or ''):
                changed.append((h, slot))
            if 'enabled' in val:
                c.enabled = bool(val['enabled'])
            elif url and not c.url:
                c.enabled = True                     # just paste a URL → it runs
            c.url = url
    db.session.commit()
    restarted = sum(pipelines.restart_if_running(h, slot) for h, slot in changed)   # use the new URL now
    return jsonify({'status': 'ok', 'restarted': restarted})


@bp.route('/api/test', methods=['POST'])
@roles_required(*WRITERS)
def test():
    url = ((request.get_json(silent=True) or {}).get('url') or '').strip()
    if not url:
        return jsonify({'ok': False, 'msg': 'No URL provided.'})
    return jsonify(cameras.test_url(url))


@bp.route('/api/status')
@roles_required(*WRITERS)
def status_all():
    out = {}
    for h in current_user.writable_halls:
        for c in CameraConfig.query.filter_by(hall=h).all():
            st = pipelines.status(h, c.slot)
            out[f'{h}:{c.slot}'] = {k: st.get(k) for k in ('state', 'error', 'warning', 'fps', 'gallery',
                                                          'info', 'always_on', 'saved', 'reconnects')}
    return jsonify(out)


# ─────────────────────────── dining monitor ───────────────────────────
def _check(hall, slot=None):
    if hall not in HALLS or (slot is not None and slot not in DINING_SLOTS):
        abort(404)
    if current_user.role == 'cook':
        if current_user.hall != hall:
            abort(403)
    else:
        require_hall_write(hall)


@bp.route('/dining/<hall>')
@roles_required('superadmin', 'admin', 'cook')
def dining(hall):
    _check(hall)
    cams = CameraConfig.query.filter(CameraConfig.hall == hall, CameraConfig.slot.in_(DINING_SLOTS)) \
        .order_by(CameraConfig.slot).all()
    return render_template('cameras/dining.html', hall=hall, cams=cams, mask=cameras.mask_url,
                           summary=meal_svc.day_summary(hall, date.today()), engine=face.engine_status(),
                           window=meal_svc.serviceable_meal())


@bp.route('/dining/<hall>/<slot>/start', methods=['POST'])
@roles_required('superadmin', 'admin', 'cook')
def dining_start(hall, slot):
    _check(hall, slot)
    _, created = pipelines.start_slot(hall, slot, started_by=current_user.username)
    return jsonify({'status': 'started' if created else 'already_running'})


@bp.route('/dining/<hall>/<slot>/stop', methods=['POST'])
@roles_required('superadmin', 'admin', 'cook')
def dining_stop(hall, slot):
    _check(hall, slot)
    s, was_auto = pipelines.stop_slot(hall, slot)
    return jsonify({'status': 'stopped' if s else 'not_running', 'recognised': s.saved if s else 0,
                    'auto_disabled': was_auto})


@bp.route('/dining/<hall>/<slot>/feed')
@roles_required('superadmin', 'admin', 'cook')
def dining_feed(hall, slot):
    _check(hall, slot)
    return Response(cameras.mjpeg(pipelines.key_for(hall, slot)),
                    mimetype='multipart/x-mixed-replace; boundary=frame', headers=STREAM_HEADERS)


@bp.route('/dining/<hall>/<slot>/status')
@roles_required('superadmin', 'admin', 'cook')
def dining_status(hall, slot):
    _check(hall, slot)
    return jsonify(pipelines.status(hall, slot))


@bp.route('/dining/<hall>/today')
@roles_required('superadmin', 'admin', 'cook')
def dining_today(hall):
    """Live list for the dining page: who came in the current meal window, flagged ones first."""
    _check(hall)
    meal = meal_svc.serviceable_meal() or request.args.get('meal')
    if meal not in ('breakfast', 'lunch', 'dinner'):
        return jsonify({'meal': None, 'came': [], 'no_meal': []})
    rows = [r for r in meal_svc.attendance(hall, date.today(), meal) if r['visit']]
    rows.sort(key=lambda r: r['visit'].seen_at, reverse=True)

    def j(r):
        p, v = r['p'], r['visit']
        return {'name': p.name, 'meal_id': p.meal_id, 'room': p.room_no or '—',
                'time': v.seen_at.strftime('%I:%M %p'), 'served': bool(r['record']),
                'photo': f'/media/user/{p.user_id}/photo'}
    s = meal_svc.day_summary(hall, date.today())
    m = next(x for x in s['meals'] if x['key'] == meal)
    return jsonify({'meal': meal, 'planned': m['planned'], 'seen': m['seen'], 'no_meal_count': m['no_meal'],
                    'came': [j(r) for r in rows if r['visit'].entitled],
                    'no_meal': [j(r) for r in rows if not r['visit'].entitled]})
