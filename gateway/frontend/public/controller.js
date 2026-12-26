let adminPassword = '';
function setAdminPassword(value) { adminPassword = value; }
let STATE = {
  overview: null, hosts: [], books: [], fonts: [], photos: [], vocab: [],
  previewMode: '1', pvLang: 'zh', pvTopbar: true, pvNet: 'wifi', pvChg: false, pvDark: false, pvRot: 0,
};

function escHtml(v) {
  return String(v ?? '').replace(/[&<>"']/g, c => ({
    '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;',
  }[c]));
}

function toast(msg) {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.classList.remove('hidden');
  clearTimeout(el._t);
  el._t = setTimeout(() => el.classList.add('hidden'), 3000);
}

async function api(path, opts = {}) {
  const headers = new Headers(opts.headers);
  const password = adminPassword;
  if (password && path.startsWith('/api/admin/')) headers.set('X-Admin-Password', password);
  const res = await fetch(path, { ...opts, headers });
  if (res.status === 401) window.dispatchEvent(new Event('hub-auth'));
  if (!res.ok) {
    let err = await res.text();
    try { err = JSON.parse(err).detail || err; } catch {}
    throw new Error(err || `HTTP ${res.status}`);
  }
  const ct = res.headers.get('content-type') || '';
  return ct.includes('application/json') ? res.json() : res;
}

async function reloadAll() {
  try {
    const [ov, hosts, books, fonts, photos, vocab] = await Promise.all([
      api('/api/admin/overview'),
      api('/api/admin/hosts'),
      api('/api/admin/books'),
      api('/api/admin/fonts'),
      api('/api/admin/photos'),
      api('/api/admin/vocab'),
    ]);
    STATE.overview = ov;
    STATE.hosts = hosts.hosts || [];
    STATE.books = books.books || [];
    STATE.fonts = fonts.fonts || [];
    STATE.activeFont = fonts.active || (ov.settings?.display?.active_font) || 'default';
    STATE.photos = photos.photos || [];
    STATE.standbyPhoto = photos.standby_photo || '';
    STATE.standbyPhotos = photos.standby_photos || (STATE.standbyPhoto ? [STATE.standbyPhoto] : []);
    STATE.photoIntervalMin = Number(photos.photo_interval_min || 0);
    STATE.vocab = vocab.words || [];
    STATE.vocabDecks = vocab.decks || [];
    STATE.activeDeck = vocab.config?.active_deck || 'oxford';
    STATE.dictCount = vocab.dict_count || 0;
    window.dispatchEvent(new Event('hub-ready'));
    renderOverview();
    renderHosts();
    renderMijia();
    renderAI();
    renderBooksAndFonts();
    renderVocab();
    renderPhotos();
    renderModesAndWeather();
    renderPreview(STATE.previewMode);
  } catch (e) {
    window.dispatchEvent(new Event('hub-error')); toast('加载失败: ' + e.message);
  }
}

function renderOverview() {
  const ov = STATE.overview;
  if (!ov) return;
  const tel = ov.latest_telemetry;
  const ai = ov.ai_usage || {};
  const todayUsd = ai.official_today_usd ?? ai.today_usd ?? '—';
  document.getElementById('sb-device').textContent = tel ? `电量 ${tel.bat_pct ?? '—'}% · ${tel.temp_c ?? '—'}°C` : '等待设备上报...';
  document.getElementById('sb-ai').textContent = `AI 今日: ${ai.today_calls || 0}次 / $${todayUsd}`;
}

function togglePv(key) {
  if (key === 'lang') STATE.pvLang = STATE.pvLang === 'zh' ? 'en' : 'zh';
  else if (key === 'topbar') STATE.pvTopbar = !STATE.pvTopbar;
  else if (key === 'net') STATE.pvNet = STATE.pvNet === 'wifi' ? 'ble' : (STATE.pvNet === 'ble' ? 'off' : 'wifi');
  else if (key === 'chg') STATE.pvChg = !STATE.pvChg;
  else if (key === 'dark') STATE.pvDark = !STATE.pvDark;
  else if (key === 'rot') STATE.pvRot = (STATE.pvRot + 1) % 4;
  document.getElementById('pv-lang').textContent = '语言: ' + (STATE.pvLang === 'zh' ? '中文' : 'EN');
  const tb = document.getElementById('pv-topbar');
  tb.textContent = '顶栏: ' + (STATE.pvTopbar ? '开' : '关');
  tb.classList.toggle('active', STATE.pvTopbar);
  const netEl = document.getElementById('pv-net');
  if (netEl) {
    netEl.textContent = '联网: ' + (STATE.pvNet === 'wifi' ? 'Wi-Fi' : (STATE.pvNet === 'ble' ? '蓝牙 BLE' : '离线'));
    netEl.classList.toggle('active', STATE.pvNet !== 'off');
  }
  const chgEl = document.getElementById('pv-chg');
  if (chgEl) {
    chgEl.textContent = '充电: ' + (STATE.pvChg ? '⚡ 开' : '关');
    chgEl.classList.toggle('active', STATE.pvChg);
  }
  const dk = document.getElementById('pv-dark');
  dk.textContent = '外观: ' + (STATE.pvDark ? '深色' : '浅色');
  dk.classList.toggle('active', STATE.pvDark);
  document.getElementById('pv-rot').textContent = `旋转: ${STATE.pvRot * 90}°`;
  renderPreview(STATE.previewMode);
}

