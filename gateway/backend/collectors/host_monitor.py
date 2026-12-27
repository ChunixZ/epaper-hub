"""LAN host metrics collector supporting Local (/proc), Async SSH (password/key), Ping, and mihomo."""

import asyncio
import json
import os
import re
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import asyncssh
import httpx
import psutil


# Previous network byte counters per host_id for live rate calculation
_PREV_NET: Dict[int, Tuple[float, int, int]] = {}
_PREV_LOCAL_CPU: Optional[Tuple[float, int, int, float]] = None


def _fmt_uptime(seconds: float) -> str:
    s = int(max(0, seconds))
    days, rem = divmod(s, 86400)
    hours, rem = divmod(rem, 3600)
    mins, _ = divmod(rem, 60)
    if days > 0:
        return f"{days}d {hours}h"
    if hours > 0:
        return f"{hours}h {mins}m"
    return f"{mins}m"


async def _ping_ms(ip: str) -> Optional[float]:
    target = (ip or "").strip()
    if not target or target.startswith("-"):
        return None
    proc = None
    try:
        proc = await asyncio.create_subprocess_exec(
            "ping", "-c", "1", "-W", "1", "--", target,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.DEVNULL,
        )
        out, _ = await asyncio.wait_for(proc.communicate(), timeout=2.5)
        if proc.returncode != 0:
            return None
        m = re.search(r"time[=<]([\d.]+)\s*ms", out.decode("utf-8", errors="ignore"))
        return round(float(m.group(1)), 1) if m else 0.5
    except asyncio.TimeoutError:
        if proc is not None:
            proc.kill()
            await proc.wait()
        return None
    except Exception:
        return None


async def _query_local_docker() -> Tuple[Optional[int], Optional[int]]:
    sock = "/var/run/docker.sock"
    if not os.path.exists(sock):
        return None, None
    try:
        transport = httpx.AsyncHTTPTransport(uds=sock)
        async with httpx.AsyncClient(transport=transport, timeout=3.0) as client:
            r = await client.get("http://docker/containers/json?all=true")
            if r.status_code == 200:
                items = r.json()
                total = len(items)
                running = sum(1 for c in items if c.get("State") == "running")
                return running, total
    except Exception:
        pass
    return None, None


async def _query_mihomo(url: str) -> Optional[str]:
    if not url:
        return None
    from urllib.parse import urlparse
    parsed = urlparse(url.strip())
    if parsed.scheme not in ("http", "https") or not parsed.netloc:
        return None
    try:
        base = url.strip().rstrip("/")
        async with httpx.AsyncClient(timeout=2.5) as client:
            async with client.stream("GET", f"{base}/proxies") as r:
                if r.status_code != 200:
                    return None
                raw = bytearray()
                async for chunk in r.aiter_bytes():
                    raw.extend(chunk)
                    if len(raw) > 512 * 1024:
                        return None
                proxies = json.loads(raw.decode("utf-8", errors="replace")).get("proxies", {})
                for key in ("Proxy", "PROXY", "节点选择", "GLOBAL"):
                    if key in proxies and proxies[key].get("now"):
                        node = proxies[key]["now"]
                        hist = proxies.get(node, {}).get("history", [])
                        delay = hist[-1].get("delay") if hist else None
                        return f"{node} {delay}ms" if delay else str(node)
    except Exception:
        pass
    return None


def _local_cpu_pct() -> float:
    global _PREV_LOCAL_CPU
    now = time.monotonic()
    previous = _PREV_LOCAL_CPU
    # A manual refresh or host test may immediately follow a scheduled run.
    if previous and now - previous[0] < 1:
        return previous[3]
    path = Path("/host/proc/stat")
    try:
        with (path if path.exists() else Path("/proc/stat")).open() as stats:
            parts = [int(x) for x in stats.readline().split()[1:9]]
        idle = parts[3] + parts[4]
        total = sum(parts)
    except (OSError, IndexError, ValueError):
        return round(psutil.cpu_percent(interval=0.15), 1)
    if previous and total > previous[1] and 0 <= idle - previous[2] <= total - previous[1]:
        cpu = round(100.0 * (1 - (idle - previous[2]) / (total - previous[1])), 1)
    else:
        cpu = round(psutil.cpu_percent(interval=0.15), 1)
    _PREV_LOCAL_CPU = (now, total, idle, cpu)
    return cpu


