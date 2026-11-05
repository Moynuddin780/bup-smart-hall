"""Gate movement logic (HallGuard): who is inside, stats, late-night alerts."""
from datetime import datetime, date, time, timedelta

from flask import current_app
from sqlalchemy import func

from app.extensions import db
from app.constants import HALLS
from app.models import MovementLog, Alert, StudentProfile, User, Setting


def last_direction_map(hall):
    """{user_id: MovementLog} — each student's latest movement in a hall."""
    latest = (db.session.query(MovementLog.user_id, func.max(MovementLog.id).label('mid'))
              .filter(MovementLog.hall == hall).group_by(MovementLog.user_id).subquery())
    rows = MovementLog.query.join(latest, MovementLog.id == latest.c.mid).all()
    return {r.user_id: r for r in rows}


def inside_list(hall):
    return sorted((log for log in last_direction_map(hall).values() if log.direction == 'in'),
                  key=lambda l: (l.student.full_name if l.student else ''))


def hall_stats(hall):
    today = date.today()
    start = datetime.combine(today, time.min)
    rows = dict(db.session.query(MovementLog.direction, func.count(MovementLog.id))
                .filter(MovementLog.hall == hall, MovementLog.timestamp >= start)
                .group_by(MovementLog.direction).all())
    total = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
             .filter(StudentProfile.hall == hall, User.is_active.is_(True)).count())
    return {
        'total': total,
        'currently_in': sum(1 for l in last_direction_map(hall).values() if l.direction == 'in'),
        'today_in': rows.get('in', 0),
        'today_out': rows.get('out', 0),
    }


def late_hour():
    return int(Setting.get('late_hour', current_app.config['DEFAULT_LATE_HOUR']))


def add_log(user, hall, direction, at=None, confidence=None, method='face', logged_by=None):
    at = at or datetime.now()
    log = MovementLog(user_id=user.id, hall=hall, direction=direction, timestamp=at,
                      confidence=confidence, method=method, logged_by=logged_by)
    db.session.add(log)
    lh = late_hour()
    if at.hour >= lh or at.hour < 5:
        verb = 'entered' if direction == 'in' else 'left'
        db.session.add(Alert(
            hall=hall, level='danger' if direction == 'out' else 'warning', user_id=user.id,
            title=f'Late-night {"exit" if direction == "out" else "entry"}: {user.full_name}',
            message=f'{user.full_name} ({user.username}) {verb} {HALLS[hall]["name"]} at '
                    f'{at:%I:%M %p} — after the {lh}:00 curfew.',
            created_at=at))
    return log


def away_duration(user_id, hall):
    last = (MovementLog.query.filter_by(user_id=user_id, hall=hall)
            .order_by(MovementLog.id.desc()).first())
    if last and last.direction == 'out':
        return datetime.now() - last.timestamp
    return None


def fmt_delta(td):
    if td is None:
        return ''
    mins = int(td.total_seconds() // 60)
    if mins < 60:
        return f'{mins} min'
    hours = mins // 60
    if hours < 48:
        return f'{hours} h {mins % 60} m'
    return f'{hours // 24} days'


def recent(halls, limit=20):
    return (MovementLog.query.filter(MovementLog.hall.in_(halls))
            .order_by(MovementLog.timestamp.desc()).limit(limit).all())


def daily_series(hall, days=7):
    """[(date, ins, outs)] for a small chart."""
    start = datetime.combine(date.today() - timedelta(days=days - 1), time.min)
    rows = (db.session.query(func.date(MovementLog.timestamp), MovementLog.direction, func.count())
            .filter(MovementLog.hall == hall, MovementLog.timestamp >= start)
            .group_by(func.date(MovementLog.timestamp), MovementLog.direction).all())
    m = {}
    for d, direction, n in rows:
        m[(str(d), direction)] = n
    out = []
    for i in range(days):
        d = date.today() - timedelta(days=days - 1 - i)
        out.append({'date': d.strftime('%a %d'), 'in': m.get((d.isoformat(), 'in'), 0),
                    'out': m.get((d.isoformat(), 'out'), 0)})
    return out
