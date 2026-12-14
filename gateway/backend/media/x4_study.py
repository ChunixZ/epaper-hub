"""Offline X4 grades. Bind each card to one review state and one reader."""

import hashlib
import hmac
import time

from backend.media.converters import apply_vocab_review


def active_deck(store):
    deck = (store.get_setting("vocab") or {}).get("active_deck", "ielts")
    return "ielts" if deck == "starter_ielts" else deck


def reader_key(store, reader):
    return hmac.digest(store.key_path.read_bytes().strip(), b"x4-study-v1\0" + reader.encode(), "sha256")


def stamp(key, word_id, due):
    state = f"{word_id:08x}{due:08x}"
    return state + hmac.new(key, state.encode(), hashlib.sha256).hexdigest()[:16]


def lesson(store, reader, offset, limit):
    deck, now = active_deck(store), int(time.time())
    key = reader_key(store, reader)
    with store._conn() as db:
        db.execute("BEGIN")
        query = " FROM vocab_words WHERE deck=? AND next_due_ts<=?"
        total = db.execute("SELECT COUNT(*)" + query, (deck, now)).fetchone()[0]
        if offset >= total:
            offset = 0
        rows = db.execute(
            "SELECT id,next_due_ts,word,phonetic,meaning,example"
            + query
            + " ORDER BY next_due_ts=0,next_due_ts,id LIMIT ? OFFSET ?",
            (deck, now, limit, offset),
        ).fetchall()
    return offset, total, [(stamp(key, row[0], row[1]).encode(), row[2:]) for row in rows]


def submit(store, reader, answers):
    key = reader_key(store, reader)
    now = int(time.time())
    stale = False
    with store._conn() as db:
        # Compare and advance the schedule in the same transaction as the receipt.
        db.execute("BEGIN IMMEDIATE")
        for item in answers:
            ticket = item.ticket
            word_id, due = int(ticket[:8], 16), int(ticket[8:16], 16)
            if not hmac.compare_digest(ticket, stamp(key, word_id, due)):
                raise ValueError("invalid study ticket")
            old = db.execute("SELECT known FROM x4_reviews WHERE ticket=?", (ticket,)).fetchone()
            if old is not None:
                stale |= bool(old[0]) != item.known
                continue
            row = db.execute("SELECT * FROM vocab_words WHERE id=?", (word_id,)).fetchone()
            if not row or row["next_due_ts"] != due:
                stale = True
                continue
            apply_vocab_review(db, row, item.known, now)
            db.execute(
                "INSERT INTO x4_reviews(ticket,word_id,deck,reader,known,received) VALUES(?,?,?,?,?,?)",
                (ticket, word_id, row["deck"], reader, int(item.known), now),
            )
    return stale


def progress(store):
    deck, now = active_deck(store), int(time.time())
    with store._conn() as db:
        db.execute("BEGIN")
        total, new, due = db.execute(
            "SELECT count(*),count(*) FILTER(WHERE next_due_ts=0),"
            "count(*) FILTER(WHERE next_due_ts BETWEEN 1 AND ?) FROM vocab_words WHERE deck=?",
            (now, deck),
        ).fetchone()
        # Use the same Beijing day boundary as the X4 display.
        today = (now + 28800) // 86400 * 86400 - 28800
        seen, known, last = db.execute(
            "SELECT count(*) FILTER(WHERE received>=?),count(*) FILTER(WHERE received>=? AND known=1),"
            "max(received) FROM x4_reviews WHERE deck=?",
            (today, today, deck),
        ).fetchone()
    return {"deck": deck, "total": total, "new": new, "due": due, "today": seen, "known": known, "last": last}