function renderPreview(mode, btn) {
  STATE.previewMode = mode;
  if (btn) {
    btn.parentElement.querySelectorAll('.pill').forEach(p => p.classList.remove('active'));
    btn.classList.add('active');
  }
  const c = document.getElementById('epd-canvas');
  if (!c || !c.closest('details[open]')) return;
  c.style.transform = `rotate(${STATE.pvRot * 90}deg)`;
  const ctx = c.getContext('2d');
  ctx.fillStyle = '#fff'; ctx.fillRect(0, 0, 200, 200);
  ctx.fillStyle = '#000'; ctx.strokeStyle = '#000'; ctx.lineWidth = 1;
  ctx.textBaseline = 'alphabetic'; ctx.textAlign = 'left';

  const ov = {settings: STATE.overview?.settings};
  const tel = ov.latest_telemetry || {};
  const w = ov.weather || {};
  const ai = ov.ai_usage || {};
  const disp = (ov.settings || {}).display || {};
  const now = new Date();
  const hhmm = `${String(now.getHours()).padStart(2,'0')}:${String(now.getMinutes()).padStart(2,'0')}`;
  const mmdd = `${String(now.getMonth()+1).padStart(2,'0')}/${String(now.getDate()).padStart(2,'0')}`;
  const daysZh = ['周日','周一','周二','周三','周四','周五','周六'];
  const daysEn = ['Sun','Mon','Tue','Wed','Thu','Fri','Sat'];
  const L = (zh, en) => STATE.pvLang === 'zh' ? zh : en;
  const batPct = tel.bat_pct ?? 86;
  const batStr = `${batPct}%`;

  function drawNetIcon(x, y, state, color, bgColor) {
    const WIFI_ROWS = [0x1FC, 0x202, 0x4F9, 0x104, 0x070, 0x088, 0x020, 0x070, 0x020];
    const BLE_ROWS  = [0x020, 0x030, 0x0A8, 0x070, 0x222, 0x070, 0x0A8, 0x030, 0x020];
    const rows = state === 'ble' ? BLE_ROWS : WIFI_ROWS;
    ctx.save();
    ctx.fillStyle = color;
    for (let r = 0; r < 9; r++) {
      for (let c = 0; c < 11; c++) {
        if (rows[r] & (1 << (10 - c))) ctx.fillRect(x + c, y + r, 1, 1);
      }
    }
    if (state === 'off') {
      for (let i = 0; i < 9; i++) {
        ctx.fillStyle = bgColor; ctx.fillRect(x + i + 2, y + i, 1, 1);
        ctx.fillStyle = color;   ctx.fillRect(x + i + 1, y + i, 1, 1);
      }
    }
    ctx.restore();
  }

  function drawBatIcon(x, y, pct, color, bgColor) {
    ctx.save();
    ctx.strokeStyle = color; ctx.fillStyle = color; ctx.lineWidth = 1.4;
    ctx.strokeRect(x + 0.5, y + 0.5, 15, 8);
    ctx.fillRect(x + 16, y + 3, 2, 3);
    const fw = Math.max(1, Math.round((11 * Math.min(100, Math.max(0, pct))) / 100));
    ctx.fillRect(x + 2, y + 2, fw, 5);
    if (STATE.pvChg) {
      const BOLT = [0x04, 0x0C, 0x18, 0x1F, 0x06, 0x0C, 0x08];
      for (let r = 0; r < 7; r++) {
        for (let c = 0; c < 5; c++) {
          if (BOLT[r] & (1 << (4 - c))) {
            const px = x + 6 + c, py = y + 1 + r;
            const inFill = (px >= x + 2 && px < x + 2 + fw && py >= y + 2 && py < y + 7);
            ctx.fillStyle = inFill ? bgColor : color;
            ctx.fillRect(px, py, 1, 1);
          }
        }
      }
    }
    ctx.restore();
  }

  function drawPersistentBar() {
    if (!STATE.pvTopbar) return 0;
    ctx.fillStyle = '#000'; ctx.fillRect(0, 0, 200, 18);
    ctx.fillStyle = '#fff'; ctx.textBaseline = 'alphabetic';
    ctx.font = '800 11px ui-monospace, monospace'; ctx.fillText(hhmm, 3, 13);
    ctx.font = '600 11px ui-monospace, monospace'; ctx.fillText(mmdd, 36, 13);
    const wShort = w.ok
      ? L(`${(w.weather_text || '晴').slice(0,2)}${Math.round(w.temp_c)}°`, `${Math.round(w.temp_c)}°C`)
      : L(`室${Math.round(tel.temp_c ?? 24)}°`, `IN ${Math.round(tel.temp_c ?? 24)}°`);
    ctx.font = '700 11px "PingFang SC", sans-serif'; ctx.fillText(wShort, 69, 13);
    drawNetIcon(137, 4, STATE.pvNet, '#fff', '#000');
    drawBatIcon(151, 4, batPct, '#fff', '#000');
    ctx.textAlign = 'right'; ctx.font = '800 11px ui-monospace, monospace'; ctx.fillText(batStr, 197, 13);
    ctx.fillStyle = '#000'; ctx.textAlign = 'left';
    return 18;
  }

  function drawHeader(tag, title, right) {
    ctx.fillStyle = '#000'; ctx.fillRect(0, 0, 200, 22);
    ctx.fillStyle = '#fff'; ctx.textBaseline = 'alphabetic';
    ctx.font = '800 12px ui-monospace, monospace'; ctx.fillText(tag, 5, 15);
    ctx.font = '700 12px "PingFang SC", sans-serif'; ctx.fillText(title, 34, 15);
    if (right && right.endsWith('%')) {
      drawNetIcon(135, 6, STATE.pvNet, '#fff', '#000');
      drawBatIcon(149, 6, parseInt(right, 10) || batPct, '#fff', '#000');
    }
    ctx.textAlign = 'right'; ctx.font = '700 12px ui-monospace, monospace'; ctx.fillText(right || '', 196, 15);
    ctx.fillStyle = '#000'; ctx.textAlign = 'left';
  }

  function drawBar(x, y, bw, bh, pct) {
    ctx.strokeStyle = '#000'; ctx.lineWidth = 2; ctx.strokeRect(x + 1, y + 1, bw - 2, bh - 2);
    const fw = Math.round(((bw - 6) * Math.min(100, Math.max(0, pct || 0))) / 100);
    ctx.fillStyle = '#000'; ctx.fillRect(x + 3, y + 3, fw, bh - 6);
  }

  function applyDarkIfNeeded() {
    if (STATE.pvDark && mode !== '6' && mode !== '7b') {
      const img = ctx.getImageData(0, 0, 200, 200);
      const d = img.data;
      for (let i = 0; i < d.length; i += 4) { d[i] = 255 - d[i]; d[i+1] = 255 - d[i+1]; d[i+2] = 255 - d[i+2]; }
      ctx.putImageData(img, 0, 0);
    }
  }

  function drawWeatherIcon(x, y, code) {
    ctx.save();
    ctx.fillStyle = '#000'; ctx.strokeStyle = '#000'; ctx.lineWidth = 1.6;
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
      ctx.beginPath(); ctx.arc(x + 10, y + 8, 4.2, 0, Math.PI * 2); ctx.fill();
      [[10,0,10,3],[10,13,10,16],[2,8,5,8],[15,8,18,8],[5,3,6.5,4.5],[15,3,13.5,4.5],[5,13,6.5,11.5],[15,13,13.5,11.5]].forEach(([a,b,c,d]) => {
        ctx.beginPath(); ctx.moveTo(x+a, y+b); ctx.lineTo(x+c, y+d); ctx.stroke();
      });
    } else if (code === 1 || code === 2) {
      ctx.beginPath(); ctx.arc(x + 6, y + 5, 3, 0, Math.PI * 2); ctx.fill();
      ctx.beginPath(); ctx.moveTo(x+6,y); ctx.lineTo(x+6,y+2); ctx.moveTo(x,y+5); ctx.lineTo(x+2,y+5); ctx.stroke();
      cloud(x + 2, y + 6);
    } else if (code === 3) {
      cloud(x + 1, y + 4);
    } else if (code === 45 || code === 48) {
      ctx.fillRect(x + 1, y + 3, 15, 2); ctx.fillRect(x + 4, y + 8, 15, 2); ctx.fillRect(x + 2, y + 13, 14, 2);
    } else if (code >= 71 && code <= 86) {
      cloud(x + 1, y);
      [[5,12],[10,14],[15,12]].forEach(([sx,sy]) => { ctx.fillRect(x+sx-1, y+sy, 3, 1); ctx.fillRect(x+sx, y+sy-1, 1, 3); });
    } else if (code >= 95) {
      cloud(x + 1, y);
      ctx.fillRect(x + 10, y + 9, 3, 2); ctx.fillRect(x + 8, y + 11, 5, 2); ctx.fillRect(x + 9, y + 13, 3, 2);
    } else {
      cloud(x + 1, y);
      [5, 10, 15].forEach(rx => { ctx.beginPath(); ctx.moveTo(x+rx+1, y+11); ctx.lineTo(x+rx-1, y+15); ctx.stroke(); });
    }
    ctx.restore();
  }

  if (mode === '1') {
    const clockY = STATE.pvTopbar ? 88 : 74;
    const divY = STATE.pvTopbar ? 104 : 92;
    if (STATE.pvTopbar) drawHeader('1/7', `${mmdd} ${STATE.pvLang === 'zh' ? daysZh[now.getDay()] : daysEn[now.getDay()]}`, batStr);
    ctx.font = '900 66px "Helvetica Neue", Arial, sans-serif'; ctx.textAlign = 'center';
    ctx.fillText(hhmm, 100, clockY);
    ctx.lineWidth = 2; ctx.beginPath(); ctx.moveTo(0, divY); ctx.lineTo(200, divY); ctx.moveTo(100, divY); ctx.lineTo(100, 200); ctx.stroke();

    // Left pane (center=49): strictly centered indoor temp & humidity
    const py = divY + 20;
    ctx.textAlign = 'center';
    ctx.font = '700 14px "PingFang SC", sans-serif'; ctx.fillText(L('室内', 'INDOOR'), 49, py);
    ctx.font = '900 28px "Helvetica Neue", Arial, sans-serif'; ctx.fillText(`${tel.temp_c ?? 24.3}°`, 49, py + 34);
    ctx.font = '700 18px "PingFang SC", sans-serif'; ctx.fillText(`${L('湿 ','RH ')}${tel.hum_pct ?? 48}%`, 49, py + 62);

    // Right pane (center=150): Weather icon + City + strictly centered temp & range
    const cityStr = w.ok ? L((w.city || '上海').slice(0, 4), 'OUT') : L('待获取', 'OUT');
    ctx.font = '700 13px "PingFang SC", sans-serif';
    const cw = ctx.measureText(cityStr).width;
    const gx = Math.round(150 - (20 + 4 + cw) / 2);
    drawWeatherIcon(gx, divY + 7, w.ok ? Number(w.weather_code ?? 0) : 2);
    ctx.textAlign = 'left'; ctx.fillText(cityStr, gx + 24, py);
    ctx.textAlign = 'center';
    ctx.font = '900 28px "Helvetica Neue", Arial, sans-serif'; ctx.fillText(w.ok ? `${Math.round(w.temp_c)}°C` : '--°C', 150, py + 34);
    ctx.font = '700 17px "Helvetica Neue", Arial, sans-serif'; ctx.fillText(w.ok ? `${Math.round(w.temp_min)}~${Math.round(w.temp_max)}°` : '--~--', 150, py + 62);
    ctx.textAlign = 'left';
  } else if (mode === '2a') {
    const topY = drawPersistentBar();
    const aiCfg = (ov.settings || {}).ai || {};
    const prov = (aiCfg.provider || 'openai').toUpperCase();
    const mdl = (aiCfg.provider === 'deepseek' ? (aiCfg.deepseek_model || 'deepseek-chat') : (aiCfg.model || 'gpt-4o-mini'));
    ctx.font = '700 12px "PingFang SC", sans-serif'; ctx.fillText(L('2A AI 用量', '2A AI USAGE'), 6, topY + 13);
    ctx.textAlign = 'right'; ctx.fillText(prov, 195, topY + 13); ctx.textAlign = 'left';
    ctx.fillRect(0, topY + 17, 200, 1);
    const cy = topY + 22;
    ctx.fillStyle = '#000'; ctx.fillRect(4, cy, 192, 24);
    ctx.fillStyle = '#fff'; ctx.font = '800 13px ui-monospace, monospace';
    ctx.fillText(mdl.slice(0, 22), 10, cy + 16);
    ctx.fillStyle = '#000';
    const todayUsd = Number(ai.official_today_usd ?? ai.today_usd ?? 0).toFixed(3);
    const monUsd = Number(ai.official_month_usd ?? ai.month_usd ?? 0).toFixed(3);
    ctx.font = '800 15px "PingFang SC", sans-serif';
    ctx.fillText(`${L('今日','DAY')} ${ai.today_calls||0}次  $${todayUsd}`, 6, cy + 48);
    ctx.font = '700 13px ui-monospace, monospace';
    ctx.fillText(`TOK: ${ai.today_tokens || 0}`, 6, cy + 70);
    ctx.fillRect(4, cy + 80, 192, 2);
    ctx.font = '800 15px "PingFang SC", sans-serif';
    ctx.fillText(`${L('本月','MON')} ${ai.month_calls||0}次  $${monUsd}`, 6, cy + 104);
    ctx.font = '700 13px ui-monospace, monospace';
    ctx.fillText(`TOK: ${ai.month_tokens || 0}`, 6, cy + 126);
  } else if (mode === '2b') {
    const h = (ov.hosts || [])[0] || { name: '树莓派', cpu_pct: 42, temp_c: 48, mem_pct: 61, disk_pct: 38, net_rx_mbps: 1.2, net_tx_mbps: 0.3, net_rx_gb: 18, net_tx_gb: 4, docker_ok: 4, docker_total: 5, uptime_str: '14d' };
    const topY = drawPersistentBar();
    ctx.font = '700 12px "PingFang SC", sans-serif'; ctx.fillText(`2B ${(h.name || '').slice(0, 12)}`, 6, topY + 13);
    ctx.textAlign = 'right'; ctx.fillText(`1/${Math.max(1,(ov.hosts||[]).length)}`, 195, topY + 13); ctx.textAlign = 'left';
    ctx.fillRect(0, topY + 17, 200, 1);
    const y0 = topY + 23;
    [['CPU', h.cpu_pct, `${Math.round(h.cpu_pct||0)}% ${h.temp_c != null ? Math.round(h.temp_c)+'C' : ''}`],
     ['MEM', h.mem_pct, `${Math.round(h.mem_pct||0)}%`],
     ['DSK', h.disk_pct, `${Math.round(h.disk_pct||0)}%`]].forEach(([lbl, pct, txt], i) => {
      const y = y0 + i * 25;
      ctx.font = '800 15px ui-monospace, monospace'; ctx.fillText(lbl, 4, y + 14);
      drawBar(44, y, 64, 17, pct);
      ctx.font = '800 13px ui-monospace, monospace'; ctx.fillText(txt, 114, y + 14);
    });
    const ny = y0 + 74; ctx.fillRect(0, ny, 200, 2);
    ctx.font = '800 15px ui-monospace, monospace';
    ctx.fillText(`D:${h.net_rx_mbps||0}M U:${h.net_tx_mbps||0}M`, 4, ny + 21);
    ctx.fillText(`RX:${Math.round(h.net_rx_gb||0)}G TX:${Math.round(h.net_tx_gb||0)}G`, 4, ny + 43);
    ctx.fillStyle = '#000'; ctx.fillRect(0, 176, 200, 24);
    ctx.fillStyle = '#fff'; ctx.font = '700 12px ui-monospace, monospace';
    ctx.fillText(`DK ${h.docker_ok ?? '-'}/${h.docker_total ?? '-'}  UP ${h.uptime_str || '--'}`, 8, 192);
  } else if (mode === '2c') {
    const topY = drawPersistentBar();
    ctx.font = '700 12px "PingFang SC", sans-serif'; ctx.fillText(L('2C 米家设备', '2C MI HOME'), 6, topY + 13);
    ctx.fillRect(0, topY + 17, 200, 1);
    const cy = topY + 18;
    const devs = ((ov.mijia || {}).devices || []).filter(d => d.show_on_epd).slice(0, 3);
    if (!devs.length) {
      ctx.font = '800 16px "PingFang SC", sans-serif'; ctx.textAlign = 'center';
      ctx.fillText(L('暂无米家设备', 'NO MIHOME'), 100, cy + 56);
      ctx.fillText(L('请在米家页扫码勾选', 'Login on Pi'), 100, cy + 84);
      ctx.textAlign = 'left';
    }
    const ch = Math.floor((200 - cy) / 3);
    devs.forEach((d, i) => {
      const y = cy + i * ch;
      if (d.on) { ctx.fillStyle = '#000'; ctx.fillRect(6, y + 8, 34, 34); ctx.fillStyle = '#fff'; }
      else { ctx.lineWidth = 2; ctx.strokeRect(6, y + 8, 34, 34); ctx.fillStyle = '#000'; }
      ctx.font = '800 16px "PingFang SC", sans-serif'; ctx.fillText(d.on ? L('开','ON') : L('关','OF'), 14, y + 31);
      ctx.fillStyle = '#000'; ctx.font = '800 15px "PingFang SC", sans-serif'; ctx.fillText((d.name||'').slice(0,10), 46, y + 23);
      ctx.font = '700 13px ui-monospace, sans-serif'; ctx.fillText(d.summary || '--', 46, y + 43);
      if (i < 2) ctx.fillRect(0, y + ch - 2, 200, 2);
    });
  } else if (mode === '2d') {
    const topY = drawPersistentBar();
    ctx.font = '700 12px "PingFang SC", sans-serif'; ctx.fillText(L('2D 局域网监控', '2D LAN MONITOR'), 6, topY + 13);
    ctx.fillRect(0, topY + 17, 200, 1);
    const cy = topY + 18;
    const hosts = (ov.hosts || []).filter(h => h.show_on_epd).slice(0, 3);
    hosts.forEach((h, i) => {
      const y = cy + i * 37;
      const warn = (h.alerts || []).length > 0;
      if (warn) { ctx.fillStyle = '#000'; ctx.fillRect(0, y, 200, 36); ctx.fillStyle = '#fff'; }
      else ctx.fillStyle = '#000';
      ctx.font = '800 15px "PingFang SC", sans-serif'; ctx.fillText((h.name || 'Host').slice(0, 12), 6, y + 16);
      ctx.font = '700 12px ui-monospace, monospace';
      ctx.fillText(`${h.temp_c != null ? Math.round(h.temp_c)+'° ' : ''}CPU${Math.round(h.cpu_pct||0)}% M${Math.round(h.mem_pct||0)}%`, 6, y + 31);
      if (!warn) ctx.fillRect(0, y + 36, 200, 1);
    });
    const ay = cy + 112;
    ctx.fillStyle = '#000'; ctx.fillRect(0, ay, 200, 2);
    const todayUsd = ai.official_today_usd ?? ai.today_usd ?? 0;
    const monUsd = ai.official_month_usd ?? ai.month_usd ?? 0;
    ctx.font = '800 15px "PingFang SC", sans-serif';
    ctx.fillText(`${L('今日','GPT')} ${ai.today_calls||0}  $${Number(todayUsd).toFixed(2)}`, 6, ay + 20);
    ctx.fillText(`${L('本月累计','MON')}  $${Number(monUsd).toFixed(2)}`, 6, ay + 41);
  } else if (mode === '3') {
    let topY = drawPersistentBar();
    if (!topY) { drawHeader('3/7', L('语音助手','VOICE AI'), batStr); topY = 22; }
    else {
      ctx.font = '700 12px "PingFang SC", sans-serif'; ctx.fillText(L('语音助手','VOICE AI'), 6, topY + 13);
      ctx.fillRect(0, topY + 17, 200, 1); topY += 18;
    }
    const cy = topY + 16;
    ctx.lineWidth = 2; ctx.strokeRect(10, cy, 180, 122);
    ctx.textAlign = 'center'; ctx.font = '800 15px "PingFang SC", sans-serif';
    ctx.fillText(L('短按上键开始说话', 'TAP TOP TO SPEAK'), 100, cy + 30);
    ctx.fillText(L('说完停顿自动发送', 'PAUSE TO AUTO SEND'), 100, cy + 58);
    ctx.fillRect(22, cy + 72, 156, 1);
    ctx.fillText(L('可问大模型控米家', 'ASK AI OR MI HOME'), 100, cy + 102);
    ctx.textAlign = 'left';
  } else if (mode === '4') {
    const topY = drawPersistentBar();
    const sz = disp.book_font_size || 20;
    const textY = topY + 4;
    ctx.font = `600 ${sz}px "PingFang SC", serif`;
    const sample = STATE.books.length ? `《${STATE.books[0].title}》 汪淼觉得眼前的一切都显得那么不真实。宇宙闪烁的倒计时仍在视网膜上缓缓跳动，像一串无法抹去的幽灵数字。` : '请在「电子书 & 字体库」上传 TXT / EPUB / MD / DOCX / PDF 或抓取网页文章。';
    const perLine = Math.max(7, Math.floor(190 / sz));
    for (let r = 0; r < Math.floor((196 - textY) / (sz + 4)); r++) {
      ctx.fillText(sample.slice(r * perLine, (r + 1) * perLine), 5, textY + sz - 2 + r * (sz + 4));
    }
    ctx.fillRect(0, 197, 200, 1); ctx.fillRect(0, 198, 72, 2);
  } else if (mode === '5') {
    const w0 = STATE.vocab[0] || { word: 'ephemeral', phonetic: "/i'fem.er.el/", meaning: 'adj. 短暂的；瞬息的' };
    let topY = drawPersistentBar();
    if (!topY) { drawHeader('5/7', L('背单词','VOCAB'), `1/${Math.max(1, STATE.vocab.length)}`); topY = 22; }
    ctx.font = '900 28px "Helvetica Neue", Arial, sans-serif'; ctx.textAlign = 'center';
    ctx.fillText(w0.word, 100, topY + 38);
    ctx.font = '600 13px Arial, sans-serif'; ctx.fillText(w0.phonetic || '', 100, topY + 56);
    ctx.textAlign = 'left'; ctx.fillRect(8, topY + 62, 184, 2);
    ctx.font = '800 16px "PingFang SC", sans-serif'; ctx.fillText((w0.meaning || '').slice(0, 12), 8, topY + 90);
    ctx.fillStyle = '#000'; ctx.fillRect(6, 162, 90, 32);
    ctx.fillStyle = '#fff'; ctx.font = '800 16px "PingFang SC", sans-serif'; ctx.textAlign = 'center';
    ctx.fillText(L('认识','KNOW'), 51, 184);
    ctx.lineWidth = 2; ctx.strokeRect(104, 162, 90, 32); ctx.fillStyle = '#000'; ctx.fillText(L('重背','AGAIN'), 149, 184);
    ctx.textAlign = 'left';
  } else if (mode === '6') {
    if (STATE.photos.length) {
      const img = new Image();
      img.onload = () => {
        ctx.drawImage(img, 0, 0, 200, 200);
        ctx.fillStyle = '#000'; ctx.fillRect(114, 168, 82, 28);
        ctx.fillStyle = '#fff'; ctx.font = '800 18px ui-monospace, monospace'; ctx.textAlign = 'center';
        ctx.fillText(hhmm, 155, 188); ctx.textAlign = 'left';
      };
      img.src = `/api/admin/photos/${STATE.photos[0].preview}`;
      return;
    }
    let topY = drawPersistentBar();
    if (!topY) { drawHeader('6/7', L('电子相框','PHOTO'), batStr); topY = 22; }
    ctx.font = '800 15px "PingFang SC", sans-serif'; ctx.textAlign = 'center';
    ctx.fillText(L('暂无照片', 'NO PHOTOS'), 100, topY + 64);
    ctx.fillText(L('上传照片生成 1-bit 相框', 'Upload on Pi'), 100, topY + 92);
    ctx.textAlign = 'left';
  } else if (mode === '7') {
    let listY = 24, rowH = 35;
    if (STATE.pvTopbar) {
      drawPersistentBar();
      ctx.font = '700 12px "PingFang SC", sans-serif'; ctx.fillText(L('系统设置','SETTINGS'), 6, 30);
      ctx.textAlign = 'right'; ctx.fillText('1/5', 192, 30); ctx.textAlign = 'left';
      ctx.fillRect(0, 34, 200, 1); listY = 35; rowH = 33;
    } else {
      drawHeader('7/7', L('系统设置','SETTINGS'), '1/5');
    }
    const items = [
      [L('网络与同步','Network'), '>'], [L('显示与字体','Display'), '>'],
      [L('休眠与电源','Power'), '>'], [L('内容与声音','Content'), '>'],
      [L('更新与维护','Maintenance'), '>'],
    ];
    items.forEach(([lbl, val], i) => {
      const y = listY + i * rowH;
      if (i === 0) { ctx.fillStyle = '#000'; ctx.fillRect(0, y, 193, rowH - 1); ctx.fillStyle = '#fff'; }
      else ctx.fillStyle = '#000';
      ctx.font = '700 15px "PingFang SC", sans-serif'; ctx.fillText(lbl, 6, y + Math.floor(rowH / 2) + 5);
      ctx.textAlign = 'right'; ctx.font = '700 13px "PingFang SC", monospace'; ctx.fillText(val, 186, y + Math.floor(rowH / 2) + 5);
      ctx.textAlign = 'left';
      if (i > 0 && i < 4) ctx.fillRect(4, y + rowH - 1, 188, 1);
    });
    ctx.fillStyle = '#000'; ctx.fillRect(195, listY + 1, 4, 58);
  } else if (mode === '7b') {
    drawHeader('7B', L('扫码配网','QR SETUP'), 'WiFi');
    ctx.lineWidth = 2; ctx.strokeRect(42, 28, 116, 116);
    ctx.fillRect(47, 33, 24, 24); ctx.fillRect(129, 33, 24, 24); ctx.fillRect(47, 115, 24, 24);
    ctx.font = '800 12px ui-monospace, monospace'; ctx.textAlign = 'center';
    ctx.fillText(window.location.origin, 100, 166);
    ctx.font = '700 12px "PingFang SC", sans-serif'; ctx.fillText(L('长按BOOT重配网','Long BOOT: Re-WiFi'), 100, 186);
    ctx.textAlign = 'left';
  }
  applyDarkIfNeeded();
}

