"""
Meal rate and monthly meal bill, worked out from the bazar/expense entries.

Rate of one meal (hall, date, meal):
    cost charged to that meal            / meals billed for it
  + that day's "whole day" cost          / all meals billed that day
  + the month's "whole month" cost       / all meals of the month

A student is billed for a meal when it was ON for them (the kitchen cooked it) or when they
were actually served it (including an Extra while it was OFF). Days before the student was
added are never billed. Only dates up to today are billed; later days are the current plan.
Because whole-month costs are spread over the whole month, rates settle when the month ends.
"""
from collections import defaultdict
from datetime import date, datetime, timedelta

from flask import url_for
from sqlalchemy import func

from app.extensions import db
from app.constants import MEAL_KEYS
from app.models import User, StudentProfile, MealPreference, MealRecord, Expense, BillingMonth, Payment
from app.services import meals as meal_svc, notify


# ─────────────────────────── months ───────────────────────────
def this_month():
    return meal_svc.now().date().replace(day=1)


def parse_month(s):
    try:
        y, m = map(int, (s or '').split('-'))
        return date(y, m, 1)
    except ValueError:
        return this_month()


def month_key(first):
    return first.strftime('%Y-%m')


def month_dates(first):
    nxt = date(first.year + (first.month == 12), first.month % 12 + 1, 1)
    return [first + timedelta(days=i) for i in range((nxt - first).days)]


def billing_month(hall, first, create=False):
    bm = BillingMonth.query.filter_by(hall=hall, month=month_key(first)).first()
    if bm is None and create:
        bm = BillingMonth(hall=hall, month=month_key(first), fixed_charge=0, closed=False)
        db.session.add(bm)
    return bm


def is_closed(hall, d):
    bm = billing_month(hall, d.replace(day=1))
    return bool(bm and bm.closed)


