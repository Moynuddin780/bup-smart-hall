"""
What happens when a camera recognises a student, and keeping cameras running.

  gate_in / gate_out → movement log saved at once (+ late-night alert after curfew)
  dining_1 … 4       → dining visit for the current meal window:
                         meal ON  → "came to eat"
                         meal OFF → "came without meal" (flagged + hall alert)

"Always on" cameras are started by the supervisor when the server boots and are
restarted automatically (with back-off) if they fail — enter the RTSP URL, tick
"Always on", and recognition runs by itself.
"""
import os
import threading
import time
import traceback
from datetime import datetime

from flask import current_app

from app.constants import HALLS, MEALS
from app.extensions import db
from app.models import CameraConfig, MovementLog, StudentProfile, User
from app.services import cameras, face, movement, meals as meal_svc

GATE_REARM_SECONDS = int(os.environ.get('GATE_REARM_SECONDS', 90))
DET_SIZE = {'gate': int(os.environ.get('FACE_DET_SIZE_GATE', 320)),       # people walk close to the gate camera
            'dining': int(os.environ.get('FACE_DET_SIZE_DINING', 640))}   # wide hall view → smaller faces
MAX_WIDTH = {'gate': int(os.environ.get('CAMERA_MAX_WIDTH_GATE', 1280)),
             'dining': int(os.environ.get('CAMERA_MAX_WIDTH_DINING', 1920))}  # keep far faces large enough


def key_for(hall, slot):
    return f'{hall}:{slot}'


def _gallery_fn(app, hall):
    def build():
        with app.app_context():
            profiles = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
                        .filter(StudentProfile.hall == hall, User.is_active.is_(True)).all())
            return face.build_gallery(profiles, app.config['FACES_DIR'])
    return build


# ─────────────────────────── gate ───────────────────────────
def _gate_handler(app, hall, direction, started_by):
    other = key_for(hall, 'gate_out' if direction == 'in' else 'gate_in')

    def on_event(det):
        with app.app_context():
            user = db.session.get(User, det['user_id'])
            if not user or not user.is_active:
                return {'result': 'Inactive student — not logged', 'kind': 'warn', 'saved': False}
            last = (MovementLog.query.filter_by(user_id=user.id, hall=hall)
                    .order_by(MovementLog.timestamp.desc()).first())
            if (last and last.direction == direction
                    and (det['at'] - last.timestamp).total_seconds() < GATE_REARM_SECONDS):
                # same passage seen again (e.g. after a restart, or by a second camera)
                return {'result': f"{'Entry' if direction == 'in' else 'Exit'} already logged {last.timestamp:%H:%M}",
                        'kind': 'muted', 'saved': False}
            movement.add_log(user, hall, direction, at=det['at'], confidence=det['confidence'],
                             method='face', logged_by=started_by)
            db.session.commit()
        cameras.rearm(other, det['user_id'])      # passing the other camera starts a new passage
        return {'result': 'Entry saved' if direction == 'in' else 'Exit saved', 'kind': 'ok', 'saved': True}
    return on_event


# ─────────────────────────── dining ───────────────────────────
def _dining_epoch(app):
    def epoch():
        with app.app_context():
            return meal_svc.now().date(), meal_svc.serviceable_meal()
    return epoch


def _dining_label(epoch):
    if not epoch:
        return 'checking schedule'
    return MEALS[epoch[1]]['label'].upper() if epoch[1] else 'outside meal time'


def _dining_handler(app, cam_label):
    def on_event(det):
        d, meal = det['epoch'] or (None, None)
        if not meal:
            return {'result': 'Outside meal time — not recorded', 'kind': 'muted', 'saved': False}
        with app.app_context():
            p = StudentProfile.query.filter_by(user_id=det['user_id']).first()
            if p is None:
                return {'result': 'Student not found', 'kind': 'warn', 'saved': False}
            visit, created = meal_svc.record_visit(p, d, meal, camera=cam_label,
                                                   confidence=det['confidence'], at=det['at'])
            entitled = visit.entitled
        label = MEALS[meal]['label']
        if not entitled:
            return {'result': f'NO MEAL — came to {label} without meal' if created else 'NO MEAL (already flagged)',
                    'kind': 'bad', 'saved': created}
        return {'result': f'{label}: meal ON ✓' if created else f'{label}: seen earlier',
                'kind': 'ok' if created else 'muted', 'saved': created}
    return on_event