function renderHosts() {
  const wrap = document.getElementById('hosts-list');
  wrap.textContent = '';
  if (!STATE.hosts.length) {
    wrap.innerHTML = '<div class="muted">暂无监控主机</div>';
    return;
  }
  STATE.hosts.forEach(h => {
    const lv = h.live || {};
    const hasAlert = (lv.alerts || []).length > 0;
    const stats = lv.online
      ? `CPU ${lv.cpu_pct ?? '-'}% (${lv.temp_c ?? '-'}°C) · MEM ${lv.mem_pct ?? '-'}% · DSK ${lv.disk_pct ?? '-'}% · ↓${lv.net_rx_mbps ?? 0}M ↑${lv.net_tx_mbps ?? 0}M · Docker ${lv.docker_ok ?? '-'}/${lv.docker_total ?? '-'}`
      : `离线 / ${lv.error || '等待采集'}`;
    const card = document.createElement('div');
    card.className = 'row-card' + (hasAlert ? ' alert' : '');
    const info = document.createElement('div');
    info.innerHTML = `<div><strong>${escHtml(h.name)}</strong> (${escHtml(h.ip)}:${escHtml(h.port)}) <span class="muted">[${escHtml(h.host_type)} / ${escHtml(h.auth_type)}] ${h.show_on_epd ? '✓屏显' : ''}</span></div>
      <div class="muted" style="margin-top:4px;">${escHtml(stats)}</div>`;
    const btns = document.createElement('div');
    btns.className = 'btn-group';
    const editBtn = document.createElement('button');
    editBtn.className = 'btn btn-sm';
    editBtn.textContent = '编辑';
    editBtn.addEventListener('click', () => editHost(h));
    const delBtn = document.createElement('button');
    delBtn.className = 'btn btn-sm btn-danger';
    delBtn.textContent = '删除';
    delBtn.addEventListener('click', () => deleteHost(h.id));
    btns.append(editBtn, delBtn);
    card.append(info, btns);
    wrap.appendChild(card);
  });
}

