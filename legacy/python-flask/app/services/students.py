"""Student records, face-photo folders, avatars and meal IDs."""
import glob
import os
import re
import shutil
import uuid

from flask import current_app
from PIL import Image, ImageOps
from sqlalchemy import func

from app.extensions import db
from app.constants import HALLS, ALLOWED_IMG
from app.models import StudentProfile, User


def faces_root():
    return current_app.config['FACES_DIR']


def avatars_root():
    return current_app.config['AVATARS_DIR']


def safe_folder_name(student_id, name):
    clean = re.sub(r'[^A-Za-z0-9._-]+', '_', name.strip()).strip('_')
    return f'{student_id}_{clean}'


def ext_ok(filename):
    return '.' in filename and filename.rsplit('.', 1)[1].lower() in ALLOWED_IMG


# ─────────────────────────── meal IDs ───────────────────────────
def next_meal_id(hall):
    """M1001, M1002 … / F1001 … — short, unique, typed at the counter."""
    prefix = HALLS[hall]['prefix']
    ids = [r[0] for r in db.session.query(StudentProfile.meal_id)
           .filter(StudentProfile.meal_id.like(f'{prefix}%')).all()]
    nums = [int(i[len(prefix):]) for i in ids if i[len(prefix):].isdigit()]
    return f'{prefix}{max(nums, default=1000) + 1}'


def meal_id_taken(meal_id, exclude_profile_id=None):
    q = StudentProfile.query.filter(func.upper(StudentProfile.meal_id) == meal_id.upper())
    if exclude_profile_id:
        q = q.filter(StudentProfile.id != exclude_profile_id)
    return db.session.query(q.exists()).scalar()


# ─────────────────────────── face photos ───────────────────────────
def face_dir(profile, create=False):
    if not profile.face_folder:
        profile.face_folder = safe_folder_name(profile.student_id, profile.name)
    path = os.path.join(faces_root(), profile.face_folder)
    if create:
        os.makedirs(path, exist_ok=True)
    return path


def list_face_photos(profile):
    folder = face_dir(profile)
    if not os.path.isdir(folder):
        return []
    files = [f for ext in ALLOWED_IMG for f in glob.glob(os.path.join(folder, f'*.{ext}'))]
    return sorted((os.path.basename(f) for f in files), key=_natural_key)


def _natural_key(s):
    return [int(t) if t.isdigit() else t.lower() for t in re.split(r'(\d+)', s)]


def save_face_photos(profile, files):
    folder = face_dir(profile, create=True)
    existing = list_face_photos(profile)
    nums = [int(m.group(1)) for f in existing if (m := re.match(r'img(\d+)\.', f))]
    idx = max(nums, default=0)
    saved = 0
    for f in files:
        if not f or not f.filename or not ext_ok(f.filename):
            continue
        idx += 1
        ext = f.filename.rsplit('.', 1)[1].lower()
        f.save(os.path.join(folder, f'img{idx}.{ext}'))
        saved += 1
    profile.face_count = len(list_face_photos(profile))
    return saved


def delete_face_photo(profile, filename):
    path = os.path.join(face_dir(profile), os.path.basename(filename))
    if os.path.isfile(path):
        os.remove(path)
    profile.face_count = len(list_face_photos(profile))


def delete_face_folder(profile):
    folder = face_dir(profile)
    if os.path.isdir(folder):
        shutil.rmtree(folder, ignore_errors=True)


def rename_face_folder(profile, new_name):
    """Keep folder name in sync with the student's name (HallGuard convention)."""
    old = face_dir(profile)
    new_folder = safe_folder_name(profile.student_id, new_name)
    if new_folder == profile.face_folder:
        return
    new = os.path.join(faces_root(), new_folder)
    if os.path.isdir(old) and not os.path.exists(new):
        os.rename(old, new)
    profile.face_folder = new_folder


# ─────────────────────────── avatars ───────────────────────────
def save_avatar(user, file_storage):
    """Center-crop to a square 512px JPEG. Returns True on success."""
    if not file_storage or not file_storage.filename or not ext_ok(file_storage.filename):
        return False
    try:
        img = Image.open(file_storage.stream)
        img = ImageOps.exif_transpose(img).convert('RGB')
        img = ImageOps.fit(img, (512, 512), Image.LANCZOS)
    except Exception:
        return False
    os.makedirs(avatars_root(), exist_ok=True)
    name = f'u{user.id}_{uuid.uuid4().hex[:8]}.jpg'
    img.save(os.path.join(avatars_root(), name), 'JPEG', quality=88)
    remove_avatar(user)
    user.avatar = name
    return True


def remove_avatar(user):
    if user.avatar:
        p = os.path.join(avatars_root(), os.path.basename(user.avatar))
        if os.path.isfile(p):
            os.remove(p)
        user.avatar = None


def photo_source(user):
    """('avatar', name) | ('face', filename) | (None, None) — best picture of a student."""
    if user.avatar and os.path.isfile(os.path.join(avatars_root(), user.avatar)):
        return 'avatar', user.avatar
    if user.student:
        photos = list_face_photos(user.student)
        if photos:
            return 'face', photos[0]
    return None, None


def create_student(form, hall, actor):
    """Create the login account + profile. Returns (profile, error)."""
    sid = form.get('student_id', '').strip()
    name = form.get('full_name', '').strip()
    if not sid or not name or hall not in HALLS:
        return None, 'Student ID, full name and hall are required.'
    if StudentProfile.query.filter_by(student_id=sid).first() or User.query.filter_by(username=sid).first():
        return None, f'Student ID {sid} already exists.'
    meal_id = (form.get('meal_id') or '').strip().upper() or next_meal_id(hall)
    if meal_id_taken(meal_id):
        return None, f'Meal ID {meal_id} is already used.'
    user = User(username=sid, full_name=name, role='student', hall=hall,
                email=form.get('email', '').strip() or None,
                phone=form.get('phone', '').strip() or None,
                must_change_password=True)
    user.set_password(form.get('password') or sid)
    db.session.add(user)
    db.session.flush()
    profile = StudentProfile(
        user_id=user.id, student_id=sid, meal_id=meal_id, hall=hall,
        room_no=form.get('room_no', '').strip(), faculty=form.get('faculty', '').strip(),
        department=form.get('department', '').strip(), batch=form.get('batch', '').strip(),
        blood_group=form.get('blood_group', '').strip() or None,
        guardian_name=form.get('guardian_name', '').strip() or None,
        guardian_phone=form.get('guardian_phone', '').strip() or None,
        home_address=form.get('home_address', '').strip() or None,
        created_by=actor.username)
    profile.user = user
    profile.face_folder = safe_folder_name(sid, name)
    db.session.add(profile)
    face_dir(profile, create=True)
    db.session.commit()
    return profile, None