# ─────────────────────────── start / stop ───────────────────────────
def start_slot(hall, slot, started_by='system', auto=False, app=None):
    """Start the camera configured for hall/slot. → (session, created)"""
    app = app or current_app._get_current_object()
    cfg = CameraConfig.query.filter_by(hall=hall, slot=slot).first()
    url = ((cfg.url if cfg else '') or '').strip()
    cam_label = (cfg.label if cfg and cfg.label else slot)
    common = dict(hall=hall, slot=slot, url=url, gallery_fn=_gallery_fn(app, hall),
                  threshold=app.config['SIM_THRESHOLD'], auto=auto, started_by=started_by)
    if slot.startswith('gate_'):
        direction = slot[len('gate_'):]
        return cameras.start(key_for(hall, slot),
                             label=f"{'ENTRY' if direction == 'in' else 'EXIT'} | {HALLS[hall]['short']}",
                             on_event=_gate_handler(app, hall, direction, started_by),
                             det_size=DET_SIZE['gate'], max_width=MAX_WIDTH['gate'],
                             rearm_seconds=GATE_REARM_SECONDS, **common)
    return cameras.start(key_for(hall, slot), label=f"{cam_label} | {HALLS[hall]['short']}",
                         on_event=_dining_handler(app, cam_label), det_size=DET_SIZE['dining'],
                         max_width=MAX_WIDTH['dining'],
                         epoch_fn=_dining_epoch(app), epoch_label=_dining_label, **common)


def stop_slot(hall, slot, disable_auto=True):
    """Stop a camera; also switches off "Always on" so the supervisor doesn't restart it."""
    was_auto = False
    if disable_auto:
        cfg = CameraConfig.query.filter_by(hall=hall, slot=slot).first()
        if cfg and cfg.enabled:
            cfg.enabled, was_auto = False, True
            db.session.commit()
    return cameras.stop(key_for(hall, slot)), was_auto


def restart_if_running(hall, slot):
    """After a URL change: restart a running camera so it uses the new URL."""
    s = cameras.get(key_for(hall, slot))
    if s and s.alive():
        cameras.stop(s.key)
        start_slot(hall, slot, started_by=s.started_by, auto=s.auto)
        return True
    return False


def status(hall, slot):
    s = cameras.get(key_for(hall, slot))
    cfg = CameraConfig.query.filter_by(hall=hall, slot=slot).first()
    base = {'always_on': bool(cfg and cfg.enabled), 'configured_source': cameras.mask_url(cfg.url if cfg else '')}
    if not s:
        return {**base, 'running': False, 'state': 'stopped', 'connecting': False, 'error': None,
                'detections': [], 'source': None}
    return {**base, **s.status()}


# ─────────────────────────── supervisor ───────────────────────────
_supervisor = {'started': False}


def supervise_once(app, state):
    now = time.time()
    wanted = {key_for(c.hall, c.slot): c for c in CameraConfig.query.filter_by(enabled=True).all()
              if c.hall in HALLS}
    for key, c in wanted.items():
        s = cameras.get(key)
        st = state.setdefault(key, {'next': 0.0, 'delay': 10.0})
        if s and s.alive():
            if s.state() == 'live' and (datetime.now() - s.started_at).total_seconds() > 120:
                st['delay'] = 10.0                       # healthy again → reset back-off
            continue
        if now < st['next']:
            continue
        print(f'[supervisor] starting {key}' + (f' (last error: {s.error})' if s and s.error else ''), flush=True)
        start_slot(c.hall, c.slot, started_by='auto', auto=True, app=app)
        st['next'] = now + st['delay']
        st['delay'] = min(st['delay'] * 2, 300.0)        # 10 s → 20 s → … → 5 min between retries
    for key, s in cameras.sessions().items():
        if s.auto and key not in wanted:
            cameras.stop(key)


def start_supervisor(app, interval=10):
    """Run once per server process (called from run.py)."""
    if _supervisor['started']:
        return
    _supervisor['started'] = True
    state = {}

    def loop():
        time.sleep(2)
        while True:
            try:
                with app.app_context():
                    supervise_once(app, state)
            except Exception:
                traceback.print_exc()
            time.sleep(interval)

    threading.Thread(target=loop, daemon=True, name='camera-supervisor').start()
