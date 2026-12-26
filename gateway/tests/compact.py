"""Check that hidden hosts never reach the compact screen, even through alerts."""

import asyncio
import datetime
import json
import os
import tempfile
from unittest.mock import Mock, mock_open, patch


async def check_host_alerts():
    from backend.api.dashboard import _build_host_alert_banner as banner
    from backend.collectors import host_monitor

    # A second read within the same second must not reset the interval.
    with (
        patch.object(host_monitor, "_PREV_LOCAL_CPU", (10, 1000, 800, 12.5)),
        patch.object(host_monitor.time, "monotonic", side_effect=[10.01, 40]),
        patch.object(host_monitor.Path, "open", mock_open(read_data="cpu 210 0 0 890 0 0 0 0\n")) as read_stat,
    ):
        assert host_monitor._local_cpu_pct() == 12.5
        read_stat.assert_not_called()
        assert host_monitor._local_cpu_pct() == 10.0
        read_stat.assert_called_once()

    # Seven differently named "local" entries still share a single physical CPU.
    store = Mock()
    store.list_hosts.return_value = [
        dict(id=i, name=f"host{i}", ip=f"192.0.2.{i}", host_type="local", cpu_warn=85)
        for i in range(1, 8)
    ]
    service = host_monitor.HostMonitorService(store)
    with (
        patch.object(host_monitor, "_local_cpu_pct", side_effect=[1.6, 100, 0]) as sample_cpu,
        patch.object(host_monitor, "_read_local_proc_metrics", side_effect=lambda h, cpu: {"cpu_pct": cpu}),
    ):
        for expected in (1.6, 100, 0):
            hosts = await service.refresh_all()
            assert len(hosts) == 7 and all(h["cpu_pct"] == expected for h in hosts)
            assert banner(hosts) == ("host1 CPU 100%" if expected == 100 else "")
        assert sample_cpu.call_count == 3

    host = dict(id=1, name="NAS", ip="localhost", host_type="local", disk_warn=80, temp_warn=90)
    for threshold, disk, expected in [(80, 85, "NAS磁盘85%"), (80, 79, ""), (95, 92, "")]:
        metrics = dict(disk_pct=disk, temp_c=80)
        with patch.object(host_monitor, "_read_local_proc_metrics", return_value=metrics):
            sample = await host_monitor.collect_host(dict(host, disk_warn=threshold), local_cpu=0)
        assert sample["online"] and banner([sample]) == expected

    sample.update(alerts=["temp", "docker"], temp_c=72, docker_total=3, docker_ok=0)
    assert banner([sample]) == "NAS高温72°C · NAS容器0/3"
    sample["docker_ok"] = None
    assert banner([sample, sample, dict(id=2, name="PC", online=False)]) == "NAS高温72°C · PC离线"
    sample.update(alerts=["cpu"], cpu_pct=100, docker_ok=4, docker_total=4)
    assert banner([sample]) == "NAS CPU 100%"


def check_discharge_history():
    from backend.config_store import ConfigStore

    # The partial charge at sample 2 and the gap at 5 are both skipped by sampling.
    with tempfile.TemporaryDirectory() as data:
        store = ConfigStore(data)
        for battery in [91, 60, 85, 79, 78, None, 74]:
            store.add_telemetry(None, None, None, battery)
        points = store.get_telemetry_history(max_points=2)
        assert all(p["usb_powered"] is None for p in points)
        store.add_telemetry(None, None, None, 74, "book", True)
        store.add_telemetry(None, None, None, 72, "photo", False)
        # Re-open and downsample across a USB interval with no percentage rise.
        reopened = ConfigStore(data)
        tail = reopened.get_telemetry_history()[-2:]
        assert tail[0]["usb_powered"] is True and "discharge_id" not in tail[0]
        assert tail[1]["usb_powered"] is False and tail[1]["mode"] == "photo"
        assert reopened.get_telemetry_history(max_points=2)[-1]["discharge_id"] == 4
    assert [p["bat_pct"] for p in points] == [91, 74]
    assert [p["discharge_id"] for p in points] == [1, 3]


def main():
    with tempfile.TemporaryDirectory() as data:
        os.environ["EPAPER_DATA_DIR"] = data
        from backend.api.dashboard import _x4_snapshot, host_monitor, weather_svc

        asyncio.run(check_host_alerts())
        check_discharge_history()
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
