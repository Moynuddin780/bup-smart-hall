from functools import wraps

from flask import abort, flash, redirect, request, url_for, jsonify
from flask_login import current_user


def roles_required(*roles):
    """Login + role gate. JSON requests get a JSON 403 instead of a redirect."""
    def deco(f):
        @wraps(f)
        def wrapper(*a, **kw):
            if not current_user.is_authenticated:
                return redirect(url_for('auth.login', next=request.full_path))
            if current_user.role not in roles:
                if request.is_json or request.path.startswith('/api/'):
                    return jsonify({'ok': False, 'msg': 'Access denied.'}), 403
                flash('You do not have access to that page.', 'danger')
                return redirect(home_for(current_user))
            return f(*a, **kw)
        return wrapper
    return deco


def require_hall_read(hall):
    if not current_user.can_read_hall(hall):
        abort(403)


def require_hall_write(hall):
    if not current_user.can_write_hall(hall):
        abort(403)


def home_for(user):
    return url_for({
        'student': 'student.dashboard',
        'cook': 'kitchen.dashboard',
        'distributor': 'service.home',
    }.get(user.role, 'main.dashboard'))


def hall_arg(default_all=True):
    """Hall selected via ?hall=…, limited to what the user can read."""
    halls = current_user.readable_halls
    h = request.args.get('hall', '')
    if h in halls:
        return [h], h
    return (halls if default_all else halls[:1]), ''


def safe_next(default):
    """A same-site path from ?next= / form 'next', else `default` (no open redirects)."""
    nxt = request.values.get('next', '')
    return nxt if nxt.startswith('/') and not nxt.startswith('//') and '\\' not in nxt else default
