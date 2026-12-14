"""Disposable local database. No access to the user's progress."""

import os
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch


def check(root):
    from backend.config_store import ConfigStore
    from backend.media.converters import add_vocab_word, review_vocab_word
    from backend.media.x4_study import lesson, progress, submit

    store = ConfigStore(root)
    store.set_setting("vocab", {"active_deck": "demo"})
    for i in range(16):
        add_vocab_word(store, "sample" + str(i), "demo", deck="demo")

    def batch(reader="desk"):
        return [
            SimpleNamespace(ticket=t.decode(), known=i != 0)
            for i, (t, _) in enumerate(lesson(store, reader, 0, 12)[2])
        ]

    now = 1797070000
    with patch("time.time", return_value=now):
        items = batch()
        assert len(items) == 12 and progress(store)["new"] == 16
        try:
            submit(store, "desk", [items[0], batch("another")[1]])
            raise AssertionError("wrong reader")
        except ValueError:
            pass
        assert progress(store)["today"] == 0
        with ThreadPoolExecutor(max_workers=4) as pool:
            assert not any(pool.map(lambda _: submit(store, "desk", items), range(4)))
        store = ConfigStore(root)
        assert not submit(store, "desk", items)
        assert progress(store) == {
            "deck": "demo",
            "total": 16,
            "new": 4,
            "due": 0,
            "today": 12,
            "known": 11,
            "last": now,
        }
        assert len(batch()) == 4
        with store._conn() as db:
            rows = db.execute("SELECT next_due_ts,reps FROM vocab_words ORDER BY id").fetchall()
        assert tuple(rows[0]) == (now + 300, 0) and tuple(rows[1]) == (now + 86400, 1)
        items[0].known = True
        assert submit(store, "desk", [items[0]]) and progress(store)["known"] == 11
        stale = batch()[0]
        review_vocab_word(store, int(stale.ticket[:8], 16), True)
        assert submit(store, "desk", [stale]) and progress(store)["today"] == 12
    with patch("time.time", return_value=now + 301):
        due = batch()
        assert progress(store)["due"] == 1 and len(due) == 4
        assert due[0].ticket[:8] == items[0].ticket[:8] and due[0].ticket != items[0].ticket
        store.set_setting("vocab", {"active_deck": "other"})
        assert not submit(store, "desk", due)
        assert progress(store)["today"] == 0
        store.set_setting("vocab", {"active_deck": "demo"})
        assert not batch() and progress(store)["today"] == 16
    with patch("time.time", return_value=now + 86401):
        assert progress(store)["today"] == 0 and progress(store)["due"] == 13
    print("X4 review scheduling, rollback, replay, concurrent requests and deck switching passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        os.environ["EPAPER_DATA_DIR"] = tmp
        check(Path(tmp))