def _read_local_proc_metrics(host: Dict[str, Any], cpu_pct: float) -> Dict[str, Any]:
    proc_root = Path("/host/proc") if Path("/host/proc/stat").exists() else Path("/proc")
    therm_root = Path("/host/sys/class/thermal") if Path("/host/sys/class/thermal").exists() else Path("/sys/class/thermal")

    # Load & Uptime
    load_1m = 0.0
    try:
        load_1m = round(float((proc_root / "loadavg").read_text().split()[0]), 2)
    except Exception:
        pass
    uptime_s = 0.0
    try:
        uptime_s = float((proc_root / "uptime").read_text().split()[0])
    except Exception:
        pass

    # Temperature
    temp_c = None
    try:
        for z in sorted(therm_root.glob("thermal_zone*/temp")):
            val = int(z.read_text().strip())
            if val > 0:
                temp_c = round(val / 1000.0 if val > 200 else float(val), 1)
                break
    except Exception:
        pass

    # Memory
    mem_pct, mem_used_gb, mem_total_gb = 0.0, 0.0, 0.0
    try:
        info = {}
        for line in (proc_root / "meminfo").read_text().splitlines():
            parts = line.split()
            if len(parts) >= 2:
                info[parts[0].rstrip(":")] = int(parts[1])
        tot = info.get("MemTotal", 1)
        avail = info.get("MemAvailable", info.get("MemFree", 0))
        used = max(0, tot - avail)
        mem_total_gb = round(tot / (1024 * 1024), 2)
        mem_used_gb = round(used / (1024 * 1024), 2)
        mem_pct = round(100.0 * used / tot, 1)
    except Exception:
        vm = psutil.virtual_memory()
        mem_pct = round(vm.percent, 1)
        mem_used_gb = round(vm.used / (1024 ** 3), 2)
        mem_total_gb = round(vm.total / (1024 ** 3), 2)

    # Disk
    mount = host.get("disk_mount") or "/"
    disk_pct, disk_used_gb, disk_total_gb = 0.0, 0.0, 0.0
    try:
        du = psutil.disk_usage(mount if os.path.exists(mount) else "/")
        disk_pct = round(du.percent, 1)
        disk_used_gb = round(du.used / (1024 ** 3), 1)
        disk_total_gb = round(du.total / (1024 ** 3), 1)
    except Exception:
        pass

    # Network iface bytes (prefer PID 1 netns so Docker container sees real host NIC!)
    iface = host.get("net_iface") or "eth0"
    rx_bytes, tx_bytes = 0, 0
    try:
        net_dev_file = proc_root / "1/net/dev"
        if not net_dev_file.exists():
            net_dev_file = proc_root / "net/dev"
        for line in net_dev_file.read_text().splitlines()[2:]:
            if ":" not in line:
                continue
            name, rest = line.split(":", 1)
            name = name.strip()
            cols = rest.split()
            if name == iface or (iface == "auto" and name != "lo" and int(cols[0]) > 0):
                iface = name
                rx_bytes = int(cols[0])
                tx_bytes = int(cols[8])
                break
    except Exception:
        pass

    return {
        "cpu_pct": cpu_pct,
        "load_1m": load_1m,
        "temp_c": temp_c,
        "mem_pct": mem_pct,
        "mem_used_gb": mem_used_gb,
        "mem_total_gb": mem_total_gb,
        "disk_pct": disk_pct,
        "disk_used_gb": disk_used_gb,
        "disk_total_gb": disk_total_gb,
        "net_iface": iface,
        "rx_bytes": rx_bytes,
        "tx_bytes": tx_bytes,
        "uptime_str": _fmt_uptime(uptime_s),
    }