function toggleSecretInput() {
  const t = document.getElementById('hf-auth').value;
  document.getElementById('hf-secret-wrap').classList.toggle('hidden', t === 'none');
}
function resetHostForm() {
  document.getElementById('host-form').reset();
  document.getElementById('hf-id').value = '';
  document.getElementById('host-form-title').textContent = '新增监控主机';
  toggleSecretInput();
}
function editHost(h) {
  document.getElementById('hf-id').value = h.id;
  document.getElementById('hf-name').value = h.name;
  document.getElementById('hf-ip').value = h.ip;
  document.getElementById('hf-port').value = h.port || 22;
  document.getElementById('hf-type').value = h.host_type || 'ssh_linux';
  document.getElementById('hf-user').value = h.username || 'root';
  document.getElementById('hf-auth').value = h.auth_type || 'password';
  document.getElementById('hf-secret').value = '';
  document.getElementById('hf-iface').value = h.net_iface || 'eth0';
  document.getElementById('hf-mount').value = h.disk_mount || '/';
  document.getElementById('hf-mihomo').value = h.mihomo_url || '';
  document.getElementById('hf-order').value = h.sort_order || 0;
  document.getElementById('hf-cpuw').value = h.cpu_warn || 85;
  document.getElementById('hf-tempw').value = h.temp_warn || 75;
  document.getElementById('hf-dskw').value = h.disk_warn || 90;
  document.getElementById('hf-docker').checked = !!h.check_docker;
  document.getElementById('hf-epd').checked = !!h.show_on_epd;
  document.getElementById('host-form-title').textContent = `编辑主机: ${h.name}`;
  toggleSecretInput();
}
function collectHostForm() {
  return {
    id: document.getElementById('hf-id').value ? Number(document.getElementById('hf-id').value) : undefined,
    name: document.getElementById('hf-name').value.trim(),
    ip: document.getElementById('hf-ip').value.trim(),
    port: Number(document.getElementById('hf-port').value || 22),
    host_type: document.getElementById('hf-type').value,
    username: document.getElementById('hf-user').value.trim(),
    auth_type: document.getElementById('hf-auth').value,
    secret: document.getElementById('hf-secret').value,
    net_iface: document.getElementById('hf-iface').value.trim(),
    disk_mount: document.getElementById('hf-mount').value.trim(),
    mihomo_url: document.getElementById('hf-mihomo').value.trim(),
    sort_order: Number(document.getElementById('hf-order').value || 0),
    cpu_warn: Number(document.getElementById('hf-cpuw').value || 85),
    temp_warn: Number(document.getElementById('hf-tempw').value || 75),
    disk_warn: Number(document.getElementById('hf-dskw').value || 90),
    check_docker: document.getElementById('hf-docker').checked,
    show_on_epd: document.getElementById('hf-epd').checked,
  };
}
async function saveHost(e) {
  e.preventDefault();
  const data = collectHostForm();
  if (data.id) await api(`/api/admin/hosts/${data.id}`, { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify(data) });
  else await api('/api/admin/hosts', { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify(data) });
  toast('主机已加密保存');
  resetHostForm();
  reloadAll();
}
async function deleteHost(id) {
  if (!confirm('确认删除此监控主机？')) return;
  await api(`/api/admin/hosts/${id}`, { method: 'DELETE' });
  toast('已删除');
  reloadAll();
}
async function testHostForm() {
  const out = document.getElementById('host-test-out');
  out.classList.remove('hidden');
  out.textContent = '正在测试连接与采集指标...';
  try {
    const res = await api('/api/admin/hosts/test', { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify(collectHostForm()) });
    out.textContent = JSON.stringify(res, null, 2);
  } catch (e) { out.textContent = '测试失败: ' + e.message; }
}
async function refreshHosts() {
  await api('/api/admin/hosts/refresh', { method: 'POST' });
  toast('已重新采集全部主机');
  reloadAll();
}

