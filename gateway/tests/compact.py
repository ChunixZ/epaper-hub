"""Check that hidden hosts never reach the compact screen, even through alerts."""

import datetime
import json
import os
import tempfile
from unittest.mock import patch


def main():
    with tempfile.TemporaryDirectory() as data:
        os.environ["EPAPER_DATA_DIR"] = data
        from backend.api.dashboard import _x4_snapshot, host_monitor, weather_svc

        from backend.api.dashboard import _x4_daily
        from backend.media.daily_calendar import solar_to_lunar
        for date, expected in [
            ("2025-07-25", "闰六月初一"), ("2025-08-23", "七月初一"),
            ("2025-12-30", "冬月十一"), ("2026-02-17", "正月初一"),
            ("2026-12-12", "冬月初四"),
        ]:
            assert solar_to_lunar(datetime.date.fromisoformat(date))["lunar_text"] == "农历" + expected, date
        sample = int(datetime.datetime.fromisoformat("2026-02-17T00:00:00+08:00").timestamp())
        telemetry = {"ts": sample, "temp_c": 0, "hum_pct": 0, "secret": "private"}
        recent = _x4_daily(sample, {"ok": True, "temp_min": 0}, [], telemetry)
        assert recent["lunar"] == "农历正月初一" and recent["indoor_c"] == recent["temp_min"] == 0
        assert "secret" not in recent and "indoor_ts" not in _x4_daily(sample+7201, {}, [], telemetry)
        assert _x4_daily(sample-1, {}, [], None)["lunar"] != recent["lunar"]
        hosts = [{"name": "hidden", "show_on_epd": False, "online": False}]
        hosts += [{"name": str(i), "online": True, "cpu_pct": 0} for i in range(30)]
        hosts += [{"name": "hot", "online": True, "alerts": ["cpu"], "cpu_pct": 95}]
        hosts += [{"name": "down", "online": False}]
        with (
            patch.object(host_monitor, "get_cached", return_value=hosts),
            patch.object(weather_svc, "get_cached", return_value=None),
        ):
            snap = _x4_snapshot()
        assert len(json.dumps(snap).encode()) < 24 * 1024
        assert "hidden" not in str(snap)
        assert len(snap["hosts"]) == 24 and snap["host_total"] == 32
        assert [h["name"] for h in snap["hosts"][:3]] == ["hot", "down", "0"]
        assert snap["daily"]["online"] == 31 and snap["daily"]["attention"] == 2
        assert snap["hosts"][2]["cpu_pct"] == 0
        assert "down" in snap["alert_banner"] and "hot" in snap["alert_banner"]

        from backend.runtime import store
        store.set_setting("x4_dashboard:xteink-x4:desk", {"order": [3, 2], "hidden": [1]})
        hosts = [
            {"id": 1, "name": "private", "online": False},
            {"id": 2, "name": "second", "online": True},
            {"id": 3, "name": "first", "online": True, "disk_pct": 0, "temp_c": -3,
             "docker_ok": 0, "docker_total": 0, "secret": "forbidden"},
            {"id": 4, "name": "down", "online": False},
        ]
        with patch.object(host_monitor, "get_cached", return_value=hosts):
            custom = _x4_snapshot("desk")
            assert [h["name"] for h in custom["hosts"]] == ["down", "first", "second"]
            assert "private" not in str(custom) and "forbidden" not in str(custom)
            assert custom["daily"]["online"] == 2 and custom["daily"]["attention"] == 1
            first = custom["hosts"][1]
            assert first["disk_pct"] == 0 and first["docker_ok"] == 0 and first["temp_c"] == -3
            assert _x4_snapshot()["host_total"] == 4


if __name__ == "__main__":
    main()
