"""
Import data from the old HallGuard system into BUP Smart Hall.

  python -m scripts.import_legacy [path/to/HallGuard_folder]

Brings over: staff accounts (keeping their existing passwords), students,
face-photo folders, movement logs, alerts and camera URLs. Safe to re-run:
existing students / logs are skipped.
"""
import json
import os
import shutil
import sys
from datetime import datetime

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

DEFAULT_SRC = os.path.join(os.path.dirname(ROOT), 'HallGuard_3')


def run(src=None):
    from app import create_app
    from app.extensions import db
    from app.constants import ALLOWED_IMG
    from app.models import User, StudentProfile, MovementLog, Alert, CameraConfig, LEGACY_PREFIX
    from app.services import students as student_svc

    src = os.path.abspath(src or DEFAULT_SRC)
    db_file = os.path.join(src, 'hallguard_db.json')
    if not os.path.isfile(db_file):
        print(f'✗ HallGuard database not found: {db_file}')
        return 1
    with open(db_file, encoding='utf-8') as fh:
        legacy = json.load(fh)

    app = create_app()
    with app.app_context():
        stats = {'staff': 0, 'students': 0, 'photos': 0, 'logs': 0, 'alerts': 0, 'cameras': 0}

        # ── staff accounts ──
        for uname, u in legacy.get('users', {}).items():
            user = User.query.filter_by(username=uname).first()
            if user is None:
                user = User(username=uname, role=u.get('role', 'admin'))
                db.session.add(user)
            user.full_name = u.get('name') or user.full_name or uname
            user.email = u.get('email') or user.email
            user.hall = u.get('hall') if u.get('role') in ('admin', 'provost') else None
            user.role = u.get('role', user.role)
            user.password_hash = LEGACY_PREFIX + u['password']   # upgraded on first sign-in
            stats['staff'] += 1
        db.session.commit()

        # ── students + face photos ──
        for sid, s in legacy.get('students', {}).items():
            if StudentProfile.query.filter_by(student_id=sid).first():
                continue
            hall = s.get('hall') if s.get('hall') in ('male', 'female') else 'male'
            form = {'student_id': sid, 'full_name': s.get('name', sid), 'room_no': s.get('room_no', ''),
                    'faculty': s.get('faculty', ''), 'department': s.get('department', ''),
                    'batch': s.get('batch', ''), 'phone': s.get('phone', ''), 'email': s.get('email', '')}
            actor = User.query.filter_by(username=s.get('created_by') or 'superadmin').first() \
                or User.query.filter_by(role='superadmin').first()
            profile, err = student_svc.create_student(form, hall, actor)
            if err:
                print(f'  ! {sid}: {err}')
                continue
            profile.user.is_active = s.get('active', True)
            try:
                profile.created_at = datetime.fromisoformat(s['created_at'])
            except (KeyError, ValueError):
                pass
            # locate the legacy photo folder (stored path may be from another machine)
            candidates = [s.get('images_folder') or '',
                          os.path.join(src, 'data', os.path.basename(s.get('images_folder') or '')),
                          os.path.join(src, 'data', f"{sid}_{s.get('name', '').replace(' ', '_')}")]
            folder = next((c for c in candidates if c and os.path.isdir(c)), None)
            if folder:
                dest = student_svc.face_dir(profile, create=True)
                for f in sorted(os.listdir(folder)):
                    if f.rsplit('.', 1)[-1].lower() in ALLOWED_IMG:
                        shutil.copy2(os.path.join(folder, f), os.path.join(dest, f))
                        stats['photos'] += 1
                profile.face_count = len(student_svc.list_face_photos(profile))
            stats['students'] += 1
            db.session.commit()

        # ── movement logs ──
        by_sid = {p.student_id: p for p in StudentProfile.query.all()}
        for l in legacy.get('movement_logs', []):
            p = by_sid.get(l.get('student_id'))
            if not p:
                continue
            try:
                ts = datetime.fromisoformat(f"{l['date']}T{l['time']}") if l.get('date') and l.get('time') \
                    else datetime.fromisoformat(l['timestamp'])
            except (KeyError, ValueError):
                continue
            if MovementLog.query.filter_by(user_id=p.user_id, timestamp=ts, direction=l.get('direction')).first():
                continue
            db.session.add(MovementLog(user_id=p.user_id, hall=l.get('hall', p.hall), direction=l.get('direction', 'in'),
                                       timestamp=ts, confidence=l.get('confidence'),
                                       method=l.get('method', 'face'), logged_by=l.get('logged_by')))
            stats['logs'] += 1

        for a in legacy.get('alerts', []):
            db.session.add(Alert(hall=a.get('hall'), title=a.get('title', 'Alert'), message=a.get('message', ''),
                                 created_at=datetime.fromisoformat(a['timestamp']) if a.get('timestamp') else datetime.now()))
            stats['alerts'] += 1

        # ── camera URLs ──
        for hall, dirs in (legacy.get('camera_config') or {}).items():
            for d in ('in', 'out'):
                url = (dirs or {}).get(d) or ''
                c = CameraConfig.query.filter_by(hall=hall, slot=f'gate_{d}').first()
                if c and url and not c.url:
                    c.url = url
                    stats['cameras'] += 1
        db.session.commit()

        print('✓ Import finished:', ', '.join(f'{v} {k}' for k, v in stats.items()))
        print('  Students sign in with Student ID as both username and first password.')
        return 0


if __name__ == '__main__':
    sys.exit(run(sys.argv[1] if len(sys.argv) > 1 else None))