function renderMijia() {
  const m = (STATE.overview || {}).mijia || {};
  const wrap = document.getElementById('mijia-table-wrap');
  const devs = m.devices || [];
  if (!m.logged_in) {
    wrap.innerHTML = `<div class="info-box">尚未登录小米米家账号。点击右上角「扫码登录米家」，或在树莓派执行 <code>sudo docker exec -it epaper-hub python3 -m backend.collectors.mijia_collector</code> 完成扫码。</div>`;
    return;
  }
  wrap.textContent = '';
  const table = document.createElement('table');
  table.innerHTML = '<thead><tr><th>设备名</th><th>型号</th><th>状态</th><th>屏显(2C)</th><th>语音白名单</th><th>开关 / 亮度 / 色温</th></tr></thead>';
  const tbody = document.createElement('tbody');
  devs.forEach(d => {
    const tr = document.createElement('tr');
    const tdName = document.createElement('td');
    tdName.innerHTML = `<strong>${escHtml(d.name)}</strong> <span class="muted" style="font-size:11px;">${d.online ? '🟢在线' : '⚪离线'}</span>`;
    const tdModel = document.createElement('td');
    tdModel.className = 'muted';
    tdModel.innerHTML = `${escHtml(d.model || '')}${d.localip ? `<div style="font-size:11px;">IP: ${escHtml(d.localip)}</div>` : ''}`;
    const tdSum = document.createElement('td');
    tdSum.textContent = d.summary || '';

    const tdEpd = document.createElement('td');
    const cbEpd = document.createElement('input');
    cbEpd.type = 'checkbox';
    cbEpd.checked = !!d.show_on_epd;
    cbEpd.setAttribute('aria-label', `${d.name} 屏显`);
    cbEpd.addEventListener('change', () => updateMijiaPref(d.did, d.name, d.model || '', cbEpd.checked, !!d.allow_voice_control));
    tdEpd.appendChild(cbEpd);

    const tdVoice = document.createElement('td');
    const cbVoice = document.createElement('input');
    cbVoice.type = 'checkbox';
    cbVoice.checked = !!d.allow_voice_control;
    cbVoice.setAttribute('aria-label', `${d.name} 语音白名单`);
    cbVoice.addEventListener('change', () => updateMijiaPref(d.did, d.name, d.model || '', !!d.show_on_epd, cbVoice.checked));
    tdVoice.appendChild(cbVoice);

    const tdCtrl = document.createElement('td');
    const canCtrl = d.controllable !== false;
    if (!canCtrl) {
      const sp = document.createElement('span');
      sp.className = 'muted';
      sp.textContent = '不支持开关';
      tdCtrl.appendChild(sp);
    } else {
      const btn = document.createElement('button');
      btn.className = 'btn btn-sm' + (d.online && d.on ? ' btn-primary' : '');
      if (!d.online) btn.title = '设备当前离线';
      btn.textContent = !d.online ? (d.on ? '尝试关闭' : '尝试打开') : (d.on ? '关闭' : '打开');
      btn.addEventListener('click', () => controlMijia(d.did, { power: !d.on }));
      tdCtrl.appendChild(btn);
    }
    if (d.has_brightness) {
      const row = document.createElement('div');
      row.style.cssText = 'display:flex;align-items:center;gap:6px;margin-top:4px;font-size:12px;';
      const lbl = document.createElement('span'); lbl.textContent = '☀️';
      const val = document.createElement('span'); val.style.minWidth = '34px'; val.textContent = `${d.brightness ?? '--'}%`;
      const rng = document.createElement('input');
      rng.type = 'range'; rng.min = '1'; rng.max = '100'; rng.value = String(d.brightness ?? 50); rng.style.width = '92px';
      rng.addEventListener('input', () => { val.textContent = rng.value + '%'; });
      rng.addEventListener('change', () => controlMijia(d.did, { brightness: Number(rng.value) }));
      row.append(lbl, rng, val);
      tdCtrl.appendChild(row);
    }
    if (d.has_color_temp) {
      const row = document.createElement('div');
      row.style.cssText = 'display:flex;align-items:center;gap:6px;margin-top:2px;font-size:12px;';
      const lbl = document.createElement('span'); lbl.textContent = '🌡';
      const val = document.createElement('span'); val.style.minWidth = '44px'; val.textContent = `${d.color_temp ?? '--'}K`;
      const rng = document.createElement('input');
      rng.type = 'range'; rng.min = String(d.ct_min || 2700); rng.max = String(d.ct_max || 6500); rng.step = '100';
      rng.value = String(d.color_temp ?? 4000); rng.style.width = '92px';
      rng.addEventListener('input', () => { val.textContent = rng.value + 'K'; });
      rng.addEventListener('change', () => controlMijia(d.did, { color_temp: Number(rng.value) }));
      row.append(lbl, rng, val);
      tdCtrl.appendChild(row);
    }
    tr.append(tdName, tdModel, tdSum, tdEpd, tdVoice, tdCtrl);
    tbody.appendChild(tr);
  });
  table.appendChild(tbody);
  wrap.appendChild(table);
}
let _mijiaPollTimer = null;
async function startMijiaQR() {
  const box = document.getElementById('mijia-qr-box');
  box.classList.remove('hidden');
  box.innerHTML = '<div>正在向小米服务器申请登录二维码，请稍候...</div>';
  try {
    const res = await api('/api/admin/mijia/qr', { method: 'POST' });
    if (res.status === 'ok') {
      box.classList.add('hidden');
      toast(res.message || '米家已登录');
      reloadAll();
      return;
    }
    if (res.qr_data_url) {
      box.innerHTML = `<div style="display:flex;gap:16px;align-items:center;flex-wrap:wrap;">
        <img src="${res.qr_data_url}" style="width:190px;height:190px;border:1px solid #cbd5e1;border-radius:8px;background:#fff;padding:6px;" />
        <div>
          <div style="font-weight:700;font-size:15px;">请打开手机「米家 App」扫码登录</div>
          <div class="muted" style="margin-top:6px;">打开米家 App → 右上角「+」→ 扫一扫 → 手机上点击确认登录。</div>
          <div id="mijia-poll-st" style="margin-top:10px;font-weight:600;color:var(--link);">⏳ 正在等待手机确认扫码...</div>
        </div>
      </div>`;
      clearInterval(_mijiaPollTimer);
      _mijiaPollTimer = setInterval(async () => {
        try {
          const st = await api('/api/admin/mijia');
          if (st.logged_in || st.login_status === 'ok') {
            clearInterval(_mijiaPollTimer);
            box.classList.add('hidden');
            toast('米家登录成功！正在加载设备列表');
            reloadAll();
          } else if (st.login_status === 'error') {
            clearInterval(_mijiaPollTimer);
            const el = document.getElementById('mijia-poll-st');
            if (el) el.textContent = '❌ 扫码超时或失败：' + (st.last_error || '请重新点击扫码登录');
          }
        } catch {}
      }, 2000);
    } else {
      box.innerHTML = `<div>${res.message || res.error || '获取二维码失败'}</div>`;
    }
  } catch (e) {
    box.innerHTML = `<div>请求失败: ${e.message}</div>`;
  }
}
async function refreshMijia() { await api('/api/admin/mijia/refresh', { method: 'POST' }); toast('米家设备已刷新'); reloadAll(); }
async function updateMijiaPref(did, name, model, show, allow) {
  await api('/api/admin/mijia/prefs', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ did, name, model, show_on_epd: show, allow_voice_control: allow }) });
  toast('米家权限已更新');
  reloadAll();
}
async function controlMijia(did, params) {
  const body = typeof params === 'boolean' ? { did, power: params } : { did, ...params };
  const res = await api('/api/admin/mijia/control', { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify(body) });
  toast(res.ok ? '已执行控制' : ('失败: ' + res.error));
  reloadAll();
}

const DEFAULT_AI_MODELS = {
  openai: [
    ['chatgpt-4o-latest', 'chatgpt-4o-latest（ChatGPT 网页端同款对话模型）'],
    ['gpt-5-chat-latest', 'gpt-5-chat-latest（ChatGPT GPT-5 对话模型）'],
    ['gpt-4o', 'gpt-4o（旗舰全能，支持工具调用）'],
    ['gpt-4o-mini', 'gpt-4o-mini（低延迟高性价比，支持工具调用）'],
    ['gpt-5', 'gpt-5（旗舰推理与全能）'],
    ['gpt-5-mini', 'gpt-5-mini'],
    ['gpt-4.1', 'gpt-4.1'],
    ['gpt-4.1-mini', 'gpt-4.1-mini'],
  ],
  deepseek: [
    ['deepseek-chat', 'deepseek-chat（DeepSeek-V3，支持工具调用）'],
    ['deepseek-reasoner', 'deepseek-reasoner（DeepSeek-R1 深度推理）'],
  ],
};

function populateModelSelect(options, selectedModel) {
  const sel = document.getElementById('ai-model-select');
  const cust = document.getElementById('ai-model-custom');
  const values = options.map(o => Array.isArray(o) ? o[0] : o);
  let html = options.map(o => {
    const val = Array.isArray(o) ? o[0] : o;
    const lbl = Array.isArray(o) ? o[1] : o;
    return `<option value="${val}">${lbl}</option>`;
  }).join('');
  html += `<option value="__custom__">✏️ 手动输入自定义模型名...</option>`;
  sel.innerHTML = html;
  if (selectedModel && values.includes(selectedModel)) {
    sel.value = selectedModel;
    cust.classList.add('hidden');
    cust.value = '';
  } else if (selectedModel) {
    sel.value = '__custom__';
    cust.classList.remove('hidden');
    cust.value = selectedModel;
  } else if (values.length) {
    sel.value = values[0];
    cust.classList.add('hidden');
    cust.value = '';
  }
}

function onModelSelectChange() {
  const sel = document.getElementById('ai-model-select');
  const cust = document.getElementById('ai-model-custom');
  const isCustom = sel.value === '__custom__';
  cust.classList.toggle('hidden', !isCustom);
  if (isCustom) cust.focus();
}

function getSelectedAIModel() {
  const sel = document.getElementById('ai-model-select');
  if (sel.value === '__custom__') return document.getElementById('ai-model-custom').value.trim();
  return sel.value;
}

