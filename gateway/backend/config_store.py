"""Encrypted SQLite configuration & state store for ePaper Hub Gateway."""

import contextlib
import hashlib
import json
import os
import secrets as pysecrets
import sqlite3
import time
from pathlib import Path
from typing import Any, Dict, Iterator, List, Optional

from cryptography.fernet import Fernet

DATA_DIR = Path(os.environ.get("EPAPER_DATA_DIR", "/data"))
DB_PATH = DATA_DIR / "gateway.db"
KEY_PATH = DATA_DIR / ".secret.key"

DEFAULT_SETTINGS: Dict[str, Any] = {
    "weather": {
        "city": "上海",
        "lat": 31.2304,
        "lon": 121.4737,
        "timezone": "Asia/Shanghai",
    },
    "refresh": {
        "clock_interval_min": 1,
        "full_refresh_every": 30,
        "sync_interval_min": 30,
        "night_saver_enabled": True,
        "night_start_hour": 0,
        "night_end_hour": 7,
        "night_interval_min": 15,
    },
    "ai": {
        "provider": "openai",
        "model": "gpt-4o-mini",
        "deepseek_model": "deepseek-chat",
        "stt_model": "free-google",
        "tts_engine": "edge-tts",
        "tts_voice": "zh-CN-XiaoxiaoNeural",
        "openai_tts_voice": "alloy",
        "enable_tools": True,
        "system_prompt": (
            "你是运行在桌面黑白墨水屏上的语音助手。回答简洁自然、适合语音播报，控制在80字以内。"
            "当用户要求开关小米设备、查询局域网电脑状态、室内温湿度或添加生词时，优先调用对应工具执行并简短确认。"
        ),
    },
    "display": {
        "active_font": "default",
        "book_font_size": 20,
        "volume": 70,
        "lang": "zh",
        "topbar_on": True,
        "dark_mode": False,
        "rotation": 0,
        "sleep_sec": 10,
        "led_en": True,
        "photo_dither": "atkinson",
        "photo_interval_min": 60,
        "standby_photo": "",
    },
    "modes": [
        {"id": "clock", "name": "时钟天气", "enabled": True},
        {"id": "dashboard", "name": "状态监控", "enabled": True},
        {"id": "voice", "name": "语音助手", "enabled": True},
        {"id": "book", "name": "电子书", "enabled": True},
        {"id": "vocab", "name": "背单词", "enabled": True},
        {"id": "photo", "name": "电子相框", "enabled": True},
        {"id": "settings", "name": "系统设置", "enabled": True, "locked": True},
    ],
    "vocab": {
        "active_deck": "ielts",
        "daily_goal": 30,
        "pregenerate_audio": True,
    },
    "security": {
        "enforce_device_token": False,
    },
}


