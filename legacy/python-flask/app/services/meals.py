"""
Meal domain logic: schedule, 2 AM cutoff, planned/served counts, serving.

Rules
- No MealPreference row for a date → every meal is ON (default).
- Meals for date D can be changed until D at CUTOFF_HOUR (default 02:00).
  So "tomorrow's breakfast/lunch/dinner" must be set by 2 AM tonight.
- A student is counted only if the account is active and dining is enabled.
"""
from datetime import datetime, date, time, timedelta

from flask import current_app
from sqlalchemy import func
from sqlalchemy.exc import IntegrityError

from app.extensions import db
from app.constants import MEAL_KEYS, MEALS, HALLS
from app.models import (User, StudentProfile, MealPreference, MealRecord, DiningVisit, Alert,
                        ServiceSession, DailyMenu, Setting)


# ─────────────────────────── settings ───────────────────────────
def _parse_hm(s):
    h, m = s.split(':')
    return time(int(h), int(m))


def get_schedule():
    """{'breakfast': (time, time), ...} from settings, falling back to defaults."""
    raw = Setting.get('meal_schedule') or current_app.config['DEFAULT_MEAL_SCHEDULE']
    out = {}
    for k in MEAL_KEYS:
        w = raw.get(k) or current_app.config['DEFAULT_MEAL_SCHEDULE'][k]
        out[k] = (_parse_hm(w['start']), _parse_hm(w['end']))
    return out


def get_cutoff_hour():
    return int(Setting.get('cutoff_hour', current_app.config['DEFAULT_CUTOFF_HOUR']))


def get_grace_minutes():
    return int(Setting.get('service_grace_min', current_app.config['DEFAULT_SERVICE_GRACE_MIN']))


def schedule_display():
    """[{'key','label','emoji','icon','start','end','range'}] for templates."""
    sch = get_schedule()
    rows = []
    for k in MEAL_KEYS:
        s, e = sch[k]
        rows.append({**MEALS[k], 'key': k,
                     'start': s.strftime('%H:%M'), 'end': e.strftime('%H:%M'),
                     'range': f"{s.strftime('%I:%M %p').lstrip('0')} – {e.strftime('%I:%M %p').lstrip('0')}"})
    return rows


# ─────────────────────────── time helpers ───────────────────────────
def now():
    return datetime.now()


def current_meal(at=None):
    """Meal whose window contains `at` (default now), else None."""
    t = (at or now()).time()
    for k, (s, e) in get_schedule().items():
        if s <= t <= e:
            return k
    return None


def serviceable_meal(at=None):
    """Meal that a distributor may open now (window ± grace)."""
    at = at or now()
    g = timedelta(minutes=get_grace_minutes())
    for k, (s, e) in get_schedule().items():
        start = datetime.combine(at.date(), s) - g
        end = datetime.combine(at.date(), e) + g
        if start <= at <= end:
            return k
    return None


def next_meal(at=None):
    """(meal_key, datetime_of_start) of the next meal to begin."""
    at = at or now()
    sch = get_schedule()
    for day_offset in (0, 1):
        d = at.date() + timedelta(days=day_offset)
        for k in MEAL_KEYS:
            start = datetime.combine(d, sch[k][0])
            if start > at:
                return k, start
    return None, None


def cutoff_for(d):
    """Datetime after which meals of date `d` are locked."""
    return datetime.combine(d, time(get_cutoff_hour(), 0))


def is_locked(d, at=None):
    return (at or now()) >= cutoff_for(d)


def first_editable_date(at=None):
    at = at or now()
    return at.date() if at < cutoff_for(at.date()) else at.date() + timedelta(days=1)


def planning_dates(at=None):
    """Dates shown in the student planner: today (status) + editable days ahead."""
    at = at or now()
    days = current_app.config['PLAN_DAYS_AHEAD']
    start = at.date()
    return [start + timedelta(days=i) for i in range(days + 1)]


# ─────────────────────────── preferences ───────────────────────────
def get_pref_map(user_id, dates):
    rows = MealPreference.query.filter(MealPreference.user_id == user_id,
                                       MealPreference.date.in_(dates)).all()
    by_date = {r.date: r for r in rows}
    out = {}
    for d in dates:
        r = by_date.get(d)
        out[d] = {k: (getattr(r, k) if r else True) for k in MEAL_KEYS}
    return out


def has_meal_on(user_id, d, meal):
    r = MealPreference.query.filter_by(user_id=user_id, date=d).first()
    return True if r is None else bool(getattr(r, meal))


