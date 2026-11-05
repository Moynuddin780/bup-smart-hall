import hashlib
import hmac
import json
from datetime import datetime, date

from flask_login import UserMixin
from werkzeug.security import generate_password_hash, check_password_hash

from app.extensions import db
from app.constants import HALLS, ROLES, MONITOR_ROLES

LEGACY_PREFIX = 'legacy_sha256:'


class User(UserMixin, db.Model):
    __tablename__ = 'users'
    id            = db.Column(db.Integer, primary_key=True)
    username      = db.Column(db.String(60), unique=True, nullable=False, index=True)
    password_hash = db.Column(db.String(256), nullable=False)
    role          = db.Column(db.String(20), nullable=False, index=True)
    hall          = db.Column(db.String(20), index=True)          # 'male' / 'female' / None
    full_name     = db.Column(db.String(120), nullable=False, default='')
    email         = db.Column(db.String(120))
    phone         = db.Column(db.String(30))
    avatar        = db.Column(db.String(255))                     # file name in data/avatars
    is_active     = db.Column(db.Boolean, default=True, nullable=False)
    must_change_password = db.Column(db.Boolean, default=False, nullable=False)
    created_at    = db.Column(db.DateTime, default=datetime.now)
    last_login    = db.Column(db.DateTime)

    student = db.relationship('StudentProfile', back_populates='user', uselist=False,
                              cascade='all, delete-orphan')

    # ── passwords ──
    def set_password(self, password):
        self.password_hash = generate_password_hash(password)

    def check_password(self, password):
        """Supports hashes imported from HallGuard (plain sha256) and upgrades them."""
        if self.password_hash.startswith(LEGACY_PREFIX):
            legacy = self.password_hash[len(LEGACY_PREFIX):]
            ok = hmac.compare_digest(legacy, hashlib.sha256(password.encode()).hexdigest())
            if ok:
                self.set_password(password)
            return ok
        return check_password_hash(self.password_hash, password)

    # ── permissions ──
    @property
    def role_label(self):
        return ROLES.get(self.role, {}).get('label', self.role)

    @property
    def is_student(self):
        return self.role == 'student'

    @property
    def readable_halls(self):
        if self.role in ('superadmin', 'registrar'):
            return list(HALLS)
        return [self.hall] if self.hall in HALLS else []

    @property
    def writable_halls(self):
        if self.role == 'superadmin':
            return list(HALLS)
        if self.role == 'admin' and self.hall in HALLS:
            return [self.hall]
        return []

    def can_read_hall(self, hall):
        return hall in self.readable_halls

    def can_write_hall(self, hall):
        return hall in self.writable_halls

    @property
    def is_monitor(self):
        return self.role in MONITOR_ROLES

    @property
    def initials(self):
        parts = (self.full_name or self.username).split()
        return ''.join(p[0] for p in parts[:2]).upper()

    def __repr__(self):
        return f'<User {self.username} ({self.role})>'


class StudentProfile(db.Model):
    __tablename__ = 'student_profiles'
    id             = db.Column(db.Integer, primary_key=True)
    user_id        = db.Column(db.Integer, db.ForeignKey('users.id'), unique=True, nullable=False)
    student_id     = db.Column(db.String(30), unique=True, nullable=False, index=True)
    meal_id        = db.Column(db.String(12), unique=True, nullable=False, index=True)
    hall           = db.Column(db.String(20), nullable=False, index=True)
    room_no        = db.Column(db.String(20))
    faculty        = db.Column(db.String(120))
    department     = db.Column(db.String(120))
    batch          = db.Column(db.String(20))
    blood_group    = db.Column(db.String(5))
    guardian_name  = db.Column(db.String(120))
    guardian_phone = db.Column(db.String(30))
    home_address   = db.Column(db.String(255))
    face_folder    = db.Column(db.String(255))     # folder name inside data/faces
    face_count     = db.Column(db.Integer, default=0)
    meal_enabled   = db.Column(db.Boolean, default=True, nullable=False)  # hall can suspend dining
    created_by     = db.Column(db.String(60))
    created_at     = db.Column(db.DateTime, default=datetime.now)

    user = db.relationship('User', back_populates='student')

    @property
    def name(self):
        return self.user.full_name if self.user else ''

    @property
    def active(self):
        return bool(self.user and self.user.is_active)