SSH_LINUX_PROBE = r"""
IFACE="__IFACE__"
MOUNT="__MOUNT__"
CHK_DOCKER="__DOCKER__"
read _ u1 n1 s1 i1 w1 q1 sq1 _ < /proc/stat
sleep 0.35
read _ u2 n2 s2 i2 w2 q2 sq2 _ < /proc/stat
t1=$((u1+n1+s1+i1+w1+q1+sq1)); t2=$((u2+n2+s2+i2+w2+q2+sq2))
id1=$((i1+w1)); id2=$((i2+w2))
dt=$((t2-t1)); di=$((id2-id1))
CPU=0; [ "$dt" -gt 0 ] && CPU=$(( (dt - di) * 100 / dt ))
LOAD=$(awk '{print $1}' /proc/loadavg 2>/dev/null || echo 0)
UP=$(awk '{print int($1)}' /proc/uptime 2>/dev/null || echo 0)
TEMP=""
for f in /sys/class/thermal/thermal_zone*/temp /sys/class/hwmon/hwmon*/temp1_input; do
  if [ -r "$f" ]; then
    v=$(cat "$f" 2>/dev/null)
    if [ -n "$v" ] && [ "$v" -gt 0 ] 2>/dev/null; then TEMP="$v"; break; fi
  fi
done
MEM=$(awk '/MemTotal/{t=$2}/MemAvailable/{a=$2}/MemFree/{f=$2}END{if(a==0)a=f; printf "%d %d", t-a, t}' /proc/meminfo)
DSK=$(df -k "$MOUNT" 2>/dev/null | awk 'NR==2{printf "%d %d", $3, $2}')
NET=$(awk -v i="$IFACE" -F'[: ]+' 'NR>2{gsub(/^ +/,""); if($1==i || (i=="auto" && $1!="lo" && $2+0>0)){print $1, $2, $10; exit}}' /proc/net/dev)
DOCK=""
if [ "$CHK_DOCKER" = "1" ] && command -v docker >/dev/null 2>&1; then
  if states=$(docker ps --all --format '{{.State}}' 2>/dev/null); then
    DOCK=$(printf '%s\n' "$states" | awk 'NF {total++} $1=="running" {running++} END {printf "%d/%d", running, total}')
  fi
fi
CLIENTS=""
if [ -r /tmp/dhcp.leases ]; then
  CLIENTS=$(wc -l < /tmp/dhcp.leases)
fi
echo "CPU=$CPU"
echo "LOAD=$LOAD"
echo "UP=$UP"
echo "TEMP=$TEMP"
echo "MEM=$MEM"
echo "DSK=$DSK"
echo "NET=$NET"
echo "DOCK=$DOCK"
echo "CLIENTS=$CLIENTS"
"""