def set_pref(user_id, d, meal, value, actor, enforce_cutoff=True, max_ahead=None):
    """Update one meal of one date. Returns (ok, message)."""
    max_ahead = max_ahead or current_app.config['PLAN_DAYS_AHEAD']
    if meal not in MEAL_KEYS:
        return False, 'Invalid meal.'
    if enforce_cutoff and is_locked(d):
        return False, f"Meals for {d.strftime('%d %b')} are locked (deadline was {cutoff_for(d).strftime('%d %b, %I:%M %p')})."
    if enforce_cutoff and d > now().date() + timedelta(days=max_ahead):
        return False, f'You can only plan {max_ahead} days ahead.'
    r = MealPreference.query.filter_by(user_id=user_id, date=d).first()
    if r is None:
        r = MealPreference(user_id=user_id, date=d, breakfast=True, lunch=True, dinner=True)
        db.session.add(r)
    setattr(r, meal, bool(value))
    r.updated_by = actor.id if actor else None
    db.session.commit()
    return True, 'Saved.'


def set_range(user_id, start, end, meals, value, actor, enforce_cutoff=True, max_ahead=30):
    """Bulk on/off (e.g. going home for a week). Skips locked dates."""
    changed, skipped = 0, 0
    d = start
    while d <= end:
        for m in meals:
            ok, _ = set_pref(user_id, d, m, value, actor, enforce_cutoff, max_ahead)
            changed += ok
            skipped += (not ok)
        d += timedelta(days=1)
    return changed, skipped


# ─────────────────────────── counts ───────────────────────────
def eligible_students_q(hall):
    return (db.session.query(User.id)
            .join(StudentProfile, StudentProfile.user_id == User.id)
            .filter(User.role == 'student', User.is_active.is_(True),
                    StudentProfile.meal_enabled.is_(True), StudentProfile.hall == hall))


def planned_counts(hall, d):
    """{'breakfast': n, ...} — students whose meal is ON for date d."""
    eligible = eligible_students_q(hall).subquery()
    total = db.session.query(func.count()).select_from(eligible).scalar() or 0
    out = {}
    for k in MEAL_KEYS:
        off = (db.session.query(func.count(MealPreference.id))
               .filter(MealPreference.date == d,
                       MealPreference.user_id.in_(db.session.query(eligible.c.id)),
                       getattr(MealPreference, k).is_(False))
               .scalar() or 0)
        out[k] = total - off
    out['_total'] = total
    return out


def served_counts(hall, d):
    rows = (db.session.query(MealRecord.meal_type, MealRecord.entitled, func.count(MealRecord.id))
            .filter(MealRecord.hall == hall, MealRecord.date == d)
            .group_by(MealRecord.meal_type, MealRecord.entitled).all())
    out = {k: {'served': 0, 'extra': 0} for k in MEAL_KEYS}
    for meal, entitled, n in rows:
        if meal in out:
            out[meal]['served' if entitled else 'extra'] += n
    return out


def seen_counts(hall, d):
    """Dining-camera visits: {'lunch': {'seen': n, 'no_meal': m}, ...}"""
    rows = (db.session.query(DiningVisit.meal_type, DiningVisit.entitled, func.count(DiningVisit.id))
            .filter(DiningVisit.hall == hall, DiningVisit.date == d)
            .group_by(DiningVisit.meal_type, DiningVisit.entitled).all())
    out = {k: {'seen': 0, 'no_meal': 0} for k in MEAL_KEYS}
    for meal, entitled, n in rows:
        if meal in out:
            out[meal]['seen'] += n
            if not entitled:
                out[meal]['no_meal'] += n
    return out


def day_summary(hall, d):
    """Planned / served / remaining per meal for a hall-date (+ dining-camera counts)."""
    planned = planned_counts(hall, d)
    served = served_counts(hall, d)
    seen = seen_counts(hall, d)
    locked = is_locked(d)
    meals = []
    for row in schedule_display():
        k = row['key']
        p, s, x = planned[k], served[k]['served'], served[k]['extra']
        meals.append({**row, 'planned': p, 'served': s, 'extra': x,
                      'seen': seen[k]['seen'], 'no_meal': seen[k]['no_meal'],
                      'remaining': max(p - s, 0),
                      'pct': round(s / p * 100) if p else 0})
    return {'hall': hall, 'date': d, 'locked': locked, 'cutoff': cutoff_for(d),
            'students': planned['_total'], 'meals': meals}