function renderAI() {
  const s = (STATE.overview?.settings || {}).ai || {};
  const sec = STATE.overview?.secrets_status || {};
  const prov = s.provider || 'openai';
  document.getElementById('ai-provider').value = prov;
  const curModel = prov === 'deepseek' ? (s.deepseek_model || 'deepseek-chat') : (s.model || 'chatgpt-4o-latest');
  const fetched = STATE.fetchedModels?.[prov];
  populateModelSelect(fetched && fetched.length ? fetched : (DEFAULT_AI_MODELS[prov] || DEFAULT_AI_MODELS.openai), curModel);
  document.getElementById('ai-stt').value = s.stt_model || 'free-google';
  document.getElementById('ai-tts').value = s.tts_engine || 'edge-tts';
  document.getElementById('ai-voice').value = s.tts_voice || 'zh-CN-XiaoxiaoNeural';
  document.getElementById('ai-base').value = sec.openai_base_url || 'https://api.openai.com/v1';
  document.getElementById('ai-ds-base').value = sec.deepseek_base_url || 'https://api.deepseek.com/v1';
  document.getElementById('ai-prompt').value = s.system_prompt || '';
  document.getElementById('ai-tools').checked = s.enable_tools !== false;
  document.getElementById('ai-key-flag').textContent = sec.has_openai_api_key ? '(已配置 ✓)' : '(未配置)';
  document.getElementById('ai-ds-key-flag').textContent = sec.has_deepseek_api_key ? '(已配置 ✓)' : '(未配置)';
  document.getElementById('ai-adm-flag').textContent = sec.has_openai_admin_key ? '(已配置 ✓)' : '(未配置)';
  const u = STATE.overview?.ai_usage || {};
  document.getElementById('ai-usage-box').innerHTML = `<strong>API 用量统计（${u.source || 'local'}）</strong>：今日 ${u.today_calls||0} 次 / ${u.today_tokens||0} tokens / $${u.official_today_usd ?? u.today_usd ?? 0}；本月 $${u.official_month_usd ?? u.month_usd ?? 0}`;
}
function onProviderChange() {
  const prov = document.getElementById('ai-provider').value;
  const s = (STATE.overview?.settings || {}).ai || {};
  const target = prov === 'deepseek' ? (s.deepseek_model || 'deepseek-chat') : (s.model || 'chatgpt-4o-latest');
  const fetched = STATE.fetchedModels?.[prov];
  populateModelSelect(fetched && fetched.length ? fetched : (DEFAULT_AI_MODELS[prov] || DEFAULT_AI_MODELS.openai), target);
  document.getElementById('ai-models-pills').innerHTML = '';
}
async function fetchAIModels() {
  const btn = document.getElementById('btn-fetch-models');
  const pills = document.getElementById('ai-models-pills');
  const prov = document.getElementById('ai-provider').value;
  const apiKey = prov === 'deepseek' ? document.getElementById('ai-ds-key').value.trim() : document.getElementById('ai-key').value.trim();
  const baseUrl = prov === 'deepseek' ? document.getElementById('ai-ds-base').value.trim() : document.getElementById('ai-base').value.trim();
  if (btn) { btn.disabled = true; btn.textContent = '拉取中...'; }
  try {
    const res = await api('/api/admin/ai/models', {
      method: 'POST', headers: {'Content-Type':'application/json'},
      body: JSON.stringify({ provider: prov, api_key: apiKey || undefined, base_url: baseUrl || undefined }),
    });
    const list = res.models || [];
    STATE.fetchedModels = STATE.fetchedModels || {};
    STATE.fetchedModels[prov] = list;
    const cur = getSelectedAIModel();
    const pick = (cur && list.includes(cur)) ? cur : (list[0] || cur);
    populateModelSelect(list, pick);
    pills.textContent = '';
    list.slice(0, 12).forEach(m => {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'pill' + (pick === m ? ' active' : '');
      b.textContent = m;
      b.addEventListener('click', () => pickAIModel(m, b));
      pills.appendChild(b);
    });
    if (list.length > 12) {
      const sp = document.createElement('span');
      sp.className = 'muted';
      sp.style.cssText = 'font-size:12px;align-self:center;';
      sp.textContent = `共 ${list.length} 个（上方下拉框可选全部）`;
      pills.appendChild(sp);
    }
    toast(`已从 ${prov.toUpperCase()} 拉取 ${list.length} 个可用模型并填入下拉框`);
  } catch (e) {
    toast('拉取模型失败: ' + e.message);
  } finally {
    if (btn) { btn.disabled = false; btn.textContent = '🔄 自动拉取模型'; }
  }
}
function pickAIModel(m, btn) {
  const sel = document.getElementById('ai-model-select');
  const cust = document.getElementById('ai-model-custom');
  if ([...sel.options].some(o => o.value === m)) {
    sel.value = m;
    cust.classList.add('hidden');
  } else {
    sel.value = '__custom__';
    cust.classList.remove('hidden');
    cust.value = m;
  }
  document.querySelectorAll('#ai-models-pills .pill').forEach(p => p.classList.toggle('active', p === btn));
}
async function saveAI(e) {
  e.preventDefault();
  const prov = document.getElementById('ai-provider').value;
  const pickedModel = getSelectedAIModel();
  const prev = (STATE.overview?.settings || {}).ai || {};
  await api('/api/admin/settings/ai', {
    method: 'PUT', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ value: {
      provider: prov,
      model: prov === 'openai' ? (pickedModel || 'chatgpt-4o-latest') : (prev.model || 'chatgpt-4o-latest'),
      deepseek_model: prov === 'deepseek' ? (pickedModel || 'deepseek-chat') : (prev.deepseek_model || 'deepseek-chat'),
      stt_model: document.getElementById('ai-stt').value,
      tts_engine: document.getElementById('ai-tts').value,
      tts_voice: document.getElementById('ai-voice').value,
      enable_tools: document.getElementById('ai-tools').checked,
      system_prompt: document.getElementById('ai-prompt').value,
    }})
  });
  await api('/api/admin/secrets', {
    method: 'PUT', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({
      openai_api_key: document.getElementById('ai-key').value || undefined,
      openai_admin_key: document.getElementById('ai-admin-key').value || undefined,
      openai_base_url: document.getElementById('ai-base').value.trim(),
      deepseek_api_key: document.getElementById('ai-ds-key').value || undefined,
      deepseek_base_url: document.getElementById('ai-ds-base').value.trim(),
    })
  });
  document.getElementById('ai-key').value = '';
  document.getElementById('ai-ds-key').value = '';
  document.getElementById('ai-admin-key').value = '';
  toast('AI 配置已加密保存');
  reloadAll();
}
async function previewTTS() {
  const res = await api('/api/admin/tts/preview', { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ text: '你好，我是你的桌面黑白墨水屏智能语音助手。' }) });
  const blob = await res.blob();
  const audio = document.getElementById('tts-audio');
  audio.src = URL.createObjectURL(blob);
  audio.classList.remove('hidden');
  audio.play();
}
async function testAI() {
  const out = document.getElementById('ai-test-out');
  out.classList.remove('hidden');
  out.textContent = '正在调用 ChatGPT...';
  try {
    const res = await api('/api/admin/ai/test', { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ text: document.getElementById('ai-test-input').value }) });
    out.textContent = JSON.stringify(res, null, 2);
    reloadAll();
  } catch (e) { out.textContent = '调用失败: ' + e.message; }
}

function renderBooksAndFonts() {
  document.getElementById('fonts-list').innerHTML = STATE.fonts.map(f => `
    <div class="media-card">
      <img src="/api/admin/fonts/${f.id}/preview.png" />
      <div style="margin-top:6px;"><strong>${f.name}</strong></div>
      <div class="muted">${(f.sizes||[]).map(s=>s.size+'px').join(' / ')}</div>
      <div class="btn-group" style="justify-content:center;margin-top:8px;">
        <button class="btn btn-sm ${STATE.activeFont===f.id?'btn-primary':''}" onclick="setActiveFont('${f.id}')">${STATE.activeFont===f.id?'★ 默认字体':'设为默认'}</button>
        <button class="btn btn-sm btn-danger" onclick="deleteFont('${f.id}')">删</button>
      </div>
    </div>`).join('') || '<div class="muted">暂无自定义字体（可上传 .ttf/.otf）</div>';
}
async function uploadBook() {
  const f = document.getElementById('book-file').files[0];
  if (!f) return toast('请先选择电子书文件');
  const fd = new FormData(); fd.append('file', f);
  try {
    await api('/api/admin/books/upload', { method: 'POST', body: fd });
    toast('已入库，请在 X4 无线书库中下载');
    document.getElementById('book-file').value = '';
    reloadAll();
  } catch (e) { toast(e.message); }
}
async function importBookUrl() {
  const url = document.getElementById('book-url').value.trim();
  if (!url) return;
  await api('/api/admin/books/url', { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ url }) });
  document.getElementById('book-url').value = '';
  toast('网页正文已抓取并入库'); reloadAll();
}
async function renameBook(id) {
  const cur = (STATE.books || []).find(b => b.id === id);
  const title = prompt('请输入新的电子书名称：', cur?.title || '');
  if (title === null || !title.trim()) return;
  await api(`/api/admin/books/${encodeURIComponent(id)}`, {
    method: 'PUT', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ title: title.trim() }),
  });
  toast('书名已修改'); reloadAll();
}
async function deleteBook(id) { await api(`/api/admin/books/${id}`, { method: 'DELETE' }); reloadAll(); }
async function installStarterBooks() {
  const b = document.getElementById('btn-starter-books');
  if (b) { b.disabled = true; b.textContent = '下载四大名著中(约20秒)...'; }
  try {
    const res = await api('/api/admin/books/starter', { method: 'POST' });
    toast(`已内置 ${res.total_books} 本名著与中英双语书！`);
    reloadAll();
  } catch (e) { toast('失败: ' + e.message); }
  finally { if (b) { b.disabled = false; b.textContent = '⬇️ 内置四大名著 + 经典双语 (16本)'; } }
}
async function uploadFont() {
  const f = document.getElementById('font-file').files[0];
  if (!f) return toast('请先选择 .ttf/.otf/.ttc 字体');
  toast('正在生成 16/20/24px 点阵字库，请稍候...');
  const fd = new FormData(); fd.append('file', f);
  await api('/api/admin/fonts/upload', { method: 'POST', body: fd });
  toast('点阵字库构建完成！'); reloadAll();
}
async function installStarterFonts() {
  const b = document.getElementById('btn-starter-fonts');
  if (b) { b.disabled = true; b.textContent = '构建 8 套字库中(约60秒)...'; }
  try {
    const res = await api('/api/admin/fonts/starter', { method: 'POST' });
    toast(`常用字体构建完成，共 ${res.total_fonts} 套字体！`);
    reloadAll();
  } catch (e) { toast('失败: ' + e.message); }
  finally { if (b) { b.disabled = false; b.textContent = '⬇️ 内置全部 8 套常用字体'; } }
}
async function setActiveFont(id) {
  await api('/api/admin/fonts/active', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ font_id: id }) });
  toast('已设为默认阅读字体');
  reloadAll();
}
async function deleteFont(id) {
  if (!confirm('确认删除该自定义字体？')) return;
  await api(`/api/admin/fonts/${encodeURIComponent(id)}`, { method: 'DELETE' });
  reloadAll();
}

