"""Automated online SQLite + OTA metadata backup with rolling retention."""

import datetime
import os
import sqlite3
import tarfile
import tempfile
import time
from pathlib import Path
from typing import Any, Dict, List

BACKUP_PREFIX = "epaper-backup-"
BACKUP_SUFFIX = ".tar.gz"
DEFAULT_KEEP = 7


def _backup_dir(store) -> Path:
    bdir = Path(store.data_dir) / "backups"
    bdir.mkdir(parents=True, exist_ok=True)
    try:
        os.chmod(bdir, 0o700)
    except OSError:
        pass
    return bdir


def _sorted_backups(bdir: Path) -> List[Path]:
    paths = [p for p in bdir.glob(f"{BACKUP_PREFIX}*{BACKUP_SUFFIX}") if p.is_file()]
    paths.sort(key=lambda p: (p.stat().st_mtime_ns, p.name), reverse=True)
    return paths


def list_backups(store) -> List[Dict[str, Any]]:
    bdir = Path(store.data_dir) / "backups"
    if not bdir.is_dir():
        return []
    items = []
    for p in _sorted_backups(bdir):
        try:
            st = p.stat()
            items.append({
                "filename": p.name,
                "size_bytes": st.st_size,
                "mtime": int(st.st_mtime),
            })
        except OSError:
            continue
    return items


def _collect_metadata_files(data_dir: Path) -> List[Path]:
    """Select small irreplaceable metadata files (exclude multi-MB firmware .bin blobs)."""
    files: List[Path] = []
    candidates = [
        data_dir / "mijia_auth.json",
        data_dir / "ota" / "meta.json",
        data_dir / "ota" / "xteink-x4" / "latest.json",
        data_dir / "ota" / "xteink-x4" / "beta.json",
    ]
    for p in candidates:
        if p.is_file():
            files.append(p)
    for folder in (data_dir / "ota" / "versions", data_dir / "ota" / "xteink-x4" / "history"):
        if folder.is_dir():
            for p in sorted(folder.glob("*.json")):
                if p.is_file():
                    files.append(p)
    return files


def create_backup(store, keep: int = DEFAULT_KEEP) -> Dict[str, Any]:
    """Create a consistent online SQLite + OTA ledger tarball and prune old backups."""
    keep = max(1, min(int(keep), 30))
    data_dir = Path(store.data_dir)
    bdir = _backup_dir(store)

    tz = datetime.timezone(datetime.timedelta(hours=8))
    stamp = datetime.datetime.now(tz).strftime("%Y%m%d-%H%M%S-%f")
    target = bdir / f"{BACKUP_PREFIX}{stamp}{BACKUP_SUFFIX}"
    seq = 1
    while target.exists():
        target = bdir / f"{BACKUP_PREFIX}{stamp}-{seq:02d}{BACKUP_SUFFIX}"
        seq += 1

    entries: List[str] = []
    with tempfile.TemporaryDirectory(prefix="epaper-bak-") as tmpdir:
        snap_db = Path(tmpdir) / "gateway.db"
        src = sqlite3.connect(str(store.db_path), timeout=15)
        try:
            dst = sqlite3.connect(str(snap_db))
            try:
                src.backup(dst)
                check = dst.execute("PRAGMA quick_check").fetchone()
                if not check or check[0] != "ok":
                    raise RuntimeError(f"SQLite backup integrity check failed: {check}")
            finally:
                dst.close()
        finally:
            src.close()

        tmp_archive_fd, tmp_archive_name = tempfile.mkstemp(prefix=".bak-", suffix=".tmp", dir=str(bdir))
        os.close(tmp_archive_fd)
        tmp_archive = Path(tmp_archive_name)
        try:
            with tarfile.open(tmp_archive, "w:gz", compresslevel=6) as tf:
                tf.add(snap_db, arcname="gateway.db")
                entries.append("gateway.db")
                for fpath in _collect_metadata_files(data_dir):
                    rel = fpath.relative_to(data_dir).as_posix()
                    tf.add(fpath, arcname=rel)
                    entries.append(rel)
            os.chmod(tmp_archive, 0o600)
            with open(tmp_archive, "rb") as fh:
                os.fsync(fh.fileno())
            tmp_archive.replace(target)
        finally:
            tmp_archive.unlink(missing_ok=True)

    # Prune old archives beyond retention limit, always preserving the new target
    size_bytes = target.stat().st_size
    archives = _sorted_backups(bdir)
    pruned = 0
    for old in archives[keep:]:
        if old == target:
            continue
        try:
            old.unlink()
            pruned += 1
        except OSError:
            pass

    return {
        "ok": True,
        "filename": target.name,
        "size_bytes": size_bytes,
        "entries": entries,
        "retained": min(len(archives), keep),
        "pruned": pruned,
        "ts": int(time.time()),
    }
