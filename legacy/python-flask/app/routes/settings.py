"""System settings (super admin): meal windows, meal-change deadline, curfew."""
from datetime import time

from flask import Blueprint, render_template, request, redirect, url_for, flash, current_app

from app.extensions import db
from app.constants import MEAL_KEYS
from app.models import Setting
from app.security import roles_required
from app.services import meals as meal_svc, movement, face, cameras

bp = Blueprint('settings', __name__, url_prefix='/settings')


def _hm(s):
    h, m = s.split(':')
    return time(int(h), int(m))


@bp.route('/', methods=['GET', 'POST'])
@roles_required('superadmin')
def index():
    if request.method == 'POST':
        if request.form.get('action') == 'reset':
            for k in ('meal_schedule', 'cutoff_hour', 'service_grace_min', 'late_hour'):
                row = db.session.get(Setting, k)
                if row:
                    db.session.delete(row)
            db.session.commit()
            flash('Settings restored to defaults.', 'info')
            return redirect(url_for('settings.index'))
        sched, prev_end = {}, None
        try:
            for k in MEAL_KEYS:
                s, e = request.form[f'{k}_start'], request.form[f'{k}_end']
                if _hm(s) >= _hm(e):
                    raise ValueError(f'{k.title()} must end after it starts.')
                if prev_end and _hm(s) < prev_end:
                    raise ValueError(f'{k.title()} overlaps the previous meal.')
                prev_end = _hm(e)
                sched[k] = {'start': s, 'end': e}
            cutoff = int(request.form.get('cutoff_hour', 2))
            grace = int(request.form.get('service_grace_min', 30))
            late = int(request.form.get('late_hour', 23))
            if not 0 <= cutoff <= 7:
                raise ValueError('Deadline hour must be between 00 and 07 (before breakfast).')
            if cutoff >= _hm(sched['breakfast']['start']).hour:
                raise ValueError('Deadline must be before breakfast starts.')
            if not 0 <= grace <= 120 or not 18 <= late <= 23:
                raise ValueError('Grace must be 0–120 min and curfew 18–23 h.')
        except (KeyError, ValueError) as e:
            flash(f'Not saved: {e}', 'danger')
            return redirect(url_for('settings.index'))
        Setting.put('meal_schedule', sched)
        Setting.put('cutoff_hour', cutoff)
        Setting.put('service_grace_min', grace)
        Setting.put('late_hour', late)
        db.session.commit()
        flash('Settings saved. Students see the new times immediately.', 'success')
        return redirect(url_for('settings.index'))
    return render_template('settings/index.html', schedule=meal_svc.schedule_display(),
                           cutoff=meal_svc.get_cutoff_hour(), grace=meal_svc.get_grace_minutes(),
                           late=movement.late_hour(), engine=face.engine_status(),
                           ffmpeg=bool(cameras.FFMPEG_BIN), running=cameras.running_keys(),
                           threshold=current_app.config['SIM_THRESHOLD'])