function renderVocab() {
  const db = document.getElementById('dict-count-badge');
  if (db) db.textContent = `词条：${STATE.dictCount || 0} 条`;
  const sel = document.getElementById('vocab-deck-sel');
  if (sel) {
    sel.innerHTML = (STATE.vocabDecks || []).map(d =>
      `<option value="${d.id}" ${d.id === STATE.activeDeck ? 'selected' : ''}>${d.name} (${d.count} 词)</option>`
    ).join('');
  }
  document.getElementById('vocab-list').innerHTML = STATE.vocab.slice(0, 50).map(v => `
    <div class="row-card">
      <div><strong>${v.word}</strong> <span class="muted">${v.phonetic||''}</span> — ${v.meaning}</div>
      <span class="muted">${v.example || ''}</span>
    </div>`).join('') || '<div class="muted">该词库暂无词条，可手动添加或导入 CSV/JSON</div>';
}
async function installOxfordDict() {
  const btn = document.getElementById('btn-install-dict');
  if (btn) { btn.disabled = true; btn.textContent = '下载牛津词典中...'; }
  try {
    const res = await api('/api/admin/dict/install', { method: 'POST' });
    toast(`牛津中英词典已入库 ${res.dict_total} 词条，牛津 3000 词库 ${res.oxford_deck_count} 词！`);
    reloadAll();
  } catch (e) { toast('失败: ' + e.message); }
  finally { if (btn) { btn.disabled = false; btn.textContent = '⬇️ 更新牛津中英词典 & 牛津3000'; } }
}
async function lookupOxfordDict() {
  const q = (document.getElementById('dict-query')?.value || '').trim();
  if (!q) return;
  const wrap = document.getElementById('dict-results');
  wrap.innerHTML = '<div class="muted">查询中...</div>';
  try {
    const res = await api('/api/admin/dict/lookup?q=' + encodeURIComponent(q));
    const list = res.results || [];
    wrap.innerHTML = list.map(r => `
      <div class="row-card">
        <div>
          <div><strong>${r.word}</strong> <span class="muted">${r.phonetic || ''}</span> ${r.oxford ? '<span class="badge" style="font-size:11px;">Oxford 3000</span>' : ''} ${r.collins ? `<span class="muted">★${r.collins}</span>` : ''}</div>
          <div style="margin-top:4px;">${r.translation || ''}</div>
          ${r.definition ? `<div class="muted" style="font-size:12px;margin-top:2px;">EN: ${r.definition}</div>` : ''}
        </div>
        <button type="button" class="btn btn-sm" onclick="addDictWordToVocab('${r.word.replace(/'/g,'')}')">+ 加生词</button>
      </div>`).join('') || '<div class="muted">未查到相关词条</div>';
    STATE.lastDictResults = list;
  } catch (e) { wrap.innerHTML = `<div class="muted">查询失败: ${e.message}</div>`; }
}
async function addDictWordToVocab(word) {
  const item = (STATE.lastDictResults || []).find(x => x.word === word);
  if (!item) return;
  await api('/api/admin/vocab/add', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({
      word: item.word, phonetic: item.phonetic || '',
      meaning: item.translation || '', example: item.definition || '',
      translation: '牛津双解',
    }),
  });
  toast(`已将 ${item.word} 加入当前单词本`);
  reloadAll();
}
async function switchVocabDeck(deck) {
  await api('/api/admin/vocab/active', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ deck }) });
  toast('已切换词库: ' + deck);
  reloadAll();
}
async function addWord(e) {
  e.preventDefault();
  await api('/api/admin/vocab/add', { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify({
    word: document.getElementById('vw-word').value,
    phonetic: document.getElementById('vw-phon').value,
    meaning: document.getElementById('vw-mean').value,
    example: document.getElementById('vw-ex').value,
    translation: document.getElementById('vw-tr').value,
  })});
  e.target.reset(); toast('已添加生词'); reloadAll();
}
async function importVocab() {
  const f = document.getElementById('vocab-file').files[0];
  if (!f) return toast('请先选择 CSV/JSON 文件');
  const fd = new FormData(); fd.append('file', f); fd.append('deck', 'custom');
  const res = await api('/api/admin/vocab/import', { method: 'POST', body: fd });
  toast(`已导入 ${res.imported} 词`); reloadAll();
}
async function downloadStandardVocab(deck) {
  const btn = document.getElementById('btn-dl-vocab');
  if (btn) { btn.disabled = true; btn.textContent = '下载中...'; }
  try {
    const res = await api('/api/admin/vocab/download', {
      method: 'POST', headers: {'Content-Type':'application/json'},
      body: JSON.stringify({ deck: deck || 'all' }),
    });
    toast(`完整词库更新完成，总计 ${res.total_words || res.total} 词！`);
    reloadAll();
  } catch (e) {
    toast('下载失败: ' + e.message);
  } finally {
    if (btn) { btn.disabled = false; btn.textContent = '⬇️ 一键更新全套完整词库'; }
  }
}

