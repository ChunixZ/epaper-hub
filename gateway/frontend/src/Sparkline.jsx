export function estimateBatteryLife(points) {
  if (!Array.isArray(points) || !points.length) return null;
  const latest = points[points.length - 1];
  if (latest?.usb_powered === true) {
    return { charging: true, label: "USB 供电中" };
  }
  // Walk backwards across the latest contiguous non-USB discharge segment
  const seg = [];
  for (let i = points.length - 1; i >= 0; i--) {
    const p = points[i];
    if (p?.usb_powered === true || p?.bat_pct == null || !p?.ts) break;
    if (seg.length > 0 && p.bat_pct < seg[seg.length - 1].bat_pct - 3) break;
    seg.push(p);
  }
  seg.reverse();
  if (seg.length < 2) return null;
  const first = seg[0];
  const last = seg[seg.length - 1];
  const hours = (last.ts - first.ts) / 3600;
  const drop = first.bat_pct - last.bat_pct;
  if (hours < 0.75 || drop < 2) return null;
  const ratePerHour = drop / hours;
  if (ratePerHour <= 0.05) return null;
  const hoursLeft = last.bat_pct / ratePerHour;
  if (hoursLeft >= 48) {
    return { charging: false, hoursLeft, ratePerHour, label: `预计可用约 ${(hoursLeft / 24).toFixed(1)} 天` };
  }
  return { charging: false, hoursLeft, ratePerHour, label: `预计可用约 ${Math.round(hoursLeft)} 小时` };
}

export default function Sparkline({ title, points, valueKey, unit = "", color = "currentColor", decimals = 1, subtitle = "" }) {
  const valid = (points || []).filter((p) => p && p[valueKey] != null && Number.isFinite(Number(p[valueKey])));
  if (valid.length < 2) {
    return (
      <div className="stat-box" style={{ textAlign: "left" }}>
        <div className="stat-label">{title}</div>
        <div className="muted" style={{ fontSize: 12, marginTop: 4 }}>
          {valid.length === 1 ? `当前 ${Number(valid[0][valueKey]).toFixed(decimals)}${unit}（采样积累中）` : "暂无趋势数据"}
        </div>
      </div>
    );
  }

  const values = valid.map((p) => Number(p[valueKey]));
  const minVal = Math.min(...values);
  const maxVal = Math.max(...values);
  const span = maxVal - minVal || 1;
  const w = 260;
  const h = 58;
  const padX = 4;
  const padY = 6;
  const tMin = valid[0].ts || 0;
  const tMax = valid[valid.length - 1].ts || valid.length - 1;
  const tSpan = tMax - tMin || valid.length - 1;

  const coords = valid.map((p, idx) => {
    const xRatio = tMax > tMin ? ((p.ts || 0) - tMin) / tSpan : idx / (valid.length - 1);
    const x = padX + xRatio * (w - padX * 2);
    const y = h - padY - ((Number(p[valueKey]) - minVal) / span) * (h - padY * 2);
    return [Number(x.toFixed(1)), Number(y.toFixed(1))];
  });

  const linePoints = coords.map(([x, y]) => `${x},${y}`).join(" ");
  const areaPoints = `${coords[0][0]},${h - padY} ${linePoints} ${coords[coords.length - 1][0]},${h - padY}`;
  const last = coords[coords.length - 1];
  const curVal = values[values.length - 1];

  return (
    <div className="stat-box" style={{ textAlign: "left", padding: "10px 12px" }}>
      <div style={{ display: "flex", justifyContent: "space-between", alignItems: "baseline", gap: 6 }}>
        <span className="stat-label">{title}</span>
        <strong style={{ fontSize: 14 }}>
          {curVal.toFixed(decimals)}
          {unit}
        </strong>
      </div>
      <svg
        viewBox={`0 0 ${w} ${h}`}
        width="100%"
        height="58"
        role="img"
        aria-label={`${title}趋势图`}
        style={{ display: "block", marginTop: 4, overflow: "visible" }}
      >
        <polygon points={areaPoints} fill={color} fillOpacity="0.12" />
        <polyline points={linePoints} fill="none" stroke={color} strokeWidth="2" strokeLinejoin="round" strokeLinecap="round" />
        <circle cx={last[0]} cy={last[1]} r="3" fill={color} />
      </svg>
      <div className="muted" style={{ display: "flex", justifyContent: "space-between", fontSize: 11, marginTop: 2, gap: 6 }}>
        <span>
          低 {minVal.toFixed(decimals)}
          {unit} · 高 {maxVal.toFixed(decimals)}
          {unit}
        </span>
        {subtitle && <span>{subtitle}</span>}
      </div>
    </div>
  );
}
