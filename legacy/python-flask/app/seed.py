"""Default accounts + settings created on first run (idempotent)."""
from app.extensions import db
from app.constants import HALLS
from app.models import User, CameraConfig

DEFAULT_USERS = [
    # username, password, role, hall, name, email
    ('superadmin',     'hallguard@2024', 'superadmin', None,     'Super Administrator',  'superadmin@bup.edu.bd'),
    ('male_admin1',    'male@2024',      'admin',      'male',   'Male Hall Admin 1',    'malehall1@bup.edu.bd'),
    ('male_admin2',    'male@2024',      'admin',      'male',   'Male Hall Admin 2',    'malehall2@bup.edu.bd'),
    ('female_admin1',  'female@2024',    'admin',      'female', 'Female Hall Admin 1',  'femalehall1@bup.edu.bd'),
    ('female_admin2',  'female@2024',    'admin',      'female', 'Female Hall Admin 2',  'femalehall2@bup.edu.bd'),
    ('provost_male',   'provost@2024',   'provost',    'male',   'Provost – Male Hall',  'provost.male@bup.edu.bd'),
    ('provost_female', 'provost@2024',   'provost',    'female', 'Provost – Female Hall', 'provost.female@bup.edu.bd'),
    ('registrar',      'registrar@2024', 'registrar',  None,     'University Registrar', 'registrar@bup.edu.bd'),
    ('cook_male',      'cook@2024',      'cook',       'male',   'Male Hall Cook',       None),
    ('cook_female',    'cook@2024',      'cook',       'female', 'Female Hall Cook',     None),
    ('serve_male',     'serve@2024',     'distributor', 'male',  'Male Hall Distributor', None),
    ('serve_female',   'serve@2024',     'distributor', 'female', 'Female Hall Distributor', None),
]

CAMERA_SLOTS = [('gate_in', 'Gate – Entry'), ('gate_out', 'Gate – Exit'),
                ('dining_1', 'Dining Cam 1'), ('dining_2', 'Dining Cam 2'),
                ('dining_3', 'Dining Cam 3'), ('dining_4', 'Dining Cam 4')]


# Columns added after the first release — created on existing databases automatically
NEW_COLUMNS = {
    'camera_configs': {'enabled': 'BOOLEAN NOT NULL DEFAULT 0'},
    'alerts': {'kind': "VARCHAR(10) DEFAULT 'gate'"},
    'notifications': {'link': 'VARCHAR(255)'},
}


def ensure_columns():
    from sqlalchemy import inspect, text
    insp = inspect(db.engine)
    for table, cols in NEW_COLUMNS.items():
        if not insp.has_table(table):
            continue
        have = {c['name'] for c in insp.get_columns(table)}
        for name, ddl in cols.items():
            if name not in have:
                db.session.execute(text(f'ALTER TABLE {table} ADD COLUMN {name} {ddl}'))
    db.session.commit()


def seed_defaults():
    ensure_columns()
    if User.query.count() == 0:
        for uname, pw, role, hall, name, email in DEFAULT_USERS:
            u = User(username=uname, role=role, hall=hall, full_name=name, email=email)
            u.set_password(pw)
            db.session.add(u)
    for hall in HALLS:
        for slot, label in CAMERA_SLOTS:
            if not CameraConfig.query.filter_by(hall=hall, slot=slot).first():
                db.session.add(CameraConfig(hall=hall, slot=slot, url='', label=label))
    db.session.commit()