function renderPhotos() {
  const n = STATE.photos.length;
  const sbList = STATE.standbyPhotos || [];
  const intSel = document.getElementById('photo-interval');
  if (intSel) intSel.value = String(STATE.photoIntervalMin || 0);
  const badge = document.getElementById('standby-count-badge');
  if (badge) badge.textContent = `关机封面轮播池：${sbList.length} 张（可多选，每次关机自动轮换）`;

  document.getElementById('photos-list').innerHTML = STATE.photos.map((p, idx) => {
    const sbIdx = sbList.indexOf(p.file);
    const isSb = sbIdx >= 0;
    return `
    <div class="media-card">
      <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:4px;font-size:12px;">
        <span class="muted">#${idx + 1}</span>
        <div class="btn-group" style="gap:4px;">
          <button class="btn btn-sm" style="padding:2px 6px;" ${idx === 0 ? 'disabled' : ''} onclick="movePhoto(${idx}, -1)" title="前移">←</button>
          <button class="btn btn-sm" style="padding:2px 6px;" ${idx === n - 1 ? 'disabled' : ''} onclick="movePhoto(${idx}, 1)" title="后移">→</button>
        </div>
      </div>
      <img src="/api/admin/photos/${p.preview}" />
      <div style="margin-top:6px;word-break:break-all;cursor:pointer;" title="点击改名" onclick="renamePhoto('${p.id}')"><strong>${p.title}</strong></div>
      <div class="muted">${p.dither} · ${p.size_bytes}B</div>
      <div class="btn-group" style="justify-content:center;margin-top:8px;flex-wrap:wrap;gap:4px;">
        <button type="button" class="btn btn-sm ${isSb?'btn-primary':''}" onclick="toggleStandbyPhoto('${p.file}')">${isSb ? `★ 封面 #${sbIdx+1}` : '+ 关机轮播'}</button>
        <button type="button" class="btn btn-sm" onclick="renamePhoto('${p.id}')">✏️ 改名</button>
        <button type="button" class="btn btn-sm btn-danger" onclick="deletePhoto('${p.id}')">删</button>
      </div>
    </div>`;
  }).join('') || '<div class="muted">暂无照片，请上传图片或点击右上角一键内置精选黑白封面</div>';
}
async function savePhotoInterval(val) {
  const mins = Number(val || 0);
  const d = { ...(STATE.overview?.settings?.display || {}), photo_interval_min: mins };
  await api('/api/admin/settings/display', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ value: d }) });
  STATE.photoIntervalMin = mins;
  if (STATE.overview?.settings) STATE.overview.settings.display = d;
  toast(mins ? `相框自动轮播已设为每 ${mins} 分钟（设备同步后生效）` : '相框已改为手动切换');
}
async function toggleStandbyPhoto(file) {
  let list = [...(STATE.standbyPhotos || [])];
  const idx = list.indexOf(file);
  if (idx >= 0) list.splice(idx, 1);
  else list.push(file);
  const d = {
    ...(STATE.overview?.settings?.display || {}),
    standby_photos: list,
    standby_photo: list[0] || '',
  };
  await api('/api/admin/settings/display', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ value: d }) });
  toast(idx >= 0 ? `已移出关机轮播（剩余 ${list.length} 张）` : `已加入关机轮播（共 ${list.length} 张，每次关机自动轮换）`);
  reloadAll();
}
async function uploadPhoto() {
  const files = Array.from(document.getElementById('photo-file').files || []);
  if (!files.length) return toast('请先选择图片');
  const dither = document.getElementById('photo-dither').value;
  const contrast = document.getElementById('photo-contrast').value;
  for (const f of files) {
    const fd = new FormData();
    fd.append('file', f);
    fd.append('dither', dither);
    fd.append('contrast', contrast);
    await api('/api/admin/photos/upload', { method: 'POST', body: fd });
  }
  document.getElementById('photo-file').value = '';
  toast(`已生成 ${files.length} 张 1-bit 相框图片`); reloadAll();
}
async function installStarterPhotos() {
  const b = document.getElementById('btn-starter-photos');
  if (b) { b.disabled = true; b.textContent = '生成中...'; }
  try {
    const res = await api('/api/admin/photos/starter', { method: 'POST' });
    toast(`精选黑白封面已就绪，共 ${res.total_photos} 张图片！`);
    reloadAll();
  } catch (e) { toast('失败: ' + e.message); }
  finally { if (b) { b.disabled = false; b.textContent = '⬇️ 一键内置精选黑白封面 (9张)'; } }
}
async function renamePhoto(id) {
  const cur = (STATE.photos || []).find(p => p.id === id);
  const title = prompt('请输入新的图片名称：', cur?.title || '');
  if (title === null || !title.trim()) return;
  await api(`/api/admin/photos/${encodeURIComponent(id)}`, {
    method: 'PUT', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ title: title.trim() }),
  });
  toast('图片已重命名'); reloadAll();
}
async function movePhoto(idx, delta) {
  const nextIdx = idx + delta;
  if (nextIdx < 0 || nextIdx >= STATE.photos.length) return;
  const arr = [...STATE.photos];
  [arr[idx], arr[nextIdx]] = [arr[nextIdx], arr[idx]];
  STATE.photos = arr;
  renderPhotos();
  await api('/api/admin/photos/reorder', {
    method: 'PUT', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ ids: arr.map(p => p.id) }),
  });
  toast('相框顺序已更新');
}
async function setStandby(file) {
  const d = { ...(STATE.overview?.settings?.display || {}), standby_photo: file };
  await api('/api/admin/settings/display', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ value: d }) });
  toast('已设为关机待机封面'); reloadAll();
}
async function deletePhoto(id) {
  if (!confirm('确认删除这张照片？')) return;
  await api(`/api/admin/photos/${encodeURIComponent(id)}`, { method: 'DELETE' });
  reloadAll();
}

function renderModesAndWeather() {
  const w = STATE.overview?.settings?.weather || {};
  const r = STATE.overview?.settings?.refresh || {};
  document.getElementById('w-city').value = w.city || '上海';
  document.getElementById('w-tz').value = w.timezone || 'Asia/Shanghai';
  document.getElementById('w-lat').value = w.lat ?? 31.2304;
  document.getElementById('w-lon').value = w.lon ?? 121.4737;
  document.getElementById('r-clk').value = r.clock_interval_min ?? 1;
  document.getElementById('r-full').value = r.full_refresh_every ?? 30;
  document.getElementById('r-sync').value = r.sync_interval_min ?? 30;
  document.getElementById('r-nint').value = r.night_interval_min ?? 15;
  document.getElementById('r-night').checked = r.night_saver_enabled !== false;

  const d = STATE.overview?.settings?.display || {};
  if (document.getElementById('dp-lang')) {
    document.getElementById('dp-lang').value = d.lang || 'zh';
    document.getElementById('dp-dark').value = d.dark_mode ? '1' : '0';
    document.getElementById('dp-rot').value = String(d.rotation ?? 0);
    document.getElementById('dp-fsize').value = String(d.book_font_size ?? 20);
    document.getElementById('dp-sleep').value = String(d.sleep_sec ?? 10);
    document.getElementById('dp-vol').value = String(d.volume ?? 70);
    document.getElementById('dp-topbar').checked = d.topbar_on !== false;
    document.getElementById('dp-led').checked = d.led_en !== false;
  }

  STATE.modesDraft = (STATE.overview?.settings?.modes || []).map(m => ({ ...m }));
  renderModesList();
}

let _dragModeIdx = -1;
function renderModesList() {
  const modes = STATE.modesDraft || [];
  const n = modes.length;
  document.getElementById('modes-list').innerHTML = modes.map((m, idx) => `
    <div class="row-card" draggable="true" data-idx="${idx}"
      ondragstart="_dragModeIdx=${idx};this.style.opacity='0.5'"
      ondragend="this.style.opacity='1'"
      ondragover="event.preventDefault()"
      ondrop="dropMode(${idx})">
      <label class="inline" style="cursor:grab;">
        <span class="muted" style="margin-right:6px;">☰</span>
        <input type="checkbox" data-mid="${m.id}" ${m.enabled?'checked':''} ${m.locked?'disabled':''}
          onchange="toggleModeEnabled(${idx}, this.checked)" />
        <strong>${idx + 1}. ${m.name}</strong> <span class="muted">(${m.id}${m.locked ? ' · 必选' : ''})</span>
      </label>
      <div class="btn-group" style="gap:4px;">
        <button type="button" class="btn btn-sm" ${idx === 0 ? 'disabled' : ''} onclick="moveMode(${idx}, -1)">↑ 上移</button>
        <button type="button" class="btn btn-sm" ${idx === n - 1 ? 'disabled' : ''} onclick="moveMode(${idx}, 1)">↓ 下移</button>
      </div>
    </div>`).join('');
}
function toggleModeEnabled(idx, checked) {
  if (!STATE.modesDraft?.[idx] || STATE.modesDraft[idx].locked) return;
  STATE.modesDraft[idx].enabled = !!checked;
}
function moveMode(idx, delta) {
  const arr = STATE.modesDraft || [];
  const next = idx + delta;
  if (next < 0 || next >= arr.length) return;
  [arr[idx], arr[next]] = [arr[next], arr[idx]];
  renderModesList();
}
function dropMode(targetIdx) {
  const arr = STATE.modesDraft || [];
  if (_dragModeIdx < 0 || _dragModeIdx === targetIdx || _dragModeIdx >= arr.length) return;
  const [moved] = arr.splice(_dragModeIdx, 1);
  arr.splice(targetIdx, 0, moved);
  _dragModeIdx = -1;
  renderModesList();
}
function resetDefaultModes() {
  STATE.modesDraft = [
    { id: 'clock', name: '时钟天气', enabled: true },
    { id: 'dashboard', name: '状态监控', enabled: true },
    { id: 'voice', name: '语音助手', enabled: true },
    { id: 'book', name: '电子书', enabled: true },
    { id: 'vocab', name: '背单词', enabled: true },
    { id: 'photo', name: '电子相框', enabled: true },
    { id: 'settings', name: '系统设置', enabled: true, locked: true },
  ];
  renderModesList();
  toast('已恢复默认顺序，点击「保存模式编排」生效');
}
async function searchCity() {
  const q = document.getElementById('city-q').value.trim();
  if (!q) return;
  const res = await api('/api/admin/weather/search?q=' + encodeURIComponent(q));
  const box = document.getElementById('city-results');
  box.textContent = '';
  const items = res.results || [];
  if (!items.length) {
    box.innerHTML = '<span class="muted">未找到城市</span>';
    return;
  }
  items.forEach(c => {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'pill';
    btn.textContent = `${c.name} (${c.admin1 || c.country || ''})`;
    btn.addEventListener('click', () => pickCity(c));
    box.appendChild(btn);
  });
}
function pickCity(c) {
  document.getElementById('w-city').value = c.name;
  document.getElementById('w-lat').value = c.lat;
  document.getElementById('w-lon').value = c.lon;
  document.getElementById('w-tz').value = c.timezone;
  toast(`已选中 ${c.name}`);
}
async function saveWeatherAndRefresh(e) {
  e.preventDefault();
  await api('/api/admin/settings/weather', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ value: {
    city: document.getElementById('w-city').value,
    lat: Number(document.getElementById('w-lat').value),
    lon: Number(document.getElementById('w-lon').value),
    timezone: document.getElementById('w-tz').value,
  }})});
  await api('/api/admin/settings/refresh', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ value: {
    clock_interval_min: Number(document.getElementById('r-clk').value),
    full_refresh_every: Number(document.getElementById('r-full').value),
    sync_interval_min: Number(document.getElementById('r-sync').value),
    night_saver_enabled: document.getElementById('r-night').checked,
    night_start_hour: 0, night_end_hour: 7,
    night_interval_min: Number(document.getElementById('r-nint').value),
  }})});
  toast('天气与刷新策略已保存'); reloadAll();
}
async function saveDisplayPrefs(e) {
  e.preventDefault();
  const cur = STATE.overview?.settings?.display || {};
  const next = {
    ...cur,
    lang: document.getElementById('dp-lang').value,
    dark_mode: document.getElementById('dp-dark').value === '1',
    rotation: Number(document.getElementById('dp-rot').value),
    book_font_size: Number(document.getElementById('dp-fsize').value),
    sleep_sec: Number(document.getElementById('dp-sleep').value),
    volume: Number(document.getElementById('dp-vol').value),
    topbar_on: document.getElementById('dp-topbar').checked,
    led_en: document.getElementById('dp-led').checked,
  };
  await api('/api/admin/settings/display', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ value: next }) });
  STATE.pvLang = next.lang;
  STATE.pvTopbar = next.topbar_on;
  STATE.pvDark = next.dark_mode;
  STATE.pvRot = next.rotation;
  toast('v3 屏幕显示偏好已保存');
  reloadAll();
}

async function saveModes() {
  const next = (STATE.modesDraft || STATE.overview?.settings?.modes || []).map(m => ({
    ...m,
    enabled: m.locked ? true : !!m.enabled,
  }));
  await api('/api/admin/settings/modes', { method: 'PUT', headers: {'Content-Type':'application/json'}, body: JSON.stringify({ value: next }) });
  toast('模式编排与顺序已保存（设备点「同步资源」即生效）'); reloadAll();
}