# ─────────────────────────── serving ───────────────────────────
def find_students(hall, q, limit=8):
    """Search by meal ID (with or without hall prefix), student ID, or name."""
    q = (q or '').strip()
    if not q:
        return []
    base = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
            .filter(StudentProfile.hall == hall, User.is_active.is_(True)))
    up = q.upper().replace('-', '').replace(' ', '')
    candidates = {up}
    if up.isdigit():
        candidates.add(HALLS[hall]['prefix'] + up)
    exact = base.filter(func.upper(StudentProfile.meal_id).in_(candidates)).all()
    if exact:
        return exact
    exact = base.filter(StudentProfile.student_id == q).all()
    if exact:
        return exact
    like = f'%{q}%'
    return (base.filter((User.full_name.ilike(like)) | (StudentProfile.student_id.ilike(like))
                        | (StudentProfile.meal_id.ilike(like)) | (StudentProfile.room_no == q))
            .order_by(StudentProfile.meal_id).limit(limit).all())


def student_meal_state(profile, d, meal):
    rec = MealRecord.query.filter_by(user_id=profile.user_id, date=d, meal_type=meal).first()
    visit = DiningVisit.query.filter_by(user_id=profile.user_id, date=d, meal_type=meal).first()
    return {
        'meal_on': has_meal_on(profile.user_id, d, meal) and profile.meal_enabled,
        'dining_enabled': profile.meal_enabled,
        'record': rec,
        'visit': visit,
    }


def record_meal(profile, d, meal, actor=None, method='counter', allow_extra=False,
                confidence=None, camera=None, notes=None):
    """Mark a student as served. Returns (record|None, created:bool, message)."""
    existing = MealRecord.query.filter_by(user_id=profile.user_id, date=d, meal_type=meal).first()
    if existing:
        return existing, False, 'Already served.'
    entitled = profile.meal_enabled and has_meal_on(profile.user_id, d, meal)
    if not entitled and not allow_extra:
        return None, False, 'Meal is OFF for this student.'
    if not entitled:
        status = 'unauthorized'
    elif d == now().date() and serviceable_meal() == meal:
        status = 'ate_in_dining'
    else:
        status = 'took_away'            # served outside the meal window (SmartDine "took away")
    rec = MealRecord(user_id=profile.user_id, hall=profile.hall, date=d, meal_type=meal,
                     status=status, entitled=entitled, method=method,
                     served_by=actor.id if actor else None, confidence=confidence,
                     camera=camera, notes=notes)
    db.session.add(rec)
    try:
        db.session.commit()
    except IntegrityError:              # two counters marked the same student at the same moment
        db.session.rollback()
        existing = MealRecord.query.filter_by(user_id=profile.user_id, date=d, meal_type=meal).first()
        return existing, False, 'Already served.'
    return rec, True, 'Served.'


# ─────────────────────────── dining cameras ───────────────────────────
def record_visit(profile, d, meal, camera=None, confidence=None, at=None):
    """A dining camera recognised a student during a meal window.

    Returns (visit, created). Coming without a meal (meal OFF / dining suspended)
    is stored with entitled=False and raises a hall alert — SmartDine's
    "unauthorized" rule. One visit per student per meal; never blocks the counter.
    """
    existing = DiningVisit.query.filter_by(user_id=profile.user_id, date=d, meal_type=meal).first()
    if existing:
        return existing, False
    at = at or now()
    entitled = bool(profile.meal_enabled and has_meal_on(profile.user_id, d, meal))
    v = DiningVisit(user_id=profile.user_id, hall=profile.hall, date=d, meal_type=meal, entitled=entitled,
                    seen_at=at, camera=camera, confidence=confidence)
    db.session.add(v)
    if not entitled:
        why = 'dining is suspended for this student' if not profile.meal_enabled else 'their meal was OFF'
        db.session.add(Alert(
            hall=profile.hall, kind='dining', level='warning', user_id=profile.user_id, created_at=at,
            title=f'Came to dining without meal: {profile.name} ({profile.meal_id})',
            message=f'{profile.name} was recognised by {camera or "a dining camera"} at {at:%I:%M %p} '
                    f'during {MEALS[meal]["label"]} on {d:%d %b} — {why}.'))
    try:
        db.session.commit()
    except IntegrityError:              # another camera recorded the same student a moment earlier
        db.session.rollback()
        return DiningVisit.query.filter_by(user_id=profile.user_id, date=d, meal_type=meal).first(), False
    return v, True


