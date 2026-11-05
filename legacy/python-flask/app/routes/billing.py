"""Meal rate & bills: hall admins enter bazar costs; rates and every student's bill follow."""
import csv
import io
from datetime import date

from flask import Blueprint, render_template, request, redirect, url_for, flash, abort, Response
from flask_login import current_user

from app.extensions import db
from app.constants import EXPENSE_SCOPES, PAYMENT_METHODS, MEALS
from app.models import Expense, Payment, StudentProfile
from app.security import roles_required, hall_arg, require_hall_write
from app.services import billing

bp = Blueprint('billing', __name__, url_prefix='/billing')

READERS = ('superadmin', 'admin', 'provost', 'registrar')
WRITERS = ('superadmin', 'admin')


def _args():
    halls, hall_filter = hall_arg()
    hall = request.values.get('hall') if request.values.get('hall') in halls else (hall_filter or halls[0])
    return hall, billing.parse_month(request.values.get('month'))


def _back(hall, first, endpoint='billing.index', **kw):
    return redirect(url_for(endpoint, hall=hall, month=billing.month_key(first), **kw))


@bp.route('/')
@roles_required(*READERS)
def index():
    hall, first = _args()
    data = billing.compute(hall, first)
    day = request.args.get('day', '')
    q = Expense.query.filter(Expense.hall == hall, Expense.date >= data['first'], Expense.date <= data['last'])
    try:
        q = q.filter(Expense.date == date.fromisoformat(day))
    except ValueError:
        day = ''
    expenses = q.order_by(Expense.date.desc(), Expense.id.desc()).all()
    default_day = min(max(date.today(), data['first']), data['last'])
    return render_template('billing/index.html', hall=hall, data=data, s=data['summary'], expenses=expenses,
                           day=day, default_day=default_day, scopes=EXPENSE_SCOPES,
                           suggestions=billing.item_suggestions(hall),
                           can_write=current_user.can_write_hall(hall))


@bp.route('/expenses', methods=['POST'])
@roles_required(*WRITERS)
def add_expenses():
    hall, first = _args()
    require_hall_write(hall)
    try:
        d = date.fromisoformat(request.form.get('date', ''))
    except ValueError:
        flash('Choose a valid date.', 'warning')
        return _back(hall, first)
    scope = request.form.get('scope', 'day')
    if scope not in EXPENSE_SCOPES:
        abort(400)
    f = request.form
    lines = [{'item': i, 'quantity': q, 'unit': u, 'unit_price': p, 'amount': a}
             for i, q, u, p, a in zip(f.getlist('item'), f.getlist('quantity'), f.getlist('unit'),
                                      f.getlist('unit_price'), f.getlist('amount'))]
    n, err = billing.add_expenses(hall, d, scope, lines, current_user)
    if err:
        flash(err, 'warning')
    else:
        flash(f'{n} item(s) added to {EXPENSE_SCOPES[scope]["label"].lower()} of {d:%d %b}. Rates updated.', 'success')
    return _back(hall, d.replace(day=1))


@bp.route('/expenses/<int:eid>/delete', methods=['POST'])
@roles_required(*WRITERS)
def delete_expense(eid):
    e = db.session.get(Expense, eid) or abort(404)
    require_hall_write(e.hall)
    if billing.is_closed(e.hall, e.date):
        flash(f'{e.date:%B %Y} is closed — reopen it to change costs.', 'warning')
    else:
        db.session.delete(e)
        db.session.commit()
        flash(f'Removed "{e.item}" (৳{e.amount:,.2f}).', 'info')
    return _back(e.hall, e.date.replace(day=1), day=request.form.get('day') or None)


