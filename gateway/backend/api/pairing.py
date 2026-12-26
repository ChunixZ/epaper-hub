"""Admin-issued, single-reader SD configuration. Never persist the plaintext key."""
import hashlib
import re
import secrets
import time

from fastapi import APIRouter, Depends, HTTPException, Response

from backend.runtime import store, verify_admin

router = APIRouter(prefix="/api/admin/x4-pairing", dependencies=[Depends(verify_admin)])


def require_reader(reader):
    if not store.has_secret("admin_password_hash"):
        raise HTTPException(409, "请先设置管理员密码")
    if not re.fullmatch(r"[A-Za-z0-9_-]{1,32}", reader) or not any(
        d.get("id") == "xteink-x4:" + reader and not d.get("removed")
        for d in store.get_setting("devices") or []
    ):
        raise HTTPException(404, "请先使用独立 ID 同步看板")


@router.get("")
def status(response: Response):
    response.headers["Cache-Control"] = "no-store"
    with store._conn() as db:
        rows = db.execute("SELECT reader, (digest IS NOT NULL AND digest != '') AS bound, digest='' AS revoked, expires FROM x4_keys")
        return {"enabled": store.has_secret("admin_password_hash"), "readers": [
            {"id": row["reader"], "bound": bool(row["bound"]), "revoked": bool(row["revoked"]),
             "pending": row["expires"] > time.time()} for row in rows
        ]}


@router.post("/{reader}")
def issue(reader: str, response: Response):
    require_reader(reader)
    token = "x4_" + secrets.token_urlsafe(32)
    digest = hashlib.sha256(token.encode()).hexdigest()
    with store._conn() as db:
        db.execute("""INSERT INTO x4_keys(reader,pending,expires) VALUES(?,?,?)
                      ON CONFLICT(reader) DO UPDATE SET pending=excluded.pending, expires=excluded.expires""",
                   (reader, digest, int(time.time()) + 86400))
    response.headers["Cache-Control"] = "no-store"
    return {"device_id": reader, "device_token": token}


@router.delete("/{reader}")
def revoke(reader: str):
    require_reader(reader)
    with store._conn() as db:
        db.execute("""INSERT INTO x4_keys(reader,digest) VALUES(?,'')
                      ON CONFLICT(reader) DO UPDATE SET digest='', pending=NULL, expires=0""", (reader,))
    return {"ok": True}