class MealPreference(db.Model):
    """A student's meal choice for one date. No row → all meals ON (default)."""
    __tablename__ = 'meal_preferences'
    id         = db.Column(db.Integer, primary_key=True)
    user_id    = db.Column(db.Integer, db.ForeignKey('users.id'), nullable=False, index=True)
    date       = db.Column(db.Date, nullable=False, index=True)
    breakfast  = db.Column(db.Boolean, default=True, nullable=False)
    lunch      = db.Column(db.Boolean, default=True, nullable=False)
    dinner     = db.Column(db.Boolean, default=True, nullable=False)
    updated_at = db.Column(db.DateTime, default=datetime.now, onupdate=datetime.now)
    updated_by = db.Column(db.Integer, db.ForeignKey('users.id'))

    __table_args__ = (db.UniqueConstraint('user_id', 'date', name='uq_pref_user_date'),)


class MealRecord(db.Model):
    """Who actually took a meal — marked by a distributor, dining camera or admin."""
    __tablename__ = 'meal_records'
    id          = db.Column(db.Integer, primary_key=True)
    user_id     = db.Column(db.Integer, db.ForeignKey('users.id'), nullable=False, index=True)
    hall        = db.Column(db.String(20), nullable=False, index=True)
    date        = db.Column(db.Date, nullable=False, index=True)
    meal_type   = db.Column(db.String(20), nullable=False)
    status      = db.Column(db.String(20), nullable=False, default='ate_in_dining')
    entitled    = db.Column(db.Boolean, default=True, nullable=False)   # was meal ON?
    method      = db.Column(db.String(20), default='counter')           # counter / camera / manual
    served_by   = db.Column(db.Integer, db.ForeignKey('users.id'))
    served_at   = db.Column(db.DateTime, default=datetime.now)
    confidence  = db.Column(db.Float)
    camera      = db.Column(db.String(30))
    notes       = db.Column(db.String(255))

    student = db.relationship('User', foreign_keys=[user_id])
    server  = db.relationship('User', foreign_keys=[served_by])

    __table_args__ = (db.UniqueConstraint('user_id', 'date', 'meal_type', name='uq_record_user_date_meal'),)


class DiningVisit(db.Model):
    """A student recognised by a dining-hall camera during a meal window.

    Kept separate from MealRecord (served at the counter) so the camera never
    blocks serving; reports combine both. entitled=False means the student came
    to dining although their meal was OFF (SmartDine's "unauthorized").
    """
    __tablename__ = 'dining_visits'
    id         = db.Column(db.Integer, primary_key=True)
    user_id    = db.Column(db.Integer, db.ForeignKey('users.id'), nullable=False, index=True)
    hall       = db.Column(db.String(20), nullable=False, index=True)
    date       = db.Column(db.Date, nullable=False, index=True)
    meal_type  = db.Column(db.String(20), nullable=False)
    entitled   = db.Column(db.Boolean, nullable=False)
    seen_at    = db.Column(db.DateTime, default=datetime.now)
    camera     = db.Column(db.String(30))
    confidence = db.Column(db.Float)

    student = db.relationship('User')

    __table_args__ = (db.UniqueConstraint('user_id', 'date', 'meal_type', name='uq_visit_user_date_meal'),)


class ServiceSession(db.Model):
    """A distributor 'turns on' a meal service for a hall; counting happens inside it."""
    __tablename__ = 'service_sessions'
    id         = db.Column(db.Integer, primary_key=True)
    hall       = db.Column(db.String(20), nullable=False, index=True)
    date       = db.Column(db.Date, nullable=False)
    meal_type  = db.Column(db.String(20), nullable=False)
    started_by = db.Column(db.Integer, db.ForeignKey('users.id'))
    started_at = db.Column(db.DateTime, default=datetime.now)
    ended_at   = db.Column(db.DateTime)
    ended_by   = db.Column(db.Integer, db.ForeignKey('users.id'))

    starter = db.relationship('User', foreign_keys=[started_by])

    __table_args__ = (db.UniqueConstraint('hall', 'date', 'meal_type', name='uq_service_hall_date_meal'),)

    @property
    def is_open(self):
        return self.ended_at is None


class DailyMenu(db.Model):
    """Cook-posted menu, shown to students while planning."""
    __tablename__ = 'daily_menus'
    id         = db.Column(db.Integer, primary_key=True)
    hall       = db.Column(db.String(20), nullable=False)
    date       = db.Column(db.Date, nullable=False)
    meal_type  = db.Column(db.String(20), nullable=False)
    items      = db.Column(db.String(500), nullable=False)
    posted_by  = db.Column(db.Integer, db.ForeignKey('users.id'))
    updated_at = db.Column(db.DateTime, default=datetime.now, onupdate=datetime.now)

    __table_args__ = (db.UniqueConstraint('hall', 'date', 'meal_type', name='uq_menu_hall_date_meal'),)


