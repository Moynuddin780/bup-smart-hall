"""Inbox notifications (the bell) — used by complaints, the notice board and billing."""
from app.extensions import db
from app.models import Notification


def send(user_ids, title, message, type='info', link=None, sender=None):
    """Queue one notification per user; the caller commits."""
    sid = sender.id if sender else None
    n = 0
    for uid in set(user_ids):
        if sender and uid == sender.id:
            continue
        db.session.add(Notification(user_id=uid, sender_id=sid, title=title[:200], message=message,
                                    type=type, link=link))
        n += 1
    return n