class ConfigStore:
    def __init__(self, data_dir: Optional[Path] = None):
        self.data_dir = Path(data_dir) if data_dir else DATA_DIR
        self.data_dir.mkdir(parents=True, exist_ok=True)
        for sub in ("books", "fonts", "photos", "vocab", "vocab/audio"):
            (self.data_dir / sub).mkdir(parents=True, exist_ok=True)
        self.db_path = self.data_dir / "gateway.db"
        self.key_path = self.data_dir / ".secret.key"
        self._fernet = self._init_fernet()
        self._last_host_sample_ts: Dict[int, int] = {}
        self._init_db()

    def _init_fernet(self) -> Fernet:
        if self.key_path.exists():
            key = self.key_path.read_bytes().strip()
        else:
            key = Fernet.generate_key()
            try:
                fd = os.open(self.key_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
                with os.fdopen(fd, "wb") as f:
                    f.write(key)
            except FileExistsError:
                key = self.key_path.read_bytes().strip()
            except OSError:
                self.key_path.write_bytes(key)
                try:
                    os.chmod(self.key_path, 0o600)
                except OSError:
                    pass
        return Fernet(key)

    def encrypt(self, text: str) -> str:
        if not text:
            return ""
        return self._fernet.encrypt(text.encode("utf-8")).decode("ascii")

    def decrypt(self, token: str) -> str:
        if not token:
            return ""
        try:
            return self._fernet.decrypt(token.encode("ascii")).decode("utf-8")
        except Exception:
            return ""

    @contextlib.contextmanager
    def _conn(self) -> Iterator[sqlite3.Connection]:
        conn = sqlite3.connect(self.db_path, timeout=15)
        conn.row_factory = sqlite3.Row
        conn.execute("PRAGMA synchronous=NORMAL;")
        conn.execute("PRAGMA temp_store=MEMORY;")
        try:
            with conn:
                yield conn
        finally:
            conn.close()

    def _init_db(self) -> None:
        with self._conn() as conn:
            conn.execute("PRAGMA journal_mode=WAL;")
            conn.executescript(
                """
                CREATE TABLE IF NOT EXISTS kv_settings (
                    k TEXT PRIMARY KEY,
                    v TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS x4_keys (
                    reader TEXT PRIMARY KEY,
                    digest TEXT,
                    pending TEXT,
                    expires INTEGER NOT NULL DEFAULT 0
                );
                CREATE TABLE IF NOT EXISTS secrets (
                    k TEXT PRIMARY KEY,
                    v_enc TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS lan_hosts (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    name TEXT NOT NULL,
                    ip TEXT NOT NULL,
                    port INTEGER DEFAULT 22,
                    host_type TEXT DEFAULT 'ssh_linux',
                    username TEXT DEFAULT 'root',
                    auth_type TEXT DEFAULT 'password',
                    secret_enc TEXT DEFAULT '',
                    net_iface TEXT DEFAULT 'eth0',
                    disk_mount TEXT DEFAULT '/',
                    check_docker INTEGER DEFAULT 0,
                    mihomo_url TEXT DEFAULT '',
                    show_on_epd INTEGER DEFAULT 1,
                    sort_order INTEGER DEFAULT 0,
                    cpu_warn INTEGER DEFAULT 85,
                    temp_warn INTEGER DEFAULT 75,
                    disk_warn INTEGER DEFAULT 90
                );
                CREATE TABLE IF NOT EXISTS mijia_prefs (
                    did TEXT PRIMARY KEY,
                    name TEXT NOT NULL,
                    model TEXT DEFAULT '',
                    show_on_epd INTEGER DEFAULT 0,
                    allow_voice_control INTEGER DEFAULT 0,
                    sort_order INTEGER DEFAULT 0
                );
                CREATE TABLE IF NOT EXISTS telemetry (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts INTEGER NOT NULL,
                    temp_c REAL,
                    hum_pct REAL,
                    bat_v REAL,
                    bat_pct INTEGER,
                    mode TEXT DEFAULT ''
                );
                CREATE TABLE IF NOT EXISTS ai_usage_log (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts INTEGER NOT NULL,
                    provider TEXT DEFAULT 'openai',
                    model TEXT DEFAULT '',
                    prompt_tokens INTEGER DEFAULT 0,
                    completion_tokens INTEGER DEFAULT 0,
                    est_cost_usd REAL DEFAULT 0.0,
                    user_text TEXT DEFAULT '',
                    assistant_text TEXT DEFAULT '',
                    tool_actions TEXT DEFAULT '[]'
                );
                CREATE TABLE IF NOT EXISTS vocab_words (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    deck TEXT NOT NULL,
                    word TEXT NOT NULL,
                    phonetic TEXT DEFAULT '',
                    meaning TEXT NOT NULL,
                    example TEXT DEFAULT '',
                    translation TEXT DEFAULT '',
                    reps INTEGER DEFAULT 0,
                    interval_days REAL DEFAULT 0.0,
                    ease_factor REAL DEFAULT 2.5,
                    next_due_ts INTEGER DEFAULT 0,
                    source TEXT DEFAULT 'builtin',
                    UNIQUE(deck, word)
                );
                CREATE TABLE IF NOT EXISTS x4_reviews (
                    ticket TEXT PRIMARY KEY,
                    word_id INTEGER NOT NULL,
                    deck TEXT NOT NULL,
                    reader TEXT NOT NULL,
                    known INTEGER NOT NULL,
                    received INTEGER NOT NULL
                );
                CREATE INDEX IF NOT EXISTS x4_reviews_deck_time ON x4_reviews(deck, received);
                CREATE INDEX IF NOT EXISTS idx_telemetry_ts ON telemetry(ts);
                CREATE INDEX IF NOT EXISTS idx_ai_usage_ts ON ai_usage_log(ts);
                CREATE INDEX IF NOT EXISTS idx_vocab_deck_due ON vocab_words(deck, next_due_ts, id);
                CREATE TABLE IF NOT EXISTS dict_entries (
                    word TEXT PRIMARY KEY,
                    phonetic TEXT DEFAULT '',
                    definition TEXT DEFAULT '',
                    translation TEXT DEFAULT '',
                    oxford INTEGER DEFAULT 0,
                    collins INTEGER DEFAULT 0,
                    tag TEXT DEFAULT ''
                );
                CREATE INDEX IF NOT EXISTS idx_dict_trans ON dict_entries(translation);
                CREATE TABLE IF NOT EXISTS device_diag_logs (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts INTEGER NOT NULL,
                    device_id TEXT DEFAULT 'esp32-s3-epaper-154',
                    fw_ver TEXT DEFAULT '',
                    rst_reason INTEGER DEFAULT 0,
                    rst_name TEXT DEFAULT '',
                    wake_cause INTEGER DEFAULT 0,
                    boot_seq INTEGER DEFAULT 0,
                    wdt_count INTEGER DEFAULT 0,
                    panic_count INTEGER DEFAULT 0,
                    crash_stage TEXT DEFAULT '',
                    last_stage TEXT DEFAULT '',
                    mode INTEGER DEFAULT 0,
                    bat_v REAL DEFAULT 0.0,
                    bat_pct INTEGER DEFAULT 0,
                    heap_free INTEGER DEFAULT 0,
                    psram_free INTEGER DEFAULT 0,
                    events_json TEXT DEFAULT '[]'
                );
                CREATE TABLE IF NOT EXISTS host_history (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts INTEGER NOT NULL,
                    host_id INTEGER NOT NULL,
                    online INTEGER NOT NULL,
                    cpu_pct REAL,
                    mem_pct REAL,
                    disk_pct REAL,
                    temp_c REAL,
                    ping_ms REAL
                );
                CREATE INDEX IF NOT EXISTS idx_host_history_hid_ts ON host_history(host_id, ts);
                CREATE TABLE IF NOT EXISTS host_events (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts INTEGER NOT NULL,
                    host_id INTEGER NOT NULL,
                    host_name TEXT NOT NULL,
                    kind TEXT NOT NULL,
                    message TEXT NOT NULL
                );
                CREATE INDEX IF NOT EXISTS idx_host_events_ts ON host_events(ts);
                """
            )
            # Existing readings predate USB reporting. NULL means unknown.
            if "usb_powered" not in {row[1] for row in conn.execute("PRAGMA table_info(telemetry)")}:
                conn.execute("ALTER TABLE telemetry ADD COLUMN usb_powered INTEGER")
            # Seed default settings
            for k, v in DEFAULT_SETTINGS.items():
                row = conn.execute("SELECT 1 FROM kv_settings WHERE k=?", (k,)).fetchone()
                if not row:
                    conn.execute("INSERT INTO kv_settings (k, v) VALUES (?, ?)", (k, json.dumps(v, ensure_ascii=False)))

            # Seed default local Raspberry Pi host if none exists
            cnt = conn.execute("SELECT COUNT(*) FROM lan_hosts").fetchone()[0]
            if cnt == 0:
                conn.execute(
                    """
                    INSERT INTO lan_hosts
                    (name, ip, port, host_type, username, auth_type, net_iface, disk_mount, check_docker, show_on_epd, sort_order)
                    VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                    """,
                    ("树莓派本机", "127.0.0.1", 22, "local", "", "none", "eth0", "/", 1, 1, 0),
                )

        # Ensure device token exists (outside the schema transaction to avoid lock)
        if not self.get_secret("device_token"):
            self.set_secret("device_token", pysecrets.token_hex(12))

    # --- Settings ---
    def get_setting(self, key: str) -> Any:
        with self._conn() as conn:
            row = conn.execute("SELECT v FROM kv_settings WHERE k=?", (key,)).fetchone()
            if row:
                return json.loads(row["v"])
            return DEFAULT_SETTINGS.get(key)

    def get_all_settings(self) -> Dict[str, Any]:
        out = dict(DEFAULT_SETTINGS)
        with self._conn() as conn:
            for row in conn.execute("SELECT k, v FROM kv_settings"):
                out[row["k"]] = json.loads(row["v"])
        return out

    def set_setting(self, key: str, value: Any) -> None:
        with self._conn() as conn:
            conn.execute(
                "INSERT INTO kv_settings (k, v) VALUES (?, ?) ON CONFLICT(k) DO UPDATE SET v=excluded.v",
                (key, json.dumps(value, ensure_ascii=False)),
            )

    # --- Secrets ---
    def set_secret(self, key: str, value: str) -> None:
        with self._conn() as conn:
            conn.execute(
                "INSERT INTO secrets (k, v_enc) VALUES (?, ?) ON CONFLICT(k) DO UPDATE SET v_enc=excluded.v_enc",
                (key, self.encrypt(value)),
            )

    def get_secret(self, key: str) -> str:
        with self._conn() as conn:
            row = conn.execute("SELECT v_enc FROM secrets WHERE k=?", (key,)).fetchone()
            return self.decrypt(row["v_enc"]) if row else ""

    def has_secret(self, key: str) -> bool:
        return bool(self.get_secret(key))

    def reader_key(self, reader: str, token: str, activate: bool = False) -> Optional[bool]:
        """None keeps the legacy policy. Empty digest blocks a revoked ID."""
        candidate = hashlib.sha256(token.encode()).hexdigest()
        with self._conn() as db:
            row = db.execute(
                "SELECT digest, pending, expires FROM x4_keys WHERE reader=?", (reader,)
            ).fetchone()
            if row is None:
                return None
            if (
                activate
                and token.startswith("x4_")
                and row["pending"]
                and row["expires"] > int(time.time())
                and pysecrets.compare_digest(row["pending"], candidate)
            ):
                db.execute(
                    """UPDATE x4_keys SET digest=pending,pending=NULL,expires=0
                       WHERE reader=? AND pending=? AND expires>?""",
                    (reader, candidate, int(time.time())),
                )
                return True
            if row["digest"] is None:
                return None
            return pysecrets.compare_digest(row["digest"], candidate)

    def has_active_x4_keys(self) -> bool:
        removed = {
            str(d.get("id", ""))[len("xteink-x4:"):]
            for d in (self.get_setting("devices") or [])
            if isinstance(d, dict) and d.get("removed") and str(d.get("id", "")).startswith("xteink-x4:")
        }
        now = int(time.time())
        with self._conn() as db:
            rows = db.execute("SELECT reader, digest, pending, expires FROM x4_keys").fetchall()
        for row in rows:
            if row["reader"] in removed:
                continue
            if (row["digest"] and row["digest"] != "") or (row["pending"] and int(row["expires"] or 0) > now):
                return True
        return False

    def verify_admin_password(self, password: str) -> bool:
        stored = self.get_secret("admin_password_hash")
        if not stored:
            return True  # No password set yet
        if ":" not in stored:
            return False
        salt, digest = stored.split(":", 1)
        if not salt or not digest:
            return False
        cand = hashlib.pbkdf2_hmac("sha256", password.encode("utf-8"), salt.encode("ascii"), 100_000).hex()
        return pysecrets.compare_digest(cand, digest)

    def set_admin_password(self, password: str) -> None:
        if not password:
            self.set_secret("admin_password_hash", "")
            return
        salt = pysecrets.token_hex(16)
        digest = hashlib.pbkdf2_hmac("sha256", password.encode("utf-8"), salt.encode("ascii"), 100_000).hex()
        self.set_secret("admin_password_hash", f"{salt}:{digest}")

    # --- LAN Hosts ---
    def list_hosts(self, include_secret: bool = False) -> List[Dict[str, Any]]:
        with self._conn() as conn:
            rows = conn.execute("SELECT * FROM lan_hosts ORDER BY sort_order ASC, id ASC").fetchall()
            out = []
            for r in rows:
                d = dict(r)
                sec = self.decrypt(d.pop("secret_enc", ""))
                d["has_secret"] = bool(sec)
                if include_secret:
                    d["secret"] = sec
                out.append(d)
            return out

    def get_host(self, host_id: int, include_secret: bool = False) -> Optional[Dict[str, Any]]:
        with self._conn() as conn:
            r = conn.execute("SELECT * FROM lan_hosts WHERE id=?", (host_id,)).fetchone()
            if not r:
                return None
            d = dict(r)
            sec = self.decrypt(d.pop("secret_enc", ""))
            d["has_secret"] = bool(sec)
            if include_secret:
                d["secret"] = sec
            return d

    def upsert_host(self, data: Dict[str, Any], host_id: Optional[int] = None) -> int:
        secret_plain = data.get("secret")
        with self._conn() as conn:
            if host_id:
                existing = conn.execute("SELECT secret_enc FROM lan_hosts WHERE id=?", (host_id,)).fetchone()
                secret_enc = self.encrypt(secret_plain) if secret_plain else (existing["secret_enc"] if existing else "")
                conn.execute(
                    """
                    UPDATE lan_hosts SET
                        name=?, ip=?, port=?, host_type=?, username=?, auth_type=?, secret_enc=?,
                        net_iface=?, disk_mount=?, check_docker=?, mihomo_url=?, show_on_epd=?,
                        sort_order=?, cpu_warn=?, temp_warn=?, disk_warn=?
                    WHERE id=?
                    """,
                    (
                        data["name"], data["ip"], int(data.get("port", 22)), data.get("host_type", "ssh_linux"),
                        data.get("username", "root"), data.get("auth_type", "password"), secret_enc,
                        data.get("net_iface", "eth0"), data.get("disk_mount", "/"),
                        int(bool(data.get("check_docker", False))), data.get("mihomo_url", ""),
                        int(bool(data.get("show_on_epd", True))), int(data.get("sort_order", 0)),
                        int(data.get("cpu_warn", 85)), int(data.get("temp_warn", 75)), int(data.get("disk_warn", 90)),
                        host_id,
                    ),
                )
                return host_id
            cur = conn.execute(
                """
                INSERT INTO lan_hosts
                (name, ip, port, host_type, username, auth_type, secret_enc, net_iface, disk_mount,
                 check_docker, mihomo_url, show_on_epd, sort_order, cpu_warn, temp_warn, disk_warn)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                (
                    data["name"], data["ip"], int(data.get("port", 22)), data.get("host_type", "ssh_linux"),
                    data.get("username", "root"), data.get("auth_type", "password"),
                    self.encrypt(secret_plain or ""),
                    data.get("net_iface", "eth0"), data.get("disk_mount", "/"),
                    int(bool(data.get("check_docker", False))), data.get("mihomo_url", ""),
                    int(bool(data.get("show_on_epd", True))), int(data.get("sort_order", 0)),
                    int(data.get("cpu_warn", 85)), int(data.get("temp_warn", 75)), int(data.get("disk_warn", 90)),
                ),
            )
            return int(cur.lastrowid)

    def delete_host(self, host_id: int) -> None:
        with self._conn() as conn:
            conn.execute("DELETE FROM lan_hosts WHERE id=?", (host_id,))

    # --- Mi Home Prefs ---
    def get_mijia_prefs(self) -> Dict[str, Dict[str, Any]]:
        with self._conn() as conn:
            return {r["did"]: dict(r) for r in conn.execute("SELECT * FROM mijia_prefs ORDER BY sort_order ASC")}

    def set_mijia_pref(self, did: str, name: str, model: str, show_on_epd: bool, allow_voice_control: bool, sort_order: int = 0) -> None:
        with self._conn() as conn:
            conn.execute(
                """
                INSERT INTO mijia_prefs (did, name, model, show_on_epd, allow_voice_control, sort_order)
                VALUES (?, ?, ?, ?, ?, ?)
                ON CONFLICT(did) DO UPDATE SET
                    name=excluded.name, model=excluded.model,
                    show_on_epd=excluded.show_on_epd,
                    allow_voice_control=excluded.allow_voice_control,
                    sort_order=excluded.sort_order
                """,
                (did, name, model, int(show_on_epd), int(allow_voice_control), sort_order),
            )

    # --- Telemetry ---
    def add_telemetry(self, temp_c: Optional[float], hum_pct: Optional[float], bat_v: Optional[float], bat_pct: Optional[int], mode: str = "",
                      usb_powered: Optional[bool] = None) -> None:
        with self._conn() as conn:
            conn.execute(
                "INSERT INTO telemetry (ts, temp_c, hum_pct, bat_v, bat_pct, mode, usb_powered) VALUES (?, ?, ?, ?, ?, ?, ?)",
                (int(time.time()), temp_c, hum_pct, bat_v, bat_pct, mode, usb_powered),
            )

    @staticmethod
    def _telemetry_point(row):
        point = dict(row)
        if point["usb_powered"] is not None:
            point["usb_powered"] = bool(point["usb_powered"])
        return point

    def get_recent_telemetry(self, hours: int = 24) -> List[Dict[str, Any]]:
        since = int(time.time()) - hours * 3600
        with self._conn() as conn:
            rows = conn.execute("SELECT * FROM telemetry WHERE ts >= ? ORDER BY ts ASC", (since,)).fetchall()
            return [self._telemetry_point(r) for r in rows]

    def get_latest_telemetry(self) -> Optional[Dict[str, Any]]:
        with self._conn() as conn:
            r = conn.execute("SELECT * FROM telemetry ORDER BY id DESC LIMIT 1").fetchone()
            return self._telemetry_point(r) if r else None

    def get_telemetry_history(self, hours: int = 24, max_points: int = 120) -> List[Dict[str, Any]]:
        since = int(time.time()) - max(1, min(720, hours)) * 3600
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT ts, temp_c, hum_pct, bat_v, bat_pct, mode, usb_powered FROM telemetry WHERE ts >= ? ORDER BY ts, id",
                (since,),
            ).fetchall()
        items = [self._telemetry_point(r) for r in rows]
        # Mark boundaries before subsampling: a short recharge may otherwise disappear
        # between two lower readings in the 7-day chart. Legacy rows still use level increases.
        segment = 0
        previous = None
        for point in items:
            level = point["bat_pct"]
            if point["usb_powered"] or level is None or not 0 <= level <= 100:
                previous = None
                continue
            if previous is None or level > previous:
                segment += 1
            point["discharge_id"] = segment
            previous = level
        if len(items) > max_points:
            step = len(items) / float(max_points)
            items = [items[int(i * step)] for i in range(max_points - 1)] + [items[-1]]
        return items

    def prune_old_telemetry(self, retain_days: int = 30) -> int:
        """Delete raw telemetry older than retain_days so gateway.db stays lean over years of uptime."""
        cutoff = int(time.time()) - max(1, retain_days) * 86400
        with self._conn() as conn:
            cur = conn.execute("DELETE FROM telemetry WHERE ts < ?", (cutoff,))
            return int(cur.rowcount or 0)

    def prune_old_ai_usage(self, retain_days: int = 90) -> int:
        """Delete AI usage records older than retain_days to cap SD-card growth."""
        cutoff = int(time.time()) - max(1, retain_days) * 86400
        with self._conn() as conn:
            cur = conn.execute("DELETE FROM ai_usage_log WHERE ts < ?", (cutoff,))
            return int(cur.rowcount or 0)

    def get_ai_usage_analytics(self, days: int = 7) -> Dict[str, Any]:
        """Return per-day and per-model usage breakdown for the last N days."""
        since = int(time.time()) - max(1, min(30, days)) * 86400
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT ts, provider, model, prompt_tokens, completion_tokens, est_cost_usd "
                "FROM ai_usage_log WHERE ts >= ? ORDER BY ts ASC",
                (since,),
            ).fetchall()
        by_day: Dict[str, Dict[str, Any]] = {}
        by_model: Dict[str, Dict[str, Any]] = {}
        for r in rows:
            day_k = time.strftime("%m-%d", time.localtime(int(r["ts"])))
            d = by_day.setdefault(day_k, {"day": day_k, "calls": 0, "tokens": 0, "usd": 0.0})
            tok = int(r["prompt_tokens"] or 0) + int(r["completion_tokens"] or 0)
            usd = float(r["est_cost_usd"] or 0.0)
            d["calls"] += 1
            d["tokens"] += tok
            d["usd"] = round(d["usd"] + usd, 4)

            mk = str(r["model"] or "unknown")
            m = by_model.setdefault(mk, {"model": mk, "provider": str(r["provider"] or ""), "calls": 0, "tokens": 0, "usd": 0.0})
            m["calls"] += 1
            m["tokens"] += tok
            m["usd"] = round(m["usd"] + usd, 4)
        return {
            "days": days,
            "daily": list(by_day.values()),
            "models": sorted(by_model.values(), key=lambda x: x["calls"], reverse=True),
        }

    def get_voice_history(self, limit: int = 20) -> List[Dict[str, Any]]:
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT id, ts, provider, model, user_text, assistant_text, tool_actions "
                "FROM ai_usage_log WHERE user_text != '' OR assistant_text != '' "
                "ORDER BY id DESC LIMIT ?",
                (max(1, min(50, limit)),),
            ).fetchall()
        out = []
        for r in rows:
            d = dict(r)
            try:
                d["tool_actions"] = json.loads(d.get("tool_actions") or "[]")
            except Exception:
                d["tool_actions"] = []
            out.append(d)
        return out

    # --- AI Usage ---
    def log_ai_usage(
        self,
        provider: str,
        model: str,
        prompt_tokens: int,
        completion_tokens: int,
        est_cost_usd: float,
        user_text: str = "",
        assistant_text: str = "",
        tool_actions: Optional[List[str]] = None,
    ) -> None:
        with self._conn() as conn:
            conn.execute(
                """
                INSERT INTO ai_usage_log
                (ts, provider, model, prompt_tokens, completion_tokens, est_cost_usd, user_text, assistant_text, tool_actions)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                (
                    int(time.time()), provider, model, prompt_tokens, completion_tokens, est_cost_usd,
                    user_text, assistant_text, json.dumps(tool_actions or [], ensure_ascii=False),
                ),
            )

    def get_ai_usage_summary(self) -> Dict[str, Any]:
        now = time.localtime()
        day_start = int(time.mktime((now.tm_year, now.tm_mon, now.tm_mday, 0, 0, 0, 0, 0, -1)))
        month_start = int(time.mktime((now.tm_year, now.tm_mon, 1, 0, 0, 0, 0, 0, -1)))
        with self._conn() as conn:
            d = conn.execute(
                "SELECT COUNT(*) c, COALESCE(SUM(prompt_tokens+completion_tokens),0) t, COALESCE(SUM(est_cost_usd),0) u FROM ai_usage_log WHERE ts >= ?",
                (day_start,),
            ).fetchone()
            m = conn.execute(
                "SELECT COUNT(*) c, COALESCE(SUM(prompt_tokens+completion_tokens),0) t, COALESCE(SUM(est_cost_usd),0) u FROM ai_usage_log WHERE ts >= ?",
                (month_start,),
            ).fetchone()
            recent = [
                dict(r)
                for r in conn.execute("SELECT * FROM ai_usage_log ORDER BY ts DESC LIMIT 10").fetchall()
            ]
            for item in recent:
                try:
                    item["tool_actions"] = json.loads(item["tool_actions"] or "[]")
                except Exception:
                    item["tool_actions"] = []
            return {
                "today_calls": d["c"],
                "today_tokens": d["t"],
                "today_usd": round(float(d["u"]), 4),
                "month_calls": m["c"],
                "month_tokens": m["t"],
                "month_usd": round(float(m["u"]), 4),
                "recent": recent,
            }

    # --- Device Crash & Diagnostic Blackbox ---
    def add_diag_log(self, payload: Dict[str, Any], device_id: str = "esp32-s3-epaper-154") -> int:
        events = payload.get("events") or []
        if not isinstance(events, list):
            events = []
        with self._conn() as conn:
            cur = conn.execute(
                """
                INSERT INTO device_diag_logs (
                    ts, device_id, fw_ver, rst_reason, rst_name, wake_cause, boot_seq,
                    wdt_count, panic_count, crash_stage, last_stage, mode,
                    bat_v, bat_pct, heap_free, psram_free, events_json
                ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                (
                    int(time.time()),
                    str(device_id or "esp32-s3-epaper-154")[:48],
                    str(payload.get("fw_ver", ""))[:24],
                    int(payload.get("rst_reason", 0) or 0),
                    str(payload.get("rst_name", ""))[:24],
                    int(payload.get("wake_cause", 0) or 0),
                    int(payload.get("boot_seq", 0) or 0),
                    int(payload.get("wdt_count", 0) or 0),
                    int(payload.get("panic_count", 0) or 0),
                    str(payload.get("crash_stage", ""))[:32],
                    str(payload.get("last_stage", ""))[:32],
                    int(payload.get("mode", 0) or 0),
                    float(payload.get("bat_v", 0.0) or 0.0),
                    int(payload.get("bat_pct", 0) or 0),
                    int(payload.get("heap_free", 0) or 0),
                    int(payload.get("psram_free", 0) or 0),
                    json.dumps(events[-24:], ensure_ascii=False),
                ),
            )
            # Keep only the latest 100 diagnostic records so SQLite stays tiny
            conn.execute(
                "DELETE FROM device_diag_logs WHERE id NOT IN (SELECT id FROM device_diag_logs ORDER BY id DESC LIMIT 100)"
            )
            return int(cur.lastrowid or 0)

    def list_diag_logs(self, limit: int = 30) -> List[Dict[str, Any]]:
        lim = max(1, min(int(limit), 100))
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT * FROM device_diag_logs ORDER BY id DESC LIMIT ?", (lim,)
            ).fetchall()
        out: List[Dict[str, Any]] = []
        for r in rows:
            d = dict(r)
            try:
                d["events"] = json.loads(d.pop("events_json", "[]") or "[]")
            except Exception:
                d["events"] = []
            out.append(d)
        return out

    def clear_diag_logs(self) -> int:
        with self._conn() as conn:
            cur = conn.execute("DELETE FROM device_diag_logs")
            return int(cur.rowcount or 0)

    # --- LAN Host History & Event Timeline ---
    def record_host_samples(self, results: List[Dict[str, Any]], min_interval_sec: int = 300) -> int:
        now = int(time.time())
        rows = []
        for h in results:
            hid = int(h.get("id") or 0)
            if hid <= 0:
                continue
            last_ts = self._last_host_sample_ts.get(hid, 0)
            if min_interval_sec > 0 and now - last_ts < min_interval_sec:
                continue
            self._last_host_sample_ts[hid] = now
            rows.append((
                int(h.get("ts") or now),
                hid,
                1 if h.get("online") else 0,
                h.get("cpu_pct"),
                h.get("mem_pct"),
                h.get("disk_pct"),
                h.get("temp_c"),
                h.get("ping_ms"),
            ))
        if not rows:
            return 0
        with self._conn() as conn:
            conn.executemany(
                """
                INSERT INTO host_history (ts, host_id, online, cpu_pct, mem_pct, disk_pct, temp_c, ping_ms)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?)
                """,
                rows,
            )
        return len(rows)

    def prune_old_host_history(self, retain_days: int = 7) -> int:
        cutoff = int(time.time()) - max(1, retain_days) * 86400
        with self._conn() as conn:
            cur = conn.execute("DELETE FROM host_history WHERE ts < ?", (cutoff,))
            return int(cur.rowcount or 0)

    def get_host_history(self, host_id: int, hours: int = 24, max_points: int = 96) -> List[Dict[str, Any]]:
        since = int(time.time()) - max(1, min(168, int(hours))) * 3600
        with self._conn() as conn:
            rows = conn.execute(
                """
                SELECT ts, online, cpu_pct, mem_pct, disk_pct, temp_c, ping_ms
                FROM host_history
                WHERE host_id = ? AND ts >= ?
                ORDER BY ts ASC, id ASC
                """,
                (int(host_id), since),
            ).fetchall()
        items = [
            {
                "ts": int(r["ts"]),
                "online": bool(r["online"]),
                "cpu_pct": r["cpu_pct"],
                "mem_pct": r["mem_pct"],
                "disk_pct": r["disk_pct"],
                "temp_c": r["temp_c"],
                "ping_ms": r["ping_ms"],
            }
            for r in rows
        ]
        if len(items) > max_points:
            step = len(items) / float(max_points)
            items = [items[int(i * step)] for i in range(max_points - 1)] + [items[-1]]
        return items

    def record_host_event(self, host_id: int, host_name: str, kind: str, message: str) -> None:
        with self._conn() as conn:
            conn.execute(
                "INSERT INTO host_events (ts, host_id, host_name, kind, message) VALUES (?, ?, ?, ?, ?)",
                (int(time.time()), int(host_id), str(host_name)[:64], str(kind)[:24], str(message)[:200]),
            )
            conn.execute(
                "DELETE FROM host_events WHERE id NOT IN (SELECT id FROM host_events ORDER BY id DESC LIMIT 200)"
            )

    def list_host_events(self, limit: int = 30) -> List[Dict[str, Any]]:
        lim = max(1, min(int(limit), 100))
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT id, ts, host_id, host_name, kind, message FROM host_events ORDER BY id DESC LIMIT ?",
                (lim,),
            ).fetchall()
        return [dict(r) for r in rows]