# ─────────────────────────── calculation ───────────────────────────
def compute(hall, first):
    """Everything about one hall-month: daily rates, per-student bills, totals."""
    dates = month_dates(first)
    last = dates[-1]
    billed_upto = min(last, meal_svc.now().date())       # < first for a future month

    students = (StudentProfile.query.join(User, StudentProfile.user_id == User.id)
                .filter(StudentProfile.hall == hall, User.role == 'student')
                .order_by(StudentProfile.meal_id).all())
    ids = [s.user_id for s in students]
    prefs, served = {}, set()
    if ids:
        prefs = {(p.user_id, p.date): p for p in MealPreference.query.filter(
            MealPreference.user_id.in_(ids), MealPreference.date >= first, MealPreference.date <= last)}
        served = set(db.session.query(MealRecord.user_id, MealRecord.date, MealRecord.meal_type).filter(
            MealRecord.user_id.in_(ids), MealRecord.date >= first, MealRecord.date <= last).all())

    # who is billed for which meal
    billed, counts = {}, defaultdict(int)
    for s in students:
        joined = s.created_at.date() if s.created_at else first
        eligible = s.active and s.meal_enabled
        mine = set()
        for d in dates:
            p = prefs.get((s.user_id, d))
            for m in MEAL_KEYS:
                if (s.user_id, d, m) in served or (eligible and d >= joined and (p is None or getattr(p, m))):
                    mine.add((d, m))
                    counts[(d, m)] += 1
        billed[s.user_id] = mine

    # costs
    direct, day_cost, month_cost = defaultdict(float), defaultdict(float), 0.0
    for scope, d, amount in (db.session.query(Expense.scope, Expense.date, func.sum(Expense.amount))
                             .filter(Expense.hall == hall, Expense.date >= first, Expense.date <= last)
                             .group_by(Expense.scope, Expense.date).all()):
        if scope in MEAL_KEYS:
            direct[(d, scope)] += amount or 0
        elif scope == 'day':
            day_cost[d] += amount or 0
        else:
            month_cost += amount or 0

    day_meals = {d: sum(counts[(d, m)] for m in MEAL_KEYS) for d in dates}
    month_meals = sum(day_meals.values())
    shared = month_cost / month_meals if month_meals else 0.0

    rates, days, unallocated = {}, [], 0.0
    for d in dates:
        per_day = day_cost[d] / day_meals[d] if day_meals[d] else 0.0
        if not day_meals[d]:
            unallocated += day_cost[d]
        cells = {}
        for m in MEAL_KEYS:
            n = counts[(d, m)]
            if n:
                rates[(d, m)] = direct[(d, m)] / n + per_day + shared
            else:
                rates[(d, m)] = None
                unallocated += direct[(d, m)]
            cells[m] = {'count': n, 'cost': direct[(d, m)], 'rate': rates[(d, m)]}
        cost = sum(direct[(d, m)] for m in MEAL_KEYS) + day_cost[d]
        days.append({'date': d, 'billed': d <= billed_upto, 'meals': cells, 'day_cost': day_cost[d],
                     'cost': cost, 'count': day_meals[d],
                     'no_cost': d <= billed_upto and not cost})
    if not month_meals:
        unallocated += month_cost

    # per student
    bm = billing_month(hall, first)
    fixed = bm.fixed_charge if bm else 0.0
    paid = dict(db.session.query(Payment.user_id, func.sum(Payment.amount))
                .filter(Payment.user_id.in_(ids), Payment.month == month_key(first))
                .group_by(Payment.user_id).all()) if ids else {}
    rows = []
    for s in students:
        n, amount, by_meal = 0, 0.0, dict.fromkeys(MEAL_KEYS, 0)
        for d, m in billed[s.user_id]:
            if d <= billed_upto:
                n += 1
                by_meal[m] += 1
                amount += rates[(d, m)]
        fx = fixed if n else 0.0
        total = round(amount + fx, 2)
        p = round(paid.get(s.user_id) or 0, 2)
        rows.append({'profile': s, 'meals': n, 'by_meal': by_meal, 'meal_amount': round(amount, 2),
                     'fixed': fx, 'total': total, 'paid': p, 'due': round(total - p, 2)})

    billed_days = [x for x in days if x['billed']]
    meals_billed = sum(x['count'] for x in billed_days)
    avg_by_meal = {}
    for m in MEAL_KEYS:
        n = sum(x['meals'][m]['count'] for x in billed_days)
        amt = sum(x['meals'][m]['rate'] * x['meals'][m]['count'] for x in billed_days if x['meals'][m]['count'])
        avg_by_meal[m] = amt / n if n else None
    meal_amount = sum(r['meal_amount'] for r in rows)
    summary = {
        'cost_total': sum(direct.values()) + sum(day_cost.values()) + month_cost,
        'cost_meals': sum(direct.values()), 'cost_day': sum(day_cost.values()), 'cost_month': month_cost,
        'shared_per_meal': shared, 'meals_billed': meals_billed, 'meals_month': month_meals,
        'avg_rate': meal_amount / meals_billed if meals_billed else None, 'avg_by_meal': avg_by_meal,
        'billed_total': round(sum(r['total'] for r in rows), 2),
        'paid_total': round(sum(r['paid'] for r in rows), 2),
        'due_total': round(sum(max(r['due'], 0) for r in rows), 2),
        'unallocated': unallocated, 'missing_cost_days': sum(1 for x in billed_days if x['no_cost']),
    }
    return {'hall': hall, 'first': first, 'last': last, 'key': month_key(first), 'billed_upto': billed_upto,
            'days': days, 'rows': rows, 'summary': summary, 'bm': bm, 'fixed_charge': fixed,
            'closed': bool(bm and bm.closed), 'billed': billed, 'served': served}


def student_bill(profile, first, data=None):
    """One student's month, day by day from the 1st to the last day."""
    data = data or compute(profile.hall, first)
    row = next(r for r in data['rows'] if r['profile'].id == profile.id)
    mine, served = data['billed'][profile.user_id], data['served']
    days, running = [], 0.0
    for day in data['days']:
        d, cells, total = day['date'], {}, 0.0
        for m in MEAL_KEYS:
            on = (d, m) in mine
            amount = day['meals'][m]['rate'] if on and day['billed'] else 0.0
            cells[m] = {'on': on, 'served': (profile.user_id, d, m) in served,
                        'rate': day['meals'][m]['rate'], 'amount': amount}
            total += amount
        running += total
        days.append({'date': d, 'billed': day['billed'], 'no_cost': day['no_cost'], 'cells': cells,
                     'total': total, 'running': running})
    payments = (Payment.query.filter_by(user_id=profile.user_id, month=data['key'])
                .order_by(Payment.created_at).all())
    return {'first': data['first'], 'key': data['key'], 'closed': data['closed'], 'row': row,
            'days': days, 'payments': payments, 'summary': data['summary'],
            'fixed_charge': data['fixed_charge']}