@bp.route('/month', methods=['POST'])
@roles_required(*WRITERS)
def month_settings():
    hall, first = _args()
    require_hall_write(hall)
    action = request.form.get('action')
    bm = billing.billing_month(hall, first, create=True)
    if action == 'fixed':
        if bm.closed:
            flash('This month is closed.', 'warning')
        else:
            try:
                bm.fixed_charge = max(float(request.form.get('fixed_charge') or 0), 0)
                flash(f'Fixed charge set to ৳{bm.fixed_charge:,.2f} per student for {first:%B %Y}.', 'success')
            except ValueError:
                flash('Enter a number for the fixed charge.', 'warning')
        db.session.commit()
    elif action == 'close':
        n = billing.close_month(hall, first, current_user)
        flash(f'{first:%B %Y} closed. Bills sent to {n} student(s).', 'success')
    elif action == 'reopen':
        bm.closed, bm.closed_at, bm.closed_by = False, None, None
        db.session.commit()
        flash(f'{first:%B %Y} reopened — costs can be changed again.', 'info')
    return _back(hall, first, 'billing.bills' if request.form.get('next') == 'bills' else 'billing.index')


@bp.route('/bills')
@roles_required(*READERS)
def bills():
    hall, first = _args()
    data = billing.compute(hall, first)
    q = request.args.get('q', '').strip().lower()
    show = request.args.get('show', '')
    rows = data['rows']
    if q:
        rows = [r for r in rows if q in r['profile'].name.lower() or q in r['profile'].student_id.lower()
                or q in r['profile'].meal_id.lower() or q == (r['profile'].room_no or '').lower()]
    if show == 'due':
        rows = [r for r in rows if r['due'] > 0]
    elif show == 'paid':
        rows = [r for r in rows if r['total'] > 0 and r['due'] <= 0]
    if request.args.get('export'):
        out = io.StringIO()
        out.write('﻿')                       # Excel opens UTF-8 (৳, Bangla names) correctly
        w = csv.writer(out)
        w.writerow(['Meal ID', 'Student ID', 'Name', 'Room', 'Breakfast', 'Lunch', 'Dinner', 'Total meals',
                    'Meal cost (Tk)', 'Fixed charge (Tk)', 'Bill (Tk)', 'Paid (Tk)', 'Due (Tk)'])
        for r in rows:
            p = r['profile']
            w.writerow([p.meal_id, p.student_id, p.name, p.room_no or '', *[r['by_meal'][m] for m in MEALS],
                        r['meals'], f"{r['meal_amount']:.2f}", f"{r['fixed']:.2f}", f"{r['total']:.2f}",
                        f"{r['paid']:.2f}", f"{r['due']:.2f}"])
        return Response(out.getvalue(), mimetype='text/csv', headers={
            'Content-Disposition': f'attachment; filename=meal_bills_{hall}_{data["key"]}.csv'})
    payments = (Payment.query.join(StudentProfile, StudentProfile.user_id == Payment.user_id)
                .filter(StudentProfile.hall == hall, Payment.month == data['key'])
                .order_by(Payment.created_at.desc()).limit(50).all())
    return render_template('billing/bills.html', hall=hall, data=data, s=data['summary'], rows=rows, q=q,
                           show=show, payments=payments, methods=PAYMENT_METHODS,
                           can_write=current_user.can_write_hall(hall))


@bp.route('/payments', methods=['POST'])
@roles_required(*WRITERS)
def add_payment():
    hall, first = _args()
    p = db.session.get(StudentProfile, request.form.get('profile_id', type=int) or 0) or abort(404)
    require_hall_write(p.hall)
    try:
        amount = float(request.form.get('amount') or 0)
    except ValueError:
        amount = 0
    method = request.form.get('method', 'cash')
    if amount <= 0 or method not in PAYMENT_METHODS:
        flash('Enter a payment amount above zero.', 'warning')
    else:
        billing.record_payment(p, first, amount, method, request.form.get('reference', '').strip()[:60], current_user)
        flash(f'৳{amount:,.2f} received from {p.name} for {first:%B %Y}.', 'success')
    nxt = request.form.get('next')
    if nxt == 'student':
        return redirect(url_for('students.detail', pid=p.id, month=billing.month_key(first), _anchor='bill'))
    return _back(p.hall, first, 'billing.bills')


@bp.route('/payments/<int:pay_id>/delete', methods=['POST'])
@roles_required(*WRITERS)
def delete_payment(pay_id):
    pay = db.session.get(Payment, pay_id) or abort(404)
    require_hall_write(pay.hall)
    db.session.delete(pay)
    db.session.commit()
    flash(f'Payment of ৳{pay.amount:,.2f} removed.', 'info')
    return _back(pay.hall, billing.parse_month(pay.month), 'billing.bills')