class MovementLog(db.Model):
    """Gate entry/exit log (HallGuard)."""
    __tablename__ = 'movement_logs'
    id          = db.Column(db.Integer, primary_key=True)
    user_id     = db.Column(db.Integer, db.ForeignKey('users.id'), nullable=False, index=True)
    hall        = db.Column(db.String(20), nullable=False, index=True)
    direction   = db.Column(db.String(4), nullable=False)          # in / out
    timestamp   = db.Column(db.DateTime, nullable=False, default=datetime.now, index=True)
    confidence  = db.Column(db.Float)
    method      = db.Column(db.String(10), default='face')         # face / manual
    logged_by   = db.Column(db.String(60))

    student = db.relationship('User')

    @property
    def date(self):
        return self.timestamp.date()

    @property
    def time(self):
        return self.timestamp.strftime('%H:%M:%S')


class Alert(db.Model):
    __tablename__ = 'alerts'
    id         = db.Column(db.Integer, primary_key=True)
    hall       = db.Column(db.String(20), index=True)
    kind       = db.Column(db.String(10), default='gate')            # gate / dining
    level      = db.Column(db.String(10), default='warning')       # info / warning / danger
    title      = db.Column(db.String(200), nullable=False)
    message    = db.Column(db.String(500))
    user_id    = db.Column(db.Integer, db.ForeignKey('users.id'))
    created_at = db.Column(db.DateTime, default=datetime.now, index=True)
    resolved   = db.Column(db.Boolean, default=False)

    student = db.relationship('User')


class CameraConfig(db.Model):
    """slot: gate_in / gate_out / dining_1 … dining_4"""
    __tablename__ = 'camera_configs'
    id      = db.Column(db.Integer, primary_key=True)
    hall    = db.Column(db.String(20), nullable=False)
    slot    = db.Column(db.String(20), nullable=False)
    url     = db.Column(db.String(500), default='')
    label   = db.Column(db.String(60))
    enabled = db.Column(db.Boolean, default=False, nullable=False)   # "Always on": auto-start & restart

    __table_args__ = (db.UniqueConstraint('hall', 'slot', name='uq_camera_hall_slot'),)


class Notification(db.Model):
    __tablename__ = 'notifications'
    id         = db.Column(db.Integer, primary_key=True)
    user_id    = db.Column(db.Integer, db.ForeignKey('users.id'), index=True)
    sender_id  = db.Column(db.Integer, db.ForeignKey('users.id'))
    title      = db.Column(db.String(200))
    message    = db.Column(db.Text)
    type       = db.Column(db.String(20), default='info')
    link       = db.Column(db.String(255))                     # page the notice is about
    is_read    = db.Column(db.Boolean, default=False)
    created_at = db.Column(db.DateTime, default=datetime.now)

    sender = db.relationship('User', foreign_keys=[sender_id])


class Setting(db.Model):
    __tablename__ = 'settings'
    key   = db.Column(db.String(60), primary_key=True)
    value = db.Column(db.Text)

    @staticmethod
    def get(key, default=None):
        row = db.session.get(Setting, key)
        if row is None or row.value is None:
            return default
        try:
            return json.loads(row.value)
        except ValueError:
            return default

    @staticmethod
    def put(key, value):
        row = db.session.get(Setting, key) or Setting(key=key)
        row.value = json.dumps(value)
        db.session.add(row)


class Complaint(db.Model):
    """A problem reported by a student; hall admins move it pending → in process → solved."""
    __tablename__ = 'complaints'
    id          = db.Column(db.Integer, primary_key=True)
    user_id     = db.Column(db.Integer, db.ForeignKey('users.id'), nullable=False, index=True)
    hall        = db.Column(db.String(20), nullable=False, index=True)
    category    = db.Column(db.String(20), nullable=False, default='other')
    subject     = db.Column(db.String(150), nullable=False)
    description = db.Column(db.Text, nullable=False)
    location    = db.Column(db.String(80))                         # room / floor / place
    priority    = db.Column(db.String(10), nullable=False, default='normal')
    status      = db.Column(db.String(20), nullable=False, default='pending', index=True)
    photo       = db.Column(db.String(255))                        # file name in data/attachments
    admin_note  = db.Column(db.Text)                               # latest reply shown to the student
    created_at  = db.Column(db.DateTime, default=datetime.now, index=True)
    updated_at  = db.Column(db.DateTime, default=datetime.now)
    resolved_at = db.Column(db.DateTime)
    handled_by  = db.Column(db.Integer, db.ForeignKey('users.id'))

    student = db.relationship('User', foreign_keys=[user_id])
    handler = db.relationship('User', foreign_keys=[handled_by])
    updates = db.relationship('ComplaintUpdate', back_populates='complaint', cascade='all, delete-orphan',
                              order_by='ComplaintUpdate.created_at')

    @property
    def ticket(self):
        return f'C-{self.id:05d}'

    @property
    def is_open(self):
        return self.status in ('pending', 'in_progress')


