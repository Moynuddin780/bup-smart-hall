import os
from datetime import timedelta

BASE_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..'))   # project root (legacy/python-flask/app → ../../..)


class Config:
    SECRET_KEY = os.environ.get('SECRET_KEY', 'bup-smart-hall-dev-key-change-me')
    SQLALCHEMY_DATABASE_URI = os.environ.get(
        'DATABASE_URL', 'sqlite:///' + os.path.join(BASE_DIR, 'instance', 'smarthall.db'))
    SQLALCHEMY_TRACK_MODIFICATIONS = False
    SQLALCHEMY_ENGINE_OPTIONS = {'connect_args': {'check_same_thread': False, 'timeout': 30}}
    MAX_CONTENT_LENGTH = 32 * 1024 * 1024
    PERMANENT_SESSION_LIFETIME = timedelta(hours=12)
    WTF_CSRF_TIME_LIMIT = None

    # Storage
    DATA_DIR = os.path.join(BASE_DIR, 'data')
    FACES_DIR = os.path.join(BASE_DIR, 'data', 'faces')        # {student_id}_{Name}/img*.jpg
    AVATARS_DIR = os.path.join(BASE_DIR, 'data', 'avatars')    # profile pictures
    EXPORTS_DIR = os.path.join(BASE_DIR, 'data', 'exports')
    ATTACH_DIR = os.path.join(BASE_DIR, 'data', 'attachments')   # complaint photos, notice files

    # Face recognition (InsightFace cosine similarity)
    SIM_THRESHOLD = float(os.environ.get('SIM_THRESHOLD', 0.45))

    # Default meal schedule — editable by super admin from Settings
    DEFAULT_MEAL_SCHEDULE = {
        'breakfast': {'start': '08:00', 'end': '10:00'},
        'lunch':     {'start': '13:00', 'end': '15:00'},
        'dinner':    {'start': '20:00', 'end': '22:00'},
    }
    # A day's meals lock at this hour of that same day (02:00 → "by 2 AM tonight")
    DEFAULT_CUTOFF_HOUR = 2
    # Distributor may open a service session this many minutes before/after a window
    DEFAULT_SERVICE_GRACE_MIN = 30
    # How many days ahead a student can plan
    PLAN_DAYS_AHEAD = 7
    # Movements after this hour (or before 05:00) raise a late-night alert
    DEFAULT_LATE_HOUR = 23


class TestConfig(Config):
    TESTING = True
    WTF_CSRF_ENABLED = False
    SQLALCHEMY_DATABASE_URI = 'sqlite://'