async def _collect_ssh_linux(host: Dict[str, Any]) -> Dict[str, Any]:
    kwargs: Dict[str, Any] = {
        "host": host["ip"],
        "port": int(host.get("port") or 22),
        "username": host.get("username") or "root",
        "known_hosts": None,
        "connect_timeout": 5,
    }
    auth_type = host.get("auth_type", "password")
    sec = host.get("secret") or ""
    if auth_type == "key" and sec:
        kwargs["client_keys"] = [asyncssh.import_private_key(sec)]
    elif auth_type == "password":
        kwargs["password"] = sec

    cmd = (
        SSH_LINUX_PROBE
        .replace("__IFACE__", re.sub(r"[^a-zA-Z0-9._-]", "", host.get("net_iface") or "eth0"))
        .replace("__MOUNT__", re.sub(r"[^a-zA-Z0-9/._-]", "", host.get("disk_mount") or "/"))
        .replace("__DOCKER__", "1" if host.get("check_docker") else "0")
    )

    async with asyncssh.connect(**kwargs) as conn:
        res = await asyncio.wait_for(conn.run(cmd, check=False), timeout=8.0)
        kv = {}
        for line in (res.stdout or "").splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                kv[k.strip()] = v.strip()

    cpu_pct = float(kv.get("CPU") or 0)
    load_1m = round(float(kv.get("LOAD") or 0), 2)
    up_s = float(kv.get("UP") or 0)

    temp_c = None
    if kv.get("TEMP"):
        try:
            tv = int(kv["TEMP"])
            temp_c = round(tv / 1000.0 if tv > 200 else float(tv), 1)
        except Exception:
            pass

    mem_used_gb, mem_total_gb, mem_pct = 0.0, 0.0, 0.0
    if kv.get("MEM"):
        parts = kv["MEM"].split()
        if len(parts) == 2 and int(parts[1]) > 0:
            u, t = int(parts[0]), int(parts[1])
            mem_used_gb = round(u / (1024 * 1024), 2)
            mem_total_gb = round(t / (1024 * 1024), 2)
            mem_pct = round(100.0 * u / t, 1)

    disk_used_gb, disk_total_gb, disk_pct = 0.0, 0.0, 0.0
    if kv.get("DSK"):
        parts = kv["DSK"].split()
        if len(parts) == 2 and int(parts[1]) > 0:
            u, t = int(parts[0]), int(parts[1])
            disk_used_gb = round(u / (1024 * 1024), 1)
            disk_total_gb = round(t / (1024 * 1024), 1)
            disk_pct = round(100.0 * u / t, 1)

    iface = host.get("net_iface") or "eth0"
    rx_bytes, tx_bytes = 0, 0
    if kv.get("NET"):
        parts = kv["NET"].split()
        if len(parts) >= 3:
            iface, rx_bytes, tx_bytes = parts[0], int(parts[1]), int(parts[2])

    dock_ok, dock_tot = None, None
    if kv.get("DOCK") and "/" in kv["DOCK"]:
        a, b = kv["DOCK"].split("/", 1)
        dock_ok, dock_tot = int(a.strip()), int(b.strip())

    clients = int(kv["CLIENTS"]) if kv.get("CLIENTS", "").isdigit() else None

    return {
        "cpu_pct": cpu_pct,
        "load_1m": load_1m,
        "temp_c": temp_c,
        "mem_pct": mem_pct,
        "mem_used_gb": mem_used_gb,
        "mem_total_gb": mem_total_gb,
        "disk_pct": disk_pct,
        "disk_used_gb": disk_used_gb,
        "disk_total_gb": disk_total_gb,
        "net_iface": iface,
        "rx_bytes": rx_bytes,
        "tx_bytes": tx_bytes,
        "uptime_str": _fmt_uptime(up_s),
        "docker_ok": dock_ok,
        "docker_total": dock_tot,
        "clients_count": clients,
    }


async def collect_host(host: Dict[str, Any], *, local_cpu: Optional[float] = None) -> Dict[str, Any]:
    hid = int(host.get("id") or 0)
    htype = host.get("host_type", "ssh_linux")
    now = time.time()
    result: Dict[str, Any] = {
        "id": hid,
        "name": host["name"],
        "ip": host["ip"],
        "host_type": htype,
        "show_on_epd": bool(host.get("show_on_epd", True)),
        "online": False,
        "error": "",
        "ts": int(now),
        "alerts": [],
    }
    try:
        if htype == "local":
            m = _read_local_proc_metrics(host, _local_cpu_pct() if local_cpu is None else local_cpu)
            d_ok, d_tot = await _query_local_docker() if host.get("check_docker") else (None, None)
            m["docker_ok"], m["docker_total"] = d_ok, d_tot
            m["ping_ms"] = 0.2
            result.update(m)
            result["online"] = True
        elif htype == "ping":
            ping_ms = await _ping_ms(host["ip"])
            result["ping_ms"] = ping_ms
            result["online"] = ping_ms is not None
        else:
            m = await _collect_ssh_linux(host)
            m["ping_ms"] = await _ping_ms(host["ip"])
            result.update(m)
            result["online"] = True

        # Optional mihomo proxy check
        if host.get("mihomo_url"):
            result["mihomo_node"] = await _query_mihomo(host["mihomo_url"])

        # Calculate net rates from previous sample
        rx = int(result.get("rx_bytes") or 0)
        tx = int(result.get("tx_bytes") or 0)
        rx_bps, tx_bps = 0.0, 0.0
        if hid and hid in _PREV_NET:
            pt, prx, ptx = _PREV_NET[hid]
            dt = now - pt
            if dt > 0.5 and rx >= prx and tx >= ptx:
                rx_bps = (rx - prx) / dt
                tx_bps = (tx - ptx) / dt
        if hid:
            _PREV_NET[hid] = (now, rx, tx)
        result["net_rx_mbps"] = round(rx_bps / (1024 * 1024), 2)
        result["net_tx_mbps"] = round(tx_bps / (1024 * 1024), 2)
        result["net_rx_gb"] = round(rx / (1024 ** 3), 2)
        result["net_tx_gb"] = round(tx / (1024 ** 3), 2)

        # Compute alerts
        alerts = []
        if not result["online"]:
            alerts.append("offline")
        if result.get("cpu_pct") is not None and result["cpu_pct"] >= int(host.get("cpu_warn", 85)):
            alerts.append("cpu")
        if result.get("temp_c") is not None and result["temp_c"] >= int(host.get("temp_warn", 75)):
            alerts.append("temp")
        if result.get("disk_pct") is not None and result["disk_pct"] >= int(host.get("disk_warn", 90)):
            alerts.append("disk")
        if result.get("docker_total") and result.get("docker_ok") is not None and result["docker_ok"] < result["docker_total"]:
            alerts.append("docker")
        result["alerts"] = alerts
    except Exception as exc:
        result["online"] = False
        result["error"] = str(exc)[:180]
        result["alerts"] = ["offline"]
    return result