def attendance(hall, d, meal):
    """Everyone in the hall for one meal, combining meal plan, counter and dining cameras.

    category (one per student):
      served   – meal ON, served at the counter
      extra    – meal OFF, but served at the counter
      came     – meal ON, seen by a dining camera, not marked at the counter
      no_meal  – meal OFF, seen by a dining camera (came without a meal)
      absent   – meal ON, neither served nor seen
      off      – meal OFF and did not come
    """
    students = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
                .filter(StudentProfile.hall == hall, User.role == 'student', User.is_active.is_(True))
                .order_by(StudentProfile.meal_id).all())
    ids = [s.user_id for s in students]
    prefs = {p.user_id: p for p in MealPreference.query.filter(MealPreference.user_id.in_(ids),
                                                                MealPreference.date == d).all()}
    recs = {r.user_id: r for r in MealRecord.query.filter(MealRecord.user_id.in_(ids), MealRecord.date == d,
                                                          MealRecord.meal_type == meal).all()}
    visits = {v.user_id: v for v in DiningVisit.query.filter(DiningVisit.user_id.in_(ids), DiningVisit.date == d,
                                                             DiningVisit.meal_type == meal).all()}
    rows = []
    for s in students:
        p = prefs.get(s.user_id)
        on = bool(s.meal_enabled and (p is None or getattr(p, meal)))
        r, v = recs.get(s.user_id), visits.get(s.user_id)
        if r:
            cat = 'served' if r.entitled else 'extra'
        elif v:
            cat = 'came' if on else 'no_meal'
        else:
            cat = 'absent' if on else 'off'
        rows.append({'p': s, 'on': on, 'record': r, 'visit': v, 'cat': cat})
    return rows


def pending_students(hall, d, meal):
    """Meal ON but not yet served at the counter (camera sightings don't count as served)."""
    return [row for row in attendance(hall, d, meal) if row['on'] and not row['record']]


# ─────────────────────────── service sessions ───────────────────────────
def open_session(hall, d, meal):
    return ServiceSession.query.filter_by(hall=hall, date=d, meal_type=meal).first()


def start_session(hall, meal, actor):
    d = now().date()
    s = open_session(hall, d, meal)
    if s is None:
        s = ServiceSession(hall=hall, date=d, meal_type=meal, started_by=actor.id)
        db.session.add(s)
    elif s.ended_at is not None:   # re-open a closed session
        s.ended_at, s.ended_by = None, None
    db.session.commit()
    return s


# ─────────────────────────── menus ───────────────────────────
def menus_for(hall, dates):
    rows = DailyMenu.query.filter(DailyMenu.hall == hall, DailyMenu.date.in_(dates)).all()
    return {(r.date, r.meal_type): r.items for r in rows}


# ─────────────────────────── monthly statement ───────────────────────────
def monthly_statement(hall, year, month):
    """Per student: meals ON (billable) and meals actually taken, for a month."""
    first = date(year, month, 1)
    last = (date(year + (month == 12), (month % 12) + 1, 1) - timedelta(days=1))
    today = now().date()
    upto = min(last, today) if first <= today else last
    days = (upto - first).days + 1 if upto >= first else 0
    dates = [first + timedelta(days=i) for i in range(days)]

    students = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
                .filter(StudentProfile.hall == hall, User.role == 'student')
                .order_by(StudentProfile.meal_id).all())
    ids = [s.user_id for s in students]
    prefs = (MealPreference.query.filter(MealPreference.user_id.in_(ids),
                                         MealPreference.date >= first, MealPreference.date <= upto).all()
             if ids and dates else [])
    off = {}
    for p in prefs:
        off[p.user_id] = off.get(p.user_id, 0) + sum(1 for k in MEAL_KEYS if not getattr(p, k))
    taken = dict(db.session.query(MealRecord.user_id, func.count(MealRecord.id))
                 .filter(MealRecord.hall == hall, MealRecord.date >= first, MealRecord.date <= upto)
                 .group_by(MealRecord.user_id).all()) if dates else {}
    seen = dict(db.session.query(DiningVisit.user_id, func.count(DiningVisit.id))
                .filter(DiningVisit.hall == hall, DiningVisit.date >= first, DiningVisit.date <= upto)
                .group_by(DiningVisit.user_id).all()) if dates else {}
    no_meal = dict(db.session.query(DiningVisit.user_id, func.count(DiningVisit.id))
                   .filter(DiningVisit.hall == hall, DiningVisit.date >= first, DiningVisit.date <= upto,
                           DiningVisit.entitled.is_(False))
                   .group_by(DiningVisit.user_id).all()) if dates else {}
    rows = []
    for s in students:
        total = len(dates) * len(MEAL_KEYS) if s.meal_enabled else 0
        on = max(total - off.get(s.user_id, 0), 0) if s.meal_enabled else 0
        rows.append({'profile': s, 'meals_on': on, 'meals_off': total - on,
                     'taken': taken.get(s.user_id, 0), 'missed': max(on - taken.get(s.user_id, 0), 0),
                     'seen': seen.get(s.user_id, 0), 'no_meal': no_meal.get(s.user_id, 0)})
    return {'first': first, 'last': last, 'upto': upto, 'days': len(dates), 'rows': rows}
