#!/usr/bin/env python3
"""Allocate global firmware versions in one checkout, independently of OTA channels."""

import argparse
import json
import os
from pathlib import Path
import re
import tempfile

LEDGER = Path(__file__).resolve().parents[1] / "firmware-versions.json"
X4 = "xteink-x4"
WAVE = "waveshare-154"
SEMVER_RE = re.compile(r"^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$")


def parse_version(text):
    m = SEMVER_RE.fullmatch(str(text or ""))
    if not m:
        raise ValueError(f"Invalid firmware version: {text!r}")
    return tuple(int(part) for part in m.groups())


def read(path=LEDGER):
    rows = json.loads(path.read_text(encoding="utf-8"))
    next_release = 4
    prev_ver = None
    for idx, row in enumerate(rows):
        ver = parse_version(row.get("version"))
        if prev_ver is not None and ver <= prev_ver:
            raise ValueError(f"Firmware versions must strictly increase at index {idx}: {row.get('version')}")
        prev_ver = ver
        model = row.get("model")
        if model not in (X4, WAVE):
            raise ValueError(f"Invalid model at index {idx}: {model!r}")
        if model == X4:
            if row.get("release") != next_release:
                raise ValueError("X4 OTA serial out of sequence")
            next_release += 1
        elif "release" in row:
            raise ValueError(f"Unexpected release serial on {model} at index {idx}")
    return rows


def current(model, release=None):
    for row in reversed(read()):
        if row["model"] == model and (release is None or row.get("release") == release):
            return row
    raise SystemExit("No allocation. Reserve a firmware version first.")


def reserve(model, path=LEDGER):
    lock = path.with_suffix(".lock")
    try:
        fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    except FileExistsError:
        raise SystemExit(f"Allocation in progress. Check {lock}")
    tmp_path = None
    try:
        rows = read(path)
        if rows:
            major, minor, patch = parse_version(rows[-1]["version"])
            next_ver = f"v{major}.{minor}.{patch + 1}"
        else:
            next_ver = "v0.9.5"
        row = {"version": next_ver, "model": model}
        if model == X4:
            row["release"] = 4 + sum(r["model"] == X4 for r in rows)
        rows.append(row)
        with tempfile.NamedTemporaryFile("w", dir=path.parent, delete=False, encoding="utf-8") as out:
            tmp_path = Path(out.name)
            out.write("[\n  " + ",\n  ".join(map(json.dumps, rows)) + "\n]\n")
        os.chmod(tmp_path, 0o644)
        tmp_path.replace(path)
        tmp_path = None
        return row
    finally:
        if tmp_path is not None:
            tmp_path.unlink(missing_ok=True)
        os.close(fd)
        lock.unlink()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("list", "reserve", "current"))
    parser.add_argument("model", nargs="?", choices=(X4, WAVE))
    args = parser.parse_args()
    if args.action == "list":
        for item in read():
            print(
                item["version"],
                item["model"],
                "r" + str(item["release"]) if "release" in item else "",
            )
    elif not args.model:
        parser.error("Specify a model")
    elif args.action == "current":
        print(current(args.model)["version"])
    else:
        print(json.dumps(reserve(args.model)))