# ─────────────────────────── changes ───────────────────────────
def add_expenses(hall, d, scope, lines, actor):
    """lines: [{'item','quantity','unit','unit_price','amount','note'}]. Returns (added, error)."""
    if is_closed(hall, d):
        return 0, f"{d:%B %Y} is closed — reopen it to change costs."
    added = 0
    for ln in lines:
        item = (ln.get('item') or '').strip()[:120]
        qty, price, amount = _num(ln.get('quantity')), _num(ln.get('unit_price')), _num(ln.get('amount'))
        if amount is None and qty is not None and price is not None:
            amount = qty * price
        if not item and amount is None:
            continue                                     # blank row
        if not item or amount is None or amount < 0:
            return 0, f'Row "{item or "?"}": enter the item and its amount (or quantity × unit price).'
        db.session.add(Expense(hall=hall, date=d, scope=scope, item=item, quantity=qty,
                               unit=(ln.get('unit') or '').strip()[:20] or None, unit_price=price,
                               amount=round(amount, 2), note=(ln.get('note') or '').strip()[:255] or None,
                               created_by=actor.id))
        added += 1
    if not added:
        return 0, 'Add at least one item.'
    db.session.commit()
    return added, None


def _num(v):
    try:
        v = str(v).replace(',', '').strip()
        return float(v) if v else None
    except (TypeError, ValueError):
        return None


def bill_link(first):
    return url_for('student.profile', month=month_key(first), _anchor='bill')


def record_payment(profile, first, amount, method, reference, actor):
    p = Payment(user_id=profile.user_id, hall=profile.hall, month=month_key(first), amount=round(amount, 2),
                method=method, reference=reference or None, received_by=actor.id)
    db.session.add(p)
    notify.send([profile.user_id], f'Payment received: ৳{amount:,.2f}',
                f'Your payment of ৳{amount:,.2f} for the {first:%B %Y} meal bill was recorded'
                f'{" (ref " + reference + ")" if reference else ""}. Thank you.',
                type='success', link=bill_link(first), sender=actor)
    db.session.commit()
    return p


def close_month(hall, first, actor):
    """Freeze the month's costs and send every billed student their bill. Returns students notified."""
    data = compute(hall, first)
    bm = billing_month(hall, first, create=True)
    bm.closed, bm.closed_at, bm.closed_by = True, datetime.now(), actor.id
    n = 0
    for r in data['rows']:
        if r['total'] <= 0:
            continue
        notify.send([r['profile'].user_id], f'Meal bill for {first:%B %Y}: ৳{r["total"]:,.2f}',
                    f'{r["meals"]} meal(s) this month. Bill ৳{r["total"]:,.2f}, paid ৳{r["paid"]:,.2f}, '
                    f'due ৳{max(r["due"], 0):,.2f}. Open your profile to see the day-by-day bill.',
                    type='warning' if r['due'] > 0 else 'success',
                    link=bill_link(first), sender=actor)
        n += 1
    db.session.commit()
    return n


def item_suggestions(hall, limit=200):
    """Recent item names with their last unit and unit price, for the bazar form."""
    rows = (Expense.query.filter_by(hall=hall).order_by(Expense.date.desc(), Expense.id.desc())
            .limit(1000).all())
    seen = {}
    for e in rows:
        k = e.item.strip().lower()
        if k not in seen:
            seen[k] = {'item': e.item, 'unit': e.unit or '', 'unit_price': e.unit_price}
        if len(seen) >= limit:
            break
    return sorted(seen.values(), key=lambda x: x['item'].lower())

