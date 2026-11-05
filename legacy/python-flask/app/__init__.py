"""
BUP Smart Hall — unified hall management for Bangladesh University of Professionals.

Merges HallGuard (face-recognition gate entry/exit) and SmartDine (hall dining),
and adds student self-service meal planning and counter-based meal distribution.
"""
import os
from datetime import datetime

from flask import Flask, render_template, request, redirect, url_for, jsonify
from flask_login import current_user
from flask_wtf.csrf import CSRFError

from app.config import Config
from app.extensions import db, login_manager, csrf
from app.constants import HALLS, ROLES, MEALS, MEAL_STATUS, COMPLAINT_STATUS, COMPLAINT_PRIORITY, PAYMENT_METHODS


def create_app(config_class=Config):
    root = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..'))   # project root
    app = Flask(__name__, template_folder=os.path.join(root, 'frontend', 'templates'),
                static_folder=os.path.join(root, 'frontend', 'static'), instance_path=os.path.join(root, 'instance'))
    app.config.from_object(config_class)
    for d in (app.instance_path, app.config['FACES_DIR'], app.config['AVATARS_DIR'], app.config['EXPORTS_DIR'],
              app.config['ATTACH_DIR']):
        os.makedirs(d, exist_ok=True)

    db.init_app(app)
    csrf.init_app(app)
    login_manager.init_app(app)
    login_manager.login_view = 'auth.login'
    login_manager.login_message = 'Please sign in to continue.'
    login_manager.login_message_category = 'warning'

    from app.models import User

    @login_manager.user_loader
    def load_user(uid):
        u = db.session.get(User, int(uid))
        return u if u and u.is_active else None

    from app.routes import (auth, main, students, gate, cameras, meals, kitchen, service, student, staff,
                            notices, settings, api, complaints, board, billing)
    for bp in (auth.bp, main.bp, students.bp, gate.bp, cameras.bp, meals.bp, kitchen.bp, service.bp,
               student.bp, staff.bp, notices.bp, settings.bp, api.bp, complaints.bp, board.bp, billing.bp):
        app.register_blueprint(bp)

    _register_template_helpers(app)
    _register_errors(app)
    _register_cli(app)

    @app.before_request
    def force_password_change():
        if (current_user.is_authenticated and current_user.must_change_password
                and request.endpoint not in ('auth.change_password', 'auth.logout', 'static', 'main.user_photo')):
            return redirect(url_for('auth.change_password'))

    with app.app_context():
        db.create_all()
        from app.seed import seed_defaults
        seed_defaults()

    return app


def _register_template_helpers(app):
    from app.services import meals as meal_svc

    @app.context_processor
    def inject_globals():
        ctx = {'HALLS': HALLS, 'ROLES': ROLES, 'MEALS': MEALS, 'MEAL_STATUS': MEAL_STATUS,
               'COMPLAINT_STATUS': COMPLAINT_STATUS, 'COMPLAINT_PRIORITY': COMPLAINT_PRIORITY,
               'PAYMENT_METHODS': PAYMENT_METHODS,
               'now': datetime.now(), 'APP_NAME': 'BUP Smart Hall'}
        if current_user.is_authenticated:
            from app.models import Notification, Complaint
            ctx['current_meal'] = meal_svc.current_meal()
            ctx['unread_count'] = Notification.query.filter_by(user_id=current_user.id, is_read=False).count()
            if current_user.is_monitor:
                ctx['open_complaints'] = Complaint.query.filter(
                    Complaint.hall.in_(current_user.readable_halls), Complaint.status == 'pending').count()
        return ctx

    @app.template_filter('dt')
    def fmt_dt(v, fmt='%d %b %Y, %I:%M %p'):
        return v.strftime(fmt) if v else '—'

    @app.template_filter('tk')
    def fmt_taka(v, places=2):
        return '—' if v is None else f'৳{v:,.{places}f}'

    @app.template_filter('ago')
    def fmt_ago(v):
        if not v:
            return '—'
        s = int((datetime.now() - v).total_seconds())
        for size, unit in ((86400, 'day'), (3600, 'hour'), (60, 'minute')):
            if s >= size:
                n = s // size
                return f'{n} {unit}{"s" if n > 1 else ""} ago'
        return 'just now'

    @app.template_filter('hall_name')
    def hall_name(h):
        return HALLS.get(h, {}).get('name', h or '—')


def _register_errors(app):
    def _render(code, title, msg):
        if request.path.startswith('/api/') or request.is_json:
            return jsonify({'ok': False, 'msg': msg}), code
        return render_template('errors/error.html', code=code, title=title, msg=msg), code

    app.register_error_handler(403, lambda e: _render(403, 'Access denied', 'You do not have permission for this page.'))
    app.register_error_handler(404, lambda e: _render(404, 'Not found', 'The page you are looking for does not exist.'))
    app.register_error_handler(413, lambda e: _render(413, 'Upload too large', 'Files must be under 32 MB in total.'))
    app.register_error_handler(CSRFError, lambda e: _render(400, 'Session expired', 'Your form expired. Please go back, refresh and try again.'))


def _register_cli(app):
    @app.cli.command('import-legacy')
    def import_legacy_cmd():
        """Import HallGuard JSON database + face photos (see scripts/import_legacy.py)."""
        from scripts.import_legacy import run
        run()