class ComplaintUpdate(db.Model):
    """Timeline entry: every status change or reply on a complaint."""
    __tablename__ = 'complaint_updates'
    id           = db.Column(db.Integer, primary_key=True)
    complaint_id = db.Column(db.Integer, db.ForeignKey('complaints.id'), nullable=False, index=True)
    status       = db.Column(db.String(20))
    note         = db.Column(db.Text)
    by_id        = db.Column(db.Integer, db.ForeignKey('users.id'))
    created_at   = db.Column(db.DateTime, default=datetime.now)

    complaint = db.relationship('Complaint', back_populates='updates')
    by        = db.relationship('User')


class Announcement(db.Model):
    """Notice-board post (programs, announcements). hall=None → every hall."""
    __tablename__ = 'announcements'
    id              = db.Column(db.Integer, primary_key=True)
    hall            = db.Column(db.String(20), index=True)
    category        = db.Column(db.String(20), nullable=False, default='general')
    title           = db.Column(db.String(200), nullable=False)
    body            = db.Column(db.Text, nullable=False)
    event_at        = db.Column(db.DateTime)                      # for programs / events
    venue           = db.Column(db.String(120))
    pinned          = db.Column(db.Boolean, default=False, nullable=False)
    expires_on      = db.Column(db.Date)                          # hidden from students after this day
    attachment      = db.Column(db.String(255))                   # file name in data/attachments
    attachment_name = db.Column(db.String(255))                   # original file name
    created_by      = db.Column(db.Integer, db.ForeignKey('users.id'))
    created_at      = db.Column(db.DateTime, default=datetime.now, index=True)
    updated_at      = db.Column(db.DateTime, default=datetime.now)

    author = db.relationship('User')

    @property
    def attachment_is_image(self):
        return bool(self.attachment) and not self.attachment.lower().endswith('.pdf')

    @property
    def expired(self):
        return bool(self.expires_on and self.expires_on < date.today())


class Expense(db.Model):
    """One bazar / dining cost line. scope: breakfast / lunch / dinner / day / month (see EXPENSE_SCOPES)."""
    __tablename__ = 'expenses'
    id         = db.Column(db.Integer, primary_key=True)
    hall       = db.Column(db.String(20), nullable=False, index=True)
    date       = db.Column(db.Date, nullable=False, index=True)
    scope      = db.Column(db.String(10), nullable=False, default='day')
    item       = db.Column(db.String(120), nullable=False)
    quantity   = db.Column(db.Float)
    unit       = db.Column(db.String(20))
    unit_price = db.Column(db.Float)
    amount     = db.Column(db.Float, nullable=False)
    note       = db.Column(db.String(255))
    created_by = db.Column(db.Integer, db.ForeignKey('users.id'))
    created_at = db.Column(db.DateTime, default=datetime.now)

    author = db.relationship('User')


class BillingMonth(db.Model):
    """Per hall-month billing options; a closed month's costs can no longer change."""
    __tablename__ = 'billing_months'
    id           = db.Column(db.Integer, primary_key=True)
    hall         = db.Column(db.String(20), nullable=False)
    month        = db.Column(db.String(7), nullable=False)        # 'YYYY-MM'
    fixed_charge = db.Column(db.Float, default=0, nullable=False)  # per student who ate that month
    closed       = db.Column(db.Boolean, default=False, nullable=False)
    closed_at    = db.Column(db.DateTime)
    closed_by    = db.Column(db.Integer, db.ForeignKey('users.id'))

    __table_args__ = (db.UniqueConstraint('hall', 'month', name='uq_billing_hall_month'),)


class Payment(db.Model):
    """Money a student paid against a month's meal bill."""
    __tablename__ = 'payments'
    id          = db.Column(db.Integer, primary_key=True)
    user_id     = db.Column(db.Integer, db.ForeignKey('users.id'), nullable=False, index=True)
    hall        = db.Column(db.String(20), nullable=False, index=True)
    month       = db.Column(db.String(7), nullable=False, index=True)
    amount      = db.Column(db.Float, nullable=False)
    method      = db.Column(db.String(20), default='cash')
    reference   = db.Column(db.String(60))
    received_by = db.Column(db.Integer, db.ForeignKey('users.id'))
    created_at  = db.Column(db.DateTime, default=datetime.now)

    student  = db.relationship('User', foreign_keys=[user_id])
    receiver = db.relationship('User', foreign_keys=[received_by])