class HostMonitorService:
    def __init__(self, store, notifier=None):
        self.store = store
        self.notifier = notifier
        self.cache: List[Dict[str, Any]] = []
        self._prev_states: Dict[int, Tuple[bool, frozenset]] = {}

    def _record_history_and_events(self, results: List[Dict[str, Any]]) -> None:
        try:
            self.store.record_host_samples(results)
        except Exception as exc:
            print(f"[host_monitor] history record error: {exc}", flush=True)
        for h in results:
            hid = int(h.get("id") or 0)
            if hid <= 0:
                continue
            name = str(h.get("name") or h.get("ip") or f"Host#{hid}")
            online = bool(h.get("online"))
            alerts = frozenset(str(a) for a in (h.get("alerts") or []))
            prev = self._prev_states.get(hid)
            self._prev_states[hid] = (online, alerts)
            if prev is None:
                continue
            prev_online, prev_alerts = prev
            try:
                if prev_online and not online:
                    self.store.record_host_event(hid, name, "offline", f"{name} 离线 ({h.get('error') or '连接超时'})")
                elif not prev_online and online:
                    self.store.record_host_event(hid, name, "online", f"{name} 已恢复在线")
                elif alerts != prev_alerts:
                    new_alerts = sorted(alerts - prev_alerts - {"offline"})
                    cleared = sorted(prev_alerts - alerts - {"offline"})
                    if new_alerts:
                        self.store.record_host_event(hid, name, "alert", f"{name} 触发告警: {', '.join(new_alerts)}")
                    if cleared and not (alerts - {"offline"}):
                        self.store.record_host_event(hid, name, "recovered", f"{name} 指标恢复正常")
            except Exception as exc:
                print(f"[host_monitor] event record error: {exc}", flush=True)

    async def refresh_all(self) -> List[Dict[str, Any]]:
        hosts = self.store.list_hosts(include_secret=True)
        if not hosts:
            self.cache = []
            return []
        # All local entries use the same gateway counters, regardless of the configured IP.
        local_cpu = _local_cpu_pct() if any(h.get("host_type") == "local" for h in hosts) else None
        tasks = [collect_host(h, local_cpu=local_cpu) for h in hosts]
        self.cache = list(await asyncio.gather(*tasks))
        self._record_history_and_events(self.cache)
        if self.notifier is not None:
            try:
                await self.notifier.evaluate_hosts(self.cache)
            except Exception as exc:
                print(f"[notifier] host alert error: {exc}", flush=True)
        return self.cache

    def get_cached(self, only_epd: bool = False) -> List[Dict[str, Any]]:
        if only_epd:
            return [h for h in self.cache if h.get("show_on_epd")]
        return self.cache
