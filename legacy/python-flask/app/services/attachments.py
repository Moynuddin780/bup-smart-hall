"""Uploaded files for complaints and notices (data/attachments). Images are re-encoded."""
import os
import uuid

from flask import current_app
from PIL import Image, ImageOps

from app.constants import ALLOWED_IMG

MAX_SIDE = 1600


def root():
    return current_app.config['ATTACH_DIR']


def path_of(name):
    return os.path.join(root(), os.path.basename(name))


def _ext(filename):
    return filename.rsplit('.', 1)[1].lower() if '.' in filename else ''


def save(file_storage, prefix, allow_pdf=False):
    """Store an upload. Returns the stored file name, or None if it is not a valid image/PDF."""
    if not file_storage or not file_storage.filename:
        return None
    ext = _ext(file_storage.filename)
    os.makedirs(root(), exist_ok=True)
    name = f'{prefix}_{uuid.uuid4().hex[:12]}'
    if ext in ALLOWED_IMG:
        try:
            img = ImageOps.exif_transpose(Image.open(file_storage.stream)).convert('RGB')
        except Exception:
            return None
        img.thumbnail((MAX_SIDE, MAX_SIDE), Image.LANCZOS)
        img.save(os.path.join(root(), name + '.jpg'), 'JPEG', quality=85)
        return name + '.jpg'
    if allow_pdf and ext == 'pdf':
        head = file_storage.stream.read(5)
        if head != b'%PDF-':
            return None
        file_storage.stream.seek(0)
        file_storage.save(os.path.join(root(), name + '.pdf'))
        return name + '.pdf'
    return None


def remove(name):
    if name and os.path.isfile(path_of(name)):
        os.remove(path_of(name))
