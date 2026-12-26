import { useEffect, useRef, useState } from "react";

const MODES = [
  ["1", "1 时钟"],
  ["2a", "2A AI用量"],
  ["2b", "2B 单机"],
  ["2c", "2C 米家"],
  ["2d", "2D 局域网"],
  ["3", "3 语音"],
  ["4", "4 电子书"],
  ["5", "5 单词"],
  ["6", "6 相框"],
  ["7", "7 设置"],
  ["7b", "7B 扫码"],
];

export default function EpdPreview({ overview }) {
  const [open, setOpen] = useState(false);
  const [mode, setMode] = useState("1");
  const [lang, setLang] = useState("zh");
  const [topbar, setTopbar] = useState(true);
  const [net, setNet] = useState("wifi");
  const [chg, setChg] = useState(false);
  const [dark, setDark] = useState(false);
  const [rot, setRot] = useState(0);
  const canvasRef = useRef(null);

  useEffect(() => {
    if (!open || !canvasRef.current) return;
    const c = canvasRef.current;
    const ctx = c.getContext("2d");
    ctx.fillStyle = "#fff";
    ctx.fillRect(0, 0, 200, 200);
    ctx.fillStyle = "#000";
    ctx.strokeStyle = "#000";
    ctx.lineWidth = 1;
    ctx.textBaseline = "alphabetic";
    ctx.textAlign = "left";

    const disp = overview?.settings?.display || {};
    const tel = {};
    const w = {};
    const ai = {};
    const now = new Date();
    const hhmm = `${String(now.getHours()).padStart(2, "0")}:${String(now.getMinutes()).padStart(2, "0")}`;
    const mmdd = `${String(now.getMonth() + 1).padStart(2, "0")}/${String(now.getDate()).padStart(2, "0")}`;
    const daysZh = ["周日", "周一", "周二", "周三", "周四", "周五", "周六"];
    const daysEn = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
    const L = (zh, en) => (lang === "zh" ? zh : en);
    const batPct = tel.bat_pct ?? 86;
    const batStr = `${batPct}%`;

    function drawNetIcon(x, y, state, color, bgColor) {
      const WIFI_ROWS = [0x1fc, 0x202, 0x4f9, 0x104, 0x070, 0x088, 0x020, 0x070, 0x020];
      const BLE_ROWS = [0x020, 0x030, 0x0a8, 0x070, 0x222, 0x070, 0x0a8, 0x030, 0x020];
      const rows = state === "ble" ? BLE_ROWS : WIFI_ROWS;
      ctx.save();
      ctx.fillStyle = color;
      for (let r = 0; r < 9; r++) {
        for (let col = 0; col < 11; col++) {
          if (rows[r] & (1 << (10 - col))) ctx.fillRect(x + col, y + r, 1, 1);
        }
      }
      if (state === "off") {
        for (let i = 0; i < 9; i++) {
          ctx.fillStyle = bgColor;
          ctx.fillRect(x + i + 2, y + i, 1, 1);
          ctx.fillStyle = color;
          ctx.fillRect(x + i + 1, y + i, 1, 1);
        }
      }
      ctx.restore();
    }

    function drawBatIcon(x, y, pct, color, bgColor) {
      ctx.save();
      ctx.strokeStyle = color;
      ctx.fillStyle = color;
      ctx.lineWidth = 1.4;
      ctx.strokeRect(x + 0.5, y + 0.5, 15, 8);
      ctx.fillRect(x + 16, y + 3, 2, 3);
      const fw = Math.max(1, Math.round((11 * Math.min(100, Math.max(0, pct))) / 100));
      ctx.fillRect(x + 2, y + 2, fw, 5);
      if (chg) {
        const BOLT = [0x04, 0x0c, 0x18, 0x1f, 0x06, 0x0c, 0x08];
        for (let r = 0; r < 7; r++) {
          for (let col = 0; col < 5; col++) {
            if (BOLT[r] & (1 << (4 - col))) {
              const px = x + 6 + col;
              const py = y + 1 + r;
              const inFill = px >= x + 2 && px < x + 2 + fw && py >= y + 2 && py < y + 7;
              ctx.fillStyle = inFill ? bgColor : color;
              ctx.fillRect(px, py, 1, 1);
            }
          }
        }
      }
      ctx.restore();
    }

    function drawPersistentBar() {
      if (!topbar) return 0;
      ctx.fillStyle = "#000";
      ctx.fillRect(0, 0, 200, 18);
      ctx.fillStyle = "#fff";
      ctx.textBaseline = "alphabetic";
      ctx.font = "800 11px ui-monospace, monospace";
      ctx.fillText(hhmm, 3, 13);
      ctx.font = "600 11px ui-monospace, monospace";
      ctx.fillText(mmdd, 36, 13);
      const wShort = w.ok
        ? L(`${(w.weather_text || "晴").slice(0, 2)}${Math.round(w.temp_c)}°`, `${Math.round(w.temp_c)}°C`)
        : L(`室${Math.round(tel.temp_c ?? 24)}°`, `IN ${Math.round(tel.temp_c ?? 24)}°`);
      ctx.font = '700 11px "PingFang SC", sans-serif';
      ctx.fillText(wShort, 69, 13);
      drawNetIcon(137, 4, net, "#fff", "#000");
      drawBatIcon(151, 4, batPct, "#fff", "#000");
      ctx.textAlign = "right";
      ctx.font = "800 11px ui-monospace, monospace";
      ctx.fillText(batStr, 197, 13);
      ctx.fillStyle = "#000";
      ctx.textAlign = "left";
      return 18;
    }

    function drawHeader(tag, title, right) {
      ctx.fillStyle = "#000";
      ctx.fillRect(0, 0, 200, 22);
      ctx.fillStyle = "#fff";
      ctx.textBaseline = "alphabetic";
      ctx.font = "800 12px ui-monospace, monospace";
      ctx.fillText(tag, 5, 15);
      ctx.font = '700 12px "PingFang SC", sans-serif';
      ctx.fillText(title, 34, 15);
      if (right && right.endsWith("%")) {
        drawNetIcon(135, 6, net, "#fff", "#000");
        drawBatIcon(149, 6, parseInt(right, 10) || batPct, "#fff", "#000");
      }
      ctx.textAlign = "right";
      ctx.font = "700 12px ui-monospace, monospace";
      ctx.fillText(right || "", 196, 15);
      ctx.fillStyle = "#000";
      ctx.textAlign = "left";
    }

    function drawBar(x, y, bw, bh, pct) {
      ctx.strokeStyle = "#000";
      ctx.lineWidth = 2;
      ctx.strokeRect(x + 1, y + 1, bw - 2, bh - 2);
      const fw = Math.round(((bw - 6) * Math.min(100, Math.max(0, pct || 0))) / 100);
      ctx.fillStyle = "#000";
      ctx.fillRect(x + 3, y + 3, fw, bh - 6);
    }

    function drawWeatherIcon(x, y, code) {
      ctx.save();
      ctx.fillStyle = "#000";
      ctx.strokeStyle = "#000";
      ctx.lineWidth = 1.6;
      const cloud = (cx, cy) => {
        ctx.beginPath();
        ctx.arc(cx + 7, cy + 4, 4, 0, Math.PI * 2);
        ctx.arc(cx + 12, cy + 3, 4, 0, Math.PI * 2);
        ctx.arc(cx + 15, cy + 5, 3, 0, Math.PI * 2);
        ctx.arc(cx + 4, cy + 6, 3, 0, Math.PI * 2);
        ctx.fill();
        ctx.fillRect(cx + 4, cy + 5, 12, 4);
      };
      if (code === 0) {
        ctx.beginPath();
        ctx.arc(x + 10, y + 8, 4.2, 0, Math.PI * 2);
        ctx.fill();
        [
          [10, 0, 10, 3],
          [10, 13, 10, 16],
          [2, 8, 5, 8],
          [15, 8, 18, 8],
          [5, 3, 6.5, 4.5],
          [15, 3, 13.5, 4.5],
          [5, 13, 6.5, 11.5],
          [15, 13, 13.5, 11.5],
        ].forEach(([a, b, e, f]) => {
          ctx.beginPath();
          ctx.moveTo(x + a, y + b);
          ctx.lineTo(x + e, y + f);
          ctx.stroke();
        });
      } else if (code === 1 || code === 2) {
        ctx.beginPath();
        ctx.arc(x + 6, y + 5, 3, 0, Math.PI * 2);
        ctx.fill();
        ctx.beginPath();
        ctx.moveTo(x + 6, y);
        ctx.lineTo(x + 6, y + 2);
        ctx.moveTo(x, y + 5);
        ctx.lineTo(x + 2, y + 5);
        ctx.stroke();
        cloud(x + 2, y + 6);
      } else {
        cloud(x + 1, y + 4);
      }
      ctx.restore();
    }

    if (mode === "1") {
      const clockY = topbar ? 88 : 74;
      const divY = topbar ? 104 : 92;
      if (topbar) drawHeader("1/7", `${mmdd} ${lang === "zh" ? daysZh[now.getDay()] : daysEn[now.getDay()]}`, batStr);
      ctx.font = '900 66px "Helvetica Neue", Arial, sans-serif';
      ctx.textAlign = "center";
      ctx.fillText(hhmm, 100, clockY);
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(0, divY);
      ctx.lineTo(200, divY);
      ctx.moveTo(100, divY);
      ctx.lineTo(100, 200);
      ctx.stroke();

      const py = divY + 20;
      ctx.textAlign = "center";
      ctx.font = '700 14px "PingFang SC", sans-serif';
      ctx.fillText(L("室内", "INDOOR"), 49, py);
      ctx.font = '900 28px "Helvetica Neue", Arial, sans-serif';
      ctx.fillText(`${tel.temp_c ?? 24.3}°`, 49, py + 34);
      ctx.font = '700 18px "PingFang SC", sans-serif';
      ctx.fillText(`${L("湿 ", "RH ")}${tel.hum_pct ?? 48}%`, 49, py + 62);

      const cityStr = L("待获取", "OUT");
      ctx.font = '700 13px "PingFang SC", sans-serif';
      const cw = ctx.measureText(cityStr).width;
      const gx = Math.round(150 - (20 + 4 + cw) / 2);
      drawWeatherIcon(gx, divY + 7, 2);
      ctx.textAlign = "left";
      ctx.fillText(cityStr, gx + 24, py);
      ctx.textAlign = "center";
      ctx.font = '900 28px "Helvetica Neue", Arial, sans-serif';
      ctx.fillText("--°C", 150, py + 34);
      ctx.font = '700 17px "Helvetica Neue", Arial, sans-serif';
      ctx.fillText("--~--", 150, py + 62);
      ctx.textAlign = "left";
    } else if (mode === "2a") {
      const topY = drawPersistentBar();
      const aiCfg = overview?.settings?.ai || {};
      const prov = (aiCfg.provider || "openai").toUpperCase();
      const mdl = aiCfg.provider === "deepseek" ? aiCfg.deepseek_model || "deepseek-chat" : aiCfg.model || "gpt-4o-mini";
      ctx.font = '700 12px "PingFang SC", sans-serif';
      ctx.fillText(L("2A AI 用量", "2A AI USAGE"), 6, topY + 13);
      ctx.textAlign = "right";
      ctx.fillText(prov, 195, topY + 13);
      ctx.textAlign = "left";
      ctx.fillRect(0, topY + 17, 200, 1);
      const cy = topY + 22;
      ctx.fillStyle = "#000";
      ctx.fillRect(4, cy, 192, 24);
      ctx.fillStyle = "#fff";
      ctx.font = "800 13px ui-monospace, monospace";
      ctx.fillText(mdl.slice(0, 22), 10, cy + 16);
      ctx.fillStyle = "#000";
      ctx.font = '800 15px "PingFang SC", sans-serif';
      ctx.fillText(`${L("今日", "DAY")} 0次  $0.000`, 6, cy + 48);
      ctx.font = "700 13px ui-monospace, monospace";
      ctx.fillText("TOK: 0", 6, cy + 70);
      ctx.fillRect(4, cy + 80, 192, 2);
      ctx.font = '800 15px "PingFang SC", sans-serif';
      ctx.fillText(`${L("本月", "MON")} 0次  $0.000`, 6, cy + 104);
      ctx.font = "700 13px ui-monospace, monospace";
      ctx.fillText("TOK: 0", 6, cy + 126);
    } else if (mode === "2b") {
      const h = {
        name: "树莓派",
        cpu_pct: 42,
        temp_c: 48,
        mem_pct: 61,
        disk_pct: 38,
        net_rx_mbps: 1.2,
        net_tx_mbps: 0.3,
        net_rx_gb: 18,
        net_tx_gb: 4,
        docker_ok: 4,
        docker_total: 5,
        uptime_str: "14d",
      };
      const topY = drawPersistentBar();
      ctx.font = '700 12px "PingFang SC", sans-serif';
      ctx.fillText(`2B ${h.name}`, 6, topY + 13);
      ctx.textAlign = "right";
      ctx.fillText("1/1", 195, topY + 13);
      ctx.textAlign = "left";
      ctx.fillRect(0, topY + 17, 200, 1);
      const y0 = topY + 23;
      [
        ["CPU", h.cpu_pct, `${h.cpu_pct}% ${h.temp_c}C`],
        ["MEM", h.mem_pct, `${h.mem_pct}%`],
        ["DSK", h.disk_pct, `${h.disk_pct}%`],
      ].forEach(([lbl, pct, txt], i) => {
        const y = y0 + i * 25;
        ctx.font = "800 15px ui-monospace, monospace";
        ctx.fillText(lbl, 4, y + 14);
        drawBar(44, y, 64, 17, pct);
        ctx.font = "800 13px ui-monospace, monospace";
        ctx.fillText(txt, 114, y + 14);
      });
      const ny = y0 + 74;
      ctx.fillRect(0, ny, 200, 2);
      ctx.font = "800 15px ui-monospace, monospace";
      ctx.fillText(`D:${h.net_rx_mbps}M U:${h.net_tx_mbps}M`, 4, ny + 21);
      ctx.fillText(`RX:${h.net_rx_gb}G TX:${h.net_tx_gb}G`, 4, ny + 43);
      ctx.fillStyle = "#000";
      ctx.fillRect(0, 176, 200, 24);
      ctx.fillStyle = "#fff";
      ctx.font = "700 12px ui-monospace, monospace";
      ctx.fillText(`DK ${h.docker_ok}/${h.docker_total}  UP ${h.uptime_str}`, 8, 192);
    } else if (mode === "2c") {
      const topY = drawPersistentBar();
      ctx.font = '700 12px "PingFang SC", sans-serif';
      ctx.fillText(L("2C 米家设备", "2C MI HOME"), 6, topY + 13);
      ctx.fillRect(0, topY + 17, 200, 1);
      const cy = topY + 18;
      ctx.font = '800 16px "PingFang SC", sans-serif';
      ctx.textAlign = "center";
      ctx.fillText(L("暂无米家设备", "NO MIHOME"), 100, cy + 56);
      ctx.fillText(L("请在米家页扫码勾选", "Login on Pi"), 100, cy + 84);
      ctx.textAlign = "left";
    } else if (mode === "2d") {
      const topY = drawPersistentBar();
      ctx.font = '700 12px "PingFang SC", sans-serif';
      ctx.fillText(L("2D 局域网监控", "2D LAN MONITOR"), 6, topY + 13);
      ctx.fillRect(0, topY + 17, 200, 1);
      const ay = topY + 130;
      ctx.fillStyle = "#000";
      ctx.fillRect(0, ay, 200, 2);
      ctx.font = '800 15px "PingFang SC", sans-serif';
      ctx.fillText(`${L("今日", "GPT")} ${ai.today_calls || 0}  $0.00`, 6, ay + 20);
      ctx.fillText(`${L("本月累计", "MON")}  $0.00`, 6, ay + 41);
    } else if (mode === "3") {
      let topY = drawPersistentBar();
      if (!topY) {
        drawHeader("3/7", L("语音助手", "VOICE AI"), batStr);
        topY = 22;
      } else {
        ctx.font = '700 12px "PingFang SC", sans-serif';
        ctx.fillText(L("语音助手", "VOICE AI"), 6, topY + 13);
        ctx.fillRect(0, topY + 17, 200, 1);
        topY += 18;
      }
      const cy = topY + 16;
      ctx.lineWidth = 2;
      ctx.strokeRect(10, cy, 180, 122);
      ctx.textAlign = "center";
      ctx.font = '800 15px "PingFang SC", sans-serif';
      ctx.fillText(L("短按上键开始说话", "TAP TOP TO SPEAK"), 100, cy + 30);
      ctx.fillText(L("说完停顿自动发送", "PAUSE TO AUTO SEND"), 100, cy + 58);
      ctx.fillRect(22, cy + 72, 156, 1);
      ctx.fillText(L("可问大模型控米家", "ASK AI OR MI HOME"), 100, cy + 102);
      ctx.textAlign = "left";
    } else if (mode === "4") {
      const topY = drawPersistentBar();
      const sz = disp.book_font_size || 20;
      const textY = topY + 4;
      ctx.font = `600 ${sz}px "PingFang SC", serif`;
      const sample = "请在「电子书与字体」上传 TXT / EPUB / MD / DOCX / PDF 或抓取网页文章。";
      const perLine = Math.max(7, Math.floor(190 / sz));
      for (let r = 0; r < Math.floor((196 - textY) / (sz + 4)); r++) {
        ctx.fillText(sample.slice(r * perLine, (r + 1) * perLine), 5, textY + sz - 2 + r * (sz + 4));
      }
      ctx.fillRect(0, 197, 200, 1);
      ctx.fillRect(0, 198, 72, 2);
    } else if (mode === "5") {
      const w0 = { word: "ephemeral", phonetic: "/i'fem.er.el/", meaning: "adj. 短暂的；瞬息的" };
      let topY = drawPersistentBar();
      if (!topY) {
        drawHeader("5/7", L("背单词", "VOCAB"), "1/1");
        topY = 22;
      }
      ctx.font = '900 28px "Helvetica Neue", Arial, sans-serif';
      ctx.textAlign = "center";
      ctx.fillText(w0.word, 100, topY + 38);
      ctx.font = "600 13px Arial, sans-serif";
      ctx.fillText(w0.phonetic, 100, topY + 56);
      ctx.textAlign = "left";
      ctx.fillRect(8, topY + 62, 184, 2);
      ctx.font = '800 16px "PingFang SC", sans-serif';
      ctx.fillText(w0.meaning.slice(0, 12), 8, topY + 90);
      ctx.fillStyle = "#000";
      ctx.fillRect(6, 162, 90, 32);
      ctx.fillStyle = "#fff";
      ctx.font = '800 16px "PingFang SC", sans-serif';
      ctx.textAlign = "center";
      ctx.fillText(L("认识", "KNOW"), 51, 184);
      ctx.lineWidth = 2;
      ctx.strokeRect(104, 162, 90, 32);
      ctx.fillStyle = "#000";
      ctx.fillText(L("重背", "AGAIN"), 149, 184);
      ctx.textAlign = "left";
    } else if (mode === "6") {
      let topY = drawPersistentBar();
      if (!topY) {
        drawHeader("6/7", L("电子相框", "PHOTO"), batStr);
        topY = 22;
      }
      ctx.font = '800 15px "PingFang SC", sans-serif';
      ctx.textAlign = "center";
      ctx.fillText(L("电子相框演示", "PHOTO FRAME"), 100, topY + 64);
      ctx.fillText(L("在相框页上传图片", "Upload on Pi"), 100, topY + 92);
      ctx.textAlign = "left";
    } else if (mode === "7") {
      let listY = 24;
      let rowH = 35;
      if (topbar) {
        drawPersistentBar();
        ctx.font = '700 12px "PingFang SC", sans-serif';
        ctx.fillText(L("系统设置", "SETTINGS"), 6, 30);
        ctx.textAlign = "right";
        ctx.fillText("1/5", 192, 30);
        ctx.textAlign = "left";
        ctx.fillRect(0, 34, 200, 1);
        listY = 35;
        rowH = 33;
      } else {
        drawHeader("7/7", L("系统设置", "SETTINGS"), "1/5");
      }
      const items = [
        [L("网络与同步", "Network"), ">"],
        [L("显示与字体", "Display"), ">"],
        [L("休眠与电源", "Power"), ">"],
        [L("内容与声音", "Content"), ">"],
        [L("更新与维护", "Maintenance"), ">"],
      ];
      items.forEach(([lbl, val], i) => {
        const y = listY + i * rowH;
        if (i === 0) {
          ctx.fillStyle = "#000";
          ctx.fillRect(0, y, 193, rowH - 1);
          ctx.fillStyle = "#fff";
        } else {
          ctx.fillStyle = "#000";
        }
        ctx.font = '700 15px "PingFang SC", sans-serif';
        ctx.fillText(lbl, 6, y + Math.floor(rowH / 2) + 5);
        ctx.textAlign = "right";
        ctx.font = '700 13px "PingFang SC", monospace';
        ctx.fillText(val, 186, y + Math.floor(rowH / 2) + 5);
        ctx.textAlign = "left";
        if (i > 0 && i < 4) ctx.fillRect(4, y + rowH - 1, 188, 1);
      });
      ctx.fillStyle = "#000";
      ctx.fillRect(195, listY + 1, 4, 58);
    } else if (mode === "7b") {
      drawHeader("7B", L("扫码配网", "QR SETUP"), "WiFi");
      ctx.lineWidth = 2;
      ctx.strokeRect(42, 28, 116, 116);
      ctx.fillRect(47, 33, 24, 24);
      ctx.fillRect(129, 33, 24, 24);
      ctx.fillRect(47, 115, 24, 24);
      ctx.font = "800 12px ui-monospace, monospace";
      ctx.textAlign = "center";
      ctx.fillText(window.location.origin, 100, 166);
      ctx.font = '700 12px "PingFang SC", sans-serif';
      ctx.fillText(L("长按BOOT重配网", "Long BOOT: Re-WiFi"), 100, 186);
      ctx.textAlign = "left";
    }

    if (dark && mode !== "6" && mode !== "7b") {
      const img = ctx.getImageData(0, 0, 200, 200);
      const d = img.data;
      for (let i = 0; i < d.length; i += 4) {
        d[i] = 255 - d[i];
        d[i + 1] = 255 - d[i + 1];
        d[i + 2] = 255 - d[i + 2];
      }
      ctx.putImageData(img, 0, 0);
    }
  }, [open, mode, lang, topbar, net, chg, dark, overview]);

  return (
    <details className="card" onToggle={(e) => setOpen(e.currentTarget.open)}>
      <summary>微雪 200 × 200 · 布局演示</summary>
      <p className="muted">示例数据 · 使用当前资源模拟屏幕布局，实际画面以设备为准。</p>
      <div className="epd-bezel">
        <canvas
          ref={canvasRef}
          id="epd-canvas"
          width="200"
          height="200"
          style={{ transition: "transform 0.18s", transform: `rotate(${rot * 90}deg)` }}
        />
      </div>
      <div className="pill-row">
        {MODES.map(([id, label]) => (
          <button
            key={id}
            type="button"
            className={"pill" + (mode === id ? " active" : "")}
            onClick={() => setMode(id)}
          >
            {label}
          </button>
        ))}
      </div>
      <div className="pill-row" style={{ marginTop: "8px" }}>
        <button type="button" className="pill" onClick={() => setLang(lang === "zh" ? "en" : "zh")}>
          语言: {lang === "zh" ? "中文" : "EN"}
        </button>
        <button type="button" className={"pill" + (topbar ? " active" : "")} onClick={() => setTopbar(!topbar)}>
          顶栏: {topbar ? "开" : "关"}
        </button>
        <button
          type="button"
          className={"pill" + (net !== "off" ? " active" : "")}
          onClick={() => setNet(net === "wifi" ? "ble" : net === "ble" ? "off" : "wifi")}
        >
          联网: {net === "wifi" ? "Wi-Fi" : net === "ble" ? "蓝牙 BLE" : "离线"}
        </button>
        <button type="button" className={"pill" + (chg ? " active" : "")} onClick={() => setChg(!chg)}>
          充电: {chg ? "⚡ 开" : "关"}
        </button>
        <button type="button" className={"pill" + (dark ? " active" : "")} onClick={() => setDark(!dark)}>
          外观: {dark ? "深色" : "浅色"}
        </button>
        <button type="button" className="pill" onClick={() => setRot((rot + 1) % 4)}>
          旋转: {rot * 90}°
        </button>
      </div>
    </details>
  );
}
