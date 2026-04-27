#include "webserver.h"
#include "../sensor/sensor.h"

#include <WiFi.h>
#include <WebServer.h>
#include <EEPROM.h>

// ── EEPROM layout ─────────────────────────────────────────────────────────────
// Byte 0    : magic (0xAB = credentials present)
// Bytes 1-33: SSID  (max 32 chars + null)
// Bytes 34-98: Password (max 64 chars + null)
static constexpr uint8_t EEPROM_MAGIC   = 0xAB;
static constexpr int     EEPROM_SIZE    = 100;
static constexpr int     ADDR_MAGIC     = 0;
static constexpr int     ADDR_SSID      = 1;
static constexpr int     SSID_MAX       = 33;   // 32 + null
static constexpr int     ADDR_PASS      = 34;
static constexpr int     PASS_MAX       = 65;   // 64 + null

// ── AP / server config ────────────────────────────────────────────────────────
static constexpr const char* AP_SSID       = "pHotonic-Setup";
static constexpr uint32_t    WIFI_TIMEOUT  = 15000;  // ms
static constexpr uint16_t    HISTORY_SIZE  = 100;    // readings to keep in RAM

// ── Module state ──────────────────────────────────────────────────────────────
static WebServer  s_server(80);
static mutex_t*   s_mutex        = nullptr;
static float*     s_phValue      = nullptr;
static uint32_t*  s_readingCount = nullptr;
static char*      s_ipAddress    = nullptr;
static bool*      s_apMode       = nullptr;
static bool       s_apModeLocal  = false;

static uint32_t   s_tuneLastPoll = 0; // millis() of last /sensor/raw request

static float    s_history[HISTORY_SIZE];
static uint16_t s_histHead  = 0;
static uint16_t s_histCount = 0;
static uint32_t s_lastCount = 0;

// ── EEPROM helpers ────────────────────────────────────────────────────────────
static bool eeprom_load(char* ssid, char* pass) {
    EEPROM.begin(EEPROM_SIZE);
    if (EEPROM.read(ADDR_MAGIC) != EEPROM_MAGIC) return false;
    for (int i = 0; i < SSID_MAX; i++) ssid[i] = (char)EEPROM.read(ADDR_SSID + i);
    for (int i = 0; i < PASS_MAX; i++) pass[i] = (char)EEPROM.read(ADDR_PASS + i);
    ssid[SSID_MAX - 1] = '\0';
    pass[PASS_MAX - 1] = '\0';
    return ssid[0] != '\0';
}

static void eeprom_save(const char* ssid, const char* pass) {
    EEPROM.begin(EEPROM_SIZE);
    EEPROM.write(ADDR_MAGIC, EEPROM_MAGIC);
    size_t slen = strnlen(ssid, SSID_MAX - 1);
    size_t plen = strnlen(pass, PASS_MAX - 1);
    for (int i = 0; i < SSID_MAX; i++) EEPROM.write(ADDR_SSID + i, i < (int)slen ? (uint8_t)ssid[i] : 0);
    for (int i = 0; i < PASS_MAX; i++) EEPROM.write(ADDR_PASS + i, i < (int)plen ? (uint8_t)pass[i] : 0);
    EEPROM.commit();
}

static void eeprom_clear() {
    EEPROM.begin(EEPROM_SIZE);
    EEPROM.write(ADDR_MAGIC, 0x00);
    EEPROM.commit();
}

// ── HTML pages (stored in flash via PROGMEM) ──────────────────────────────────

// Setup portal – shown when in AP mode
static const char AP_PAGE[] PROGMEM = R"html(<!DOCTYPE html>
<html><head>
<title>pHotonic Setup</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
  body{font-family:sans-serif;max-width:380px;margin:40px auto;padding:20px;background:#1a1a2e;color:#eee}
  h2{color:#00d4ff}
  p{color:#aaa;font-size:.9em}
  label{display:block;font-size:.85em;color:#aaa;margin-top:12px}
  input{width:100%;padding:10px;margin-top:4px;box-sizing:border-box;background:#16213e;color:#eee;border:1px solid #444;border-radius:4px;font-size:1em}
  button{width:100%;padding:12px;margin-top:20px;background:#00d4ff;color:#000;border:none;border-radius:4px;font-size:1em;cursor:pointer;font-weight:700}
</style></head>
<body>
<h2>&#x1F9EA; pHotonic WiFi Setup</h2>
<p>Enter your home WiFi credentials. The device will reboot and connect automatically.</p>
<form method="POST" action="/save">
  <label>WiFi Network (SSID)</label>
  <input name="ssid" type="text" maxlength="32" required placeholder="Network name" autocomplete="off">
  <label>Password</label>
  <input name="pass" type="password" maxlength="64" placeholder="Leave blank for open networks">
  <button type="submit">Save &amp; Connect</button>
</form>
</body></html>)html";

// Confirmation page after saving credentials
static const char SAVED_PAGE[] PROGMEM = R"html(<!DOCTYPE html>
<html><head>
<title>pHotonic</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>body{font-family:sans-serif;max-width:380px;margin:40px auto;padding:20px;background:#1a1a2e;color:#eee}h2{color:#4CAF50}</style>
</head><body>
<h2>&#x2713; Credentials saved!</h2>
<p>pHotonic is restarting and will connect to your WiFi network.</p>
<p>This access point will disappear. Reconnect your device to your home WiFi then navigate to the pHotonic IP address shown on the OLED display.</p>
</body></html>)html";

// Main dashboard
static const char DASHBOARD_PAGE[] PROGMEM = R"html(<!DOCTYPE html>
<html><head>
<title>pHotonic</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<script src="https://cdn.jsdelivr.net/npm/chart.js@4/dist/chart.umd.min.js"></script>
<style>
  *{box-sizing:border-box}
  body{font-family:sans-serif;max-width:900px;margin:0 auto;padding:20px;background:#1a1a2e;color:#eee}
  h1{color:#00d4ff;margin:0 0 4px;font-size:1.8em}
  .subtitle{color:#555;font-size:.85em;margin-bottom:20px}
  .card{background:#16213e;border-radius:8px;padding:20px;margin:14px 0}
  .ph-row{display:flex;align-items:center;justify-content:center;gap:24px;flex-wrap:wrap}
  .ph-value{font-size:5em;font-weight:700;color:#00d4ff;letter-spacing:2px;line-height:1}
  .ph-meta{text-align:left}
  .ph-label{color:#888;font-size:.9em}
  .ph-desc{font-size:1.3em;margin-top:4px}
  .indicator{width:18px;height:18px;border-radius:50%;display:inline-block;margin-right:8px;vertical-align:middle}
  footer{color:#444;font-size:.8em;margin-top:16px;display:flex;justify-content:space-between}
  a.reset{color:#ff6b6b;text-decoration:none}
  a.reset:hover{text-decoration:underline}
  #chart{height:240px;width:100%}
</style>
</head><body>
<h1>&#x1F9EA; pHotonic</h1>
<div class="subtitle">pH meter &mdash; live readings</div>

<div class="card">
  <div class="ph-row">
    <div class="ph-value" id="ph">--</div>
    <div class="ph-meta">
      <div class="ph-label">pH value</div>
      <div class="ph-desc">
        <span class="indicator" id="dot" style="background:#555"></span>
        <span id="desc">Waiting for reading&hellip;</span>
      </div>
    </div>
  </div>
</div>

<div class="card">
  <canvas id="chart"></canvas>
</div>

<footer>
  <span>Readings taken: <strong id="count">0</strong></span>
  <span>
    <a class="reset" href="/calibrate">Calibrate</a>
    &nbsp;&nbsp;
    <a class="reset" href="/settings">Tune</a>
    &nbsp;&nbsp;
    <a class="reset" href="/reset" onclick="return confirm('Clear WiFi credentials and reboot into setup mode?')">Reset WiFi</a>
  </span>
</footer>

<script>
// pH colour and description lookup
const PH_MAP = [
  [0,  3,  '#e74c3c', 'Strongly Acidic'],
  [3,  5,  '#e67e22', 'Acidic'],
  [5,  6,  '#f1c40f', 'Slightly Acidic'],
  [6,  7,  '#2ecc71', 'Weakly Acidic'],
  [7,  7,  '#27ae60', 'Neutral'],
  [7,  8,  '#1abc9c', 'Weakly Alkaline'],
  [8,  9,  '#3498db', 'Slightly Alkaline'],
  [9,  11, '#9b59b6', 'Alkaline'],
  [11, 14, '#8e44ad', 'Strongly Alkaline'],
];
function phInfo(v) {
  for (const [lo, hi, col, lbl] of PH_MAP) if (v >= lo && v <= hi) return {col, lbl};
  return {col:'#555', lbl:'Out of range'};
}

// Chart setup
const ctx = document.getElementById('chart').getContext('2d');
const chart = new Chart(ctx, {
  type: 'line',
  data: {
    labels: [],
    datasets: [{
      label: 'pH',
      data: [],
      borderColor: '#00d4ff',
      backgroundColor: 'rgba(0,212,255,0.08)',
      tension: 0.3,
      fill: true,
      pointRadius: 3,
      pointHoverRadius: 5,
    }]
  },
  options: {
    responsive: true,
    maintainAspectRatio: false,
    scales: {
      y: { min: 0, max: 14, ticks: { color: '#888' }, grid: { color: 'rgba(255,255,255,0.08)' } },
      x: { ticks: { color: '#888' }, grid: { color: 'rgba(255,255,255,0.08)' } }
    },
    plugins: { legend: { labels: { color: '#aaa' } } },
    animation: false
  }
});

async function update() {
  try {
    const d = await (await fetch('/data')).json();
    const ph = parseFloat(d.ph);
    if (ph >= 0) {
      const { col, lbl } = phInfo(ph);
      document.getElementById('ph').textContent = ph.toFixed(2);
      document.getElementById('ph').style.color = col;
      document.getElementById('dot').style.background = col;
      document.getElementById('desc').textContent = lbl;
    }
    document.getElementById('count').textContent = d.count;
    chart.data.labels = d.history.map((_, i) => '#' + (i + 1));
    chart.data.datasets[0].data = d.history;
    chart.update();
  } catch (e) { /* network error, retry next tick */ }
}

update();
setInterval(update, 5000);
</script>
</body></html>)html";

// ── Route handlers ────────────────────────────────────────────────────────────

static void handle_ap_root() {
    s_server.send_P(200, "text/html", AP_PAGE);
}

static void handle_save() {
    if (!s_server.hasArg("ssid") || s_server.arg("ssid").isEmpty()) {
        s_server.send(400, "text/plain", "SSID is required.");
        return;
    }
    String ssid = s_server.arg("ssid");
    String pass = s_server.arg("pass");
    // Enforce max lengths to protect EEPROM buffer
    if (ssid.length() > (size_t)(SSID_MAX - 1)) ssid = ssid.substring(0, SSID_MAX - 1);
    if (pass.length() > (size_t)(PASS_MAX - 1)) pass = pass.substring(0, PASS_MAX - 1);

    eeprom_save(ssid.c_str(), pass.c_str());
    s_server.send_P(200, "text/html", SAVED_PAGE);
    delay(2000);
    rp2040.reboot();
}

static void handle_root() {
    s_server.send_P(200, "text/html", DASHBOARD_PAGE);
}

// ── Calibration page ──────────────────────────────────────────────────────────
static const char CAL_PAGE[] PROGMEM = R"html(<!DOCTYPE html>
<html><head>
<title>pHotonic &mdash; Calibrate</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<script src="https://cdn.jsdelivr.net/npm/chart.js@4/dist/chart.umd.min.js"></script>
<style>
  *{box-sizing:border-box}
  body{font-family:sans-serif;max-width:640px;margin:0 auto;padding:20px;background:#1a1a2e;color:#eee}
  h1{color:#00d4ff;font-size:1.4em;margin:0 0 4px}
  .subtitle{color:#555;font-size:.85em;margin-bottom:16px}
  nav a{color:#00d4ff;text-decoration:none;margin-right:16px;font-size:.9em}
  .card{background:#16213e;border-radius:8px;padding:20px;margin:14px 0}
  label{display:block;font-size:.85em;color:#aaa;margin-bottom:6px}
  input[type=number]{width:100%;padding:10px;background:#1a1a2e;color:#eee;border:1px solid #444;border-radius:4px;font-size:1em}
  .btn{display:inline-block;padding:10px 20px;margin-top:12px;border:none;border-radius:4px;font-size:.95em;cursor:pointer;font-weight:700}
  .btn-primary{background:#00d4ff;color:#000}
  .btn-danger{background:#ff6b6b;color:#fff}
  .btn:disabled{opacity:.4;cursor:default}
  table{width:100%;border-collapse:collapse;font-size:.9em;margin-top:10px}
  th{color:#888;text-align:left;padding:6px 8px;border-bottom:1px solid #2a2a4e}
  td{padding:6px 8px;border-bottom:1px solid #1a1a3e}
  #status{margin-top:10px;font-size:.9em;color:#2ecc71;min-height:1.2em}
  #status.err{color:#ff6b6b}
  #calChart{height:260px;width:100%}
  .chart-wrap{position:relative;height:260px}
  .hint{color:#555;font-size:.78em;margin-top:6px}
</style></head>
<body>
<h1>&#x1F9EA; pHotonic &mdash; Calibration</h1>
<div class="subtitle">Use buffer solutions with known pH values to calibrate the sensor.</div>
<nav><a href="/">&#x2190; Dashboard</a></nav>

<div class="card">
  <strong>Hue &rarr; pH relationship</strong>
  <div class="chart-wrap"><canvas id="calChart"></canvas></div>
  <p class="hint">
    <span style="color:#00d4ff">&#9679;</span> Your calibration points &nbsp;
    <span style="color:#f39c12">&#9135;&#9135;</span> Interpolated curve used for readings &nbsp;
    <span style="color:#333">&#9135;&#9135;</span> Built-in fallback map
  </p>
</div>

<div class="card">
  <label for="ph">Known pH value of your buffer solution</label>
  <input type="number" id="ph" step="0.01" min="0" max="14" placeholder="e.g. 4.01, 7.00, 10.01" inputmode="decimal">
  <small class="hint">Enter the exact value printed on your buffer bottle. ~4, ~7 and ~10 give a good 3-point calibration.</small>
  <button class="btn btn-primary" id="addBtn" onclick="addPoint()" style="margin-top:14px">Place paper &amp; Calibrate</button>
  <div id="status"></div>
</div>

<div class="card">
  <strong>Calibration Points</strong> <span style="color:#555;font-size:.8em">(up to 5 &mdash; 3 recommended)</span>
  <table>
    <thead><tr><th>#</th><th>pH</th><th>Measured Hue (&deg;)</th></tr></thead>
    <tbody id="calBody"><tr><td colspan="3" style="color:#555">Loading&hellip;</td></tr></tbody>
  </table>
  <button class="btn btn-danger" style="margin-top:14px" onclick="clearCal()">Clear All Calibration</button>
</div>

<script>
// ── Built-in fallback hue map (mirrors firmware PH_MAP) ──────────────────────
const BUILTIN = [
  [10,1],[25,2],[35,3],[50,4],[60,5],[90,6],
  [120,7],[150,8],[180,9],[210,10],[230,11],[260,12],[280,13],[300,14]
];

function interp(pts, hue) {
  // pts = [{hue, ph}, ...] sorted by hue
  if (!pts.length) return null;
  if (hue <= pts[0].hue) return pts[0].ph;
  if (hue >= pts[pts.length-1].hue) return pts[pts.length-1].ph;
  for (let i = 0; i < pts.length-1; i++) {
    if (hue >= pts[i].hue && hue < pts[i+1].hue) {
      const t = (hue - pts[i].hue) / (pts[i+1].hue - pts[i].hue);
      return pts[i].ph + t * (pts[i+1].ph - pts[i].ph);
    }
  }
  return null;
}

function buildCurve(pts) {
  // Sample hue 0..360 every 2 degrees and compute pH
  const out = [];
  for (let h = 0; h <= 360; h += 2) {
    const ph = interp(pts, h);
    if (ph !== null) out.push({x: h, y: ph});
  }
  return out;
}

// ── Chart setup ───────────────────────────────────────────────────────────────
const ctx = document.getElementById('calChart').getContext('2d');
const calChart = new Chart(ctx, {
  type: 'scatter',
  data: {
    datasets: [
      {
        label: 'Calibration points',
        data: [],
        pointRadius: 7,
        pointHoverRadius: 9,
        backgroundColor: '#00d4ff',
        borderColor: '#00d4ff',
        showLine: false,
        order: 1
      },
      {
        label: 'Interpolated curve',
        data: [],
        type: 'line',
        borderColor: '#f39c12',
        backgroundColor: 'transparent',
        borderWidth: 2,
        pointRadius: 0,
        tension: 0,
        order: 2
      },
      {
        label: 'Built-in fallback',
        data: buildCurve(BUILTIN.map(([h,p]) => ({hue:h, ph:p}))),
        type: 'line',
        borderColor: 'rgba(255,255,255,0.12)',
        backgroundColor: 'transparent',
        borderWidth: 1,
        pointRadius: 0,
        tension: 0,
        borderDash: [4, 4],
        order: 3
      }
    ]
  },
  options: {
    responsive: true,
    maintainAspectRatio: false,
    scales: {
      x: {
        title: { display: true, text: 'Measured Hue (°)', color: '#888' },
        min: 0, max: 360,
        ticks: { color: '#888', stepSize: 30 },
        grid: { color: 'rgba(255,255,255,0.06)' }
      },
      y: {
        title: { display: true, text: 'pH', color: '#888' },
        min: 0, max: 14,
        ticks: { color: '#888', stepSize: 1 },
        grid: { color: 'rgba(255,255,255,0.06)' }
      }
    },
    plugins: {
      legend: { labels: { color: '#aaa', boxWidth: 20 } },
      tooltip: {
        callbacks: {
          label: ctx => `Hue: ${ctx.parsed.x.toFixed(1)}°  pH: ${ctx.parsed.y.toFixed(2)}`
        }
      }
    },
    animation: false
  }
});

function updateChart(points) {
  // Scatter: calibration dots
  calChart.data.datasets[0].data = points.map(p => ({x: p.hue, y: p.ph}));
  // Line: interpolated curve from calibration points (only if >=2)
  if (points.length >= 2) {
    const sorted = [...points].sort((a,b) => a.hue - b.hue);
    calChart.data.datasets[1].data = buildCurve(sorted);
  } else {
    calChart.data.datasets[1].data = [];
  }
  calChart.update();
}

// ── Actions ───────────────────────────────────────────────────────────────────
async function addPoint() {
  const ph = parseFloat(document.getElementById('ph').value);
  if (isNaN(ph) || ph < 0 || ph > 14) { setStatus('Enter a pH value between 0 and 14.', true); return; }
  const btn = document.getElementById('addBtn');
  btn.disabled = true;
  setStatus('Measuring\u2026 (hold paper under sensor)');
  try {
    const r = await fetch('/cal/add?ph=' + ph.toFixed(2), {method:'POST'});
    const t = await r.text();
    if (r.ok) { setStatus('Saved: ' + t); loadData(); }
    else       { setStatus(t, true); }
  } catch(e) { setStatus('Network error: ' + e, true); }
  btn.disabled = false;
}

async function clearCal() {
  if (!confirm('Clear all calibration data? The built-in hue map will be used.')) return;
  await fetch('/cal/clear', {method:'POST'});
  setStatus('Calibration cleared.');
  loadData();
}

async function loadData() {
  try {
    const d = await (await fetch('/cal/data')).json();
    const tbody = document.getElementById('calBody');
    if (!d.points || d.points.length === 0) {
      tbody.innerHTML = '<tr><td colspan="3" style="color:#555">No calibration points &mdash; using built-in map.</td></tr>';
      updateChart([]);
      return;
    }
    tbody.innerHTML = d.points.map((p, i) =>
      `<tr><td>${i+1}</td><td>${p.ph.toFixed(2)}</td><td>${p.hue.toFixed(1)}</td></tr>`
    ).join('');
    updateChart(d.points);
  } catch(e) {}
}

function setStatus(msg, isErr) {
  const el = document.getElementById('status');
  el.textContent = msg;
  el.className = isErr ? 'err' : '';
}

loadData();
</script>
</body></html>)html";

static void handle_cal_page() {
    s_server.send_P(200, "text/html", CAL_PAGE);
}

// ── Settings / tuning page ────────────────────────────────────────────────────
static const char SETTINGS_PAGE[] PROGMEM = R"html(<!DOCTYPE html>
<html><head>
<title>pHotonic &mdash; Sensor Tuning</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
  *{box-sizing:border-box}
  body{font-family:sans-serif;max-width:520px;margin:0 auto;padding:20px;background:#1a1a2e;color:#eee}
  h1{color:#00d4ff;font-size:1.4em;margin:0 0 4px}
  .subtitle{color:#555;font-size:.85em;margin-bottom:16px}
  nav a{color:#00d4ff;text-decoration:none;margin-right:16px;font-size:.9em}
  .card{background:#16213e;border-radius:8px;padding:20px;margin:14px 0}
  h3{color:#aaa;font-size:1em;margin:0 0 14px;font-weight:600}
  label{display:block;font-size:.85em;color:#aaa;margin:14px 0 4px}
  label:first-of-type{margin-top:0}
  select{width:100%;padding:8px;background:#1a1a2e;color:#eee;border:1px solid #444;border-radius:4px;font-size:.95em}
  input[type=range]{width:100%;accent-color:#00d4ff;margin-top:4px}
  .val{color:#00d4ff;font-weight:700;margin-left:6px}
  table{width:100%;border-collapse:collapse;font-size:.9em;margin-top:10px}
  th{color:#888;text-align:left;padding:5px 8px;border-bottom:1px solid #2a2a4e}
  td{padding:5px 8px;border-bottom:1px solid #1a1a3e}
  .bar-wrap{background:#0d1117;border-radius:3px;height:10px;width:100%}
  .bar{height:10px;border-radius:3px;transition:width .4s}
  .swatch{width:52px;height:52px;border-radius:8px;display:inline-block;vertical-align:middle;margin-right:14px;border:1px solid #333;background:#333}
  .hue-num{font-size:1.4em;font-weight:700;color:#00d4ff;vertical-align:middle}
  #status{font-size:.85em;color:#2ecc71;min-height:1.2em;margin-top:10px}
  #status.err{color:#ff6b6b}
  .hint{color:#555;font-size:.78em;margin-top:8px}
</style></head>
<body>
<h1>&#x1F52C; Sensor Tuning</h1>
<div class="subtitle">Adjust settings live &mdash; the illumination LED flashes for each readout.</div>
<nav><a href="/">&#x2190; Dashboard</a></nav>

<div class="card">
  <h3>Illumination LED</h3>
  <label>Brightness: <span class="val" id="ledVal">&#x2014;</span> / 255</label>
  <input type="range" id="led" min="0" max="255" value="55" oninput="onLedChange(this.value)">
</div>

<div class="card">
  <h3>TCS34725 Sensor</h3>
  <label>Integration Time</label>
  <select id="intTime" onchange="scheduleApply()">
    <option value="0">2.4 ms &mdash; fastest, lowest counts</option>
    <option value="1">24 ms</option>
    <option value="2">50 ms</option>
    <option value="3">101 ms</option>
    <option value="4">154 ms (default)</option>
    <option value="5">614 ms &mdash; slowest, highest counts</option>
  </select>
  <label>Gain</label>
  <select id="gain" onchange="scheduleApply()">
    <option value="0">1&times; &mdash; no amplification</option>
    <option value="1">4&times;</option>
    <option value="2">16&times; (default)</option>
    <option value="3">60&times; &mdash; most sensitive</option>
  </select>
  <div id="status"></div>
</div>

<div class="card">
  <h3>Live Readout</h3>
  <div style="margin-bottom:14px">
    <span class="swatch" id="swatch"></span>
    <span class="hue-num" id="hueVal">&#x2014;</span>
  </div>
  <table>
    <thead><tr><th>Channel</th><th>Count</th><th style="width:50%">Level</th></tr></thead>
    <tbody>
      <tr><td>Red</td><td id="rv">&#x2014;</td><td><div class="bar-wrap"><div class="bar" id="rb" style="background:#e74c3c;width:0"></div></div></td></tr>
      <tr><td>Green</td><td id="gv">&#x2014;</td><td><div class="bar-wrap"><div class="bar" id="gb" style="background:#2ecc71;width:0"></div></div></td></tr>
      <tr><td>Blue</td><td id="bv">&#x2014;</td><td><div class="bar-wrap"><div class="bar" id="bb" style="background:#3498db;width:0"></div></div></td></tr>
      <tr><td>Clear</td><td id="cv">&#x2014;</td><td><div class="bar-wrap"><div class="bar" id="cb" style="background:#888;width:0"></div></div></td></tr>
    </tbody>
  </table>
  <p class="hint">Aim for Clear 1000&ndash;50000. Below 500 = too dark (raise brightness/gain/time). Above 60000 = saturated (reduce).</p>
</div>

<script>
let applyTimer = null;
function onLedChange(v) {
  document.getElementById('ledVal').textContent = v;
  scheduleApply();
}
function scheduleApply() {
  clearTimeout(applyTimer);
  applyTimer = setTimeout(doApply, 400);
}
async function doApply() {
  const led  = document.getElementById('led').value;
  const intT = document.getElementById('intTime').value;
  const gain = document.getElementById('gain').value;
  try {
    const r = await fetch('/settings/set?led='+led+'&int='+intT+'&gain='+gain, {method:'POST'});
    const st = document.getElementById('status');
    st.className = r.ok ? '' : 'err';
    st.textContent = r.ok ? 'Applied.' : 'Error applying settings.';
    setTimeout(() => { st.textContent = ''; }, 2000);
  } catch(e) {
    document.getElementById('status').className = 'err';
    document.getElementById('status').textContent = 'Network error.';
  }
}
async function loadRaw() {
  try {
    const d = await (await fetch('/sensor/raw')).json();
    // Sync controls from firmware (don't override while user is dragging led slider)
    if (document.activeElement.id !== 'led') {
      document.getElementById('led').value = d.led;
      document.getElementById('ledVal').textContent = d.led;
    }
    document.getElementById('intTime').value = d.int_idx;
    document.getElementById('gain').value    = d.gain_idx;
    if (!d.has_reading) return;
    const maxC = Math.max(d.r, d.g, d.b, d.c, 1);
    const pct  = v => Math.round(v / maxC * 100) + '%';
    document.getElementById('rv').textContent = d.r;
    document.getElementById('gv').textContent = d.g;
    document.getElementById('bv').textContent = d.b;
    document.getElementById('cv').textContent = d.c;
    document.getElementById('rb').style.width = pct(d.r);
    document.getElementById('gb').style.width = pct(d.g);
    document.getElementById('bb').style.width = pct(d.b);
    document.getElementById('cb').style.width = pct(d.c);
    document.getElementById('hueVal').textContent = d.hue >= 0
      ? d.hue.toFixed(1) + '\u00b0' : '\u2014';
    const mx = Math.max(d.r, d.g, d.b, 1);
    const sc = 255 / mx;
    document.getElementById('swatch').style.background =
      'rgb('+Math.min(255,Math.round(d.r*sc))+','+
             Math.min(255,Math.round(d.g*sc))+','+
             Math.min(255,Math.round(d.b*sc))+')';
  } catch(e) {}
}
loadRaw();
setInterval(loadRaw, 2000);
</script>
</body></html>)html";

static void handle_settings_page() {
    s_server.send_P(200, "text/html", SETTINGS_PAGE);
}

static void handle_sensor_raw() {
    s_tuneLastPoll = millis(); // mark tune page as active
    uint16_t r = 0, g = 0, b = 0, c = 0;
    float    hue = -1.0f;
    bool     hasReading = sensor_get_last_raw(r, g, b, c, hue);

    char buf[160];
    snprintf(buf, sizeof(buf),
        "{\"r\":%u,\"g\":%u,\"b\":%u,\"c\":%u,\"hue\":%.1f,"
        "\"led\":%u,\"int_idx\":%u,\"gain_idx\":%u,\"has_reading\":%s}",
        r, g, b, c, hue,
        sensor_get_led_brightness(),
        sensor_get_integration_time_idx(),
        sensor_get_gain_idx(),
        hasReading ? "true" : "false");
    s_server.send(200, F("application/json"), buf);
}

static void handle_settings_set() {
    if (s_server.hasArg("led")) {
        int v = s_server.arg("led").toInt();
        sensor_set_led_brightness((uint8_t)constrain(v, 0, 255));
    }
    if (s_server.hasArg("int")) {
        int v = s_server.arg("int").toInt();
        sensor_set_integration_time_idx((uint8_t)constrain(v, 0, 5));
    }
    if (s_server.hasArg("gain")) {
        int v = s_server.arg("gain").toInt();
        sensor_set_gain_idx((uint8_t)constrain(v, 0, 3));
    }
    s_server.send(200, "text/plain", "ok");
}

static void handle_cal_add() {
    if (!s_server.hasArg("ph")) { s_server.send(400, "text/plain", "Missing ph param"); return; }
    float knownPh = s_server.arg("ph").toFloat();
    if (knownPh < 0.0f || knownPh > 14.0f) { s_server.send(400, "text/plain", "pH out of range"); return; }
    if (!sensor_cal_add(knownPh)) {
        s_server.send(500, "text/plain", "Measurement failed or table full (max 5 points)");
        return;
    }
    char buf[40];
    snprintf(buf, sizeof(buf), "pH %.1f calibrated (%u points total)", knownPh, sensor_cal_count());
    s_server.send(200, "text/plain", buf);
}

static void handle_cal_clear() {
    sensor_cal_clear();
    s_server.send(200, "text/plain", "ok");
}

static void handle_cal_data() {
    CalPoint pts[CAL_MAX_POINTS];
    uint8_t  n = sensor_cal_get(pts);
    String   json = F("{\"points\":[");
    for (uint8_t i = 0; i < n; i++) {
        if (i) json += ',';
        char buf[40];
        snprintf(buf, sizeof(buf), "{\"ph\":%.1f,\"hue\":%.1f}", pts[i].ph, pts[i].hue);
        json += buf;
    }
    json += F("]}");
    s_server.send(200, F("application/json"), json);
}

static void handle_data() {
    mutex_enter_blocking(s_mutex);
    float    ph  = *s_phValue;
    uint32_t cnt = *s_readingCount;
    mutex_exit(s_mutex);

    // Build JSON response manually (no extra library needed)
    String json;
    json.reserve(256);
    json = F("{\"ph\":");
    if (ph < 0.0f) {
        json += F("-1");
    } else {
        char buf[12];
        dtostrf(ph, 1, 2, buf);
        json += buf;
    }
    json += F(",\"count\":");
    json += cnt;
    json += F(",\"history\":[");
    if (s_histCount > 0) {
        uint16_t start = (s_histHead + HISTORY_SIZE - s_histCount) % HISTORY_SIZE;
        for (uint16_t i = 0; i < s_histCount; i++) {
            if (i > 0) json += ',';
            char buf[12];
            dtostrf(s_history[(start + i) % HISTORY_SIZE], 1, 2, buf);
            json += buf;
        }
    }
    json += F("]}");
    s_server.send(200, F("application/json"), json);
}

static void handle_reset() {
    s_server.send(200, "text/html",
        F("<html><body style='font-family:sans-serif;background:#1a1a2e;color:#eee;padding:40px'>"
          "<h2 style='color:#ff6b6b'>&#x26A0; WiFi credentials cleared.</h2>"
          "<p>Rebooting into setup mode&hellip;</p>"
          "</body></html>"));
    delay(2000);
    eeprom_clear();
    rp2040.reboot();
}

// ── Public API ────────────────────────────────────────────────────────────────

void webserver_init(mutex_t* dataMutex, float* phValue, uint32_t* readingCount,
                    char* ipAddress, bool* apMode) {
    s_mutex        = dataMutex;
    s_phValue      = phValue;
    s_readingCount = readingCount;
    s_ipAddress    = ipAddress;
    s_apMode       = apMode;

    char ssid[SSID_MAX] = {};
    char pass[PASS_MAX] = {};
    bool hasCredentials = eeprom_load(ssid, pass);

    if (hasCredentials) {
        Serial.print(F("[wifi] Connecting to: "));
        Serial.println(ssid);
        WiFi.begin(ssid, pass);
        uint32_t t0 = millis();
        while (WiFi.status() != WL_CONNECTED && millis() - t0 < WIFI_TIMEOUT) {
            delay(500);
            Serial.print('.');
        }
        // Wait for DHCP to assign a real IP (localIP stays 0.0.0.0 until lease arrives)
        while (WiFi.status() == WL_CONNECTED &&
               WiFi.localIP() == IPAddress(0, 0, 0, 0) &&
               millis() - t0 < WIFI_TIMEOUT) {
            delay(100);
        }
        Serial.println();
    }

    if (WiFi.status() == WL_CONNECTED) {
        s_apModeLocal = false;
        if (s_apMode)    *s_apMode = false;
        if (s_ipAddress) strncpy(s_ipAddress, WiFi.localIP().toString().c_str(), 23);
        Serial.print(F("[wifi] Connected. IP: "));
        Serial.println(WiFi.localIP());
        s_server.on("/",          handle_root);
        s_server.on("/data",      handle_data);
        s_server.on("/reset",     handle_reset);
        s_server.on("/calibrate", handle_cal_page);
        s_server.on("/cal/add",   HTTP_POST, handle_cal_add);
        s_server.on("/cal/clear", HTTP_POST, handle_cal_clear);
        s_server.on("/cal/data",  handle_cal_data);
        s_server.on("/settings",     handle_settings_page);
        s_server.on("/sensor/raw",   handle_sensor_raw);
        s_server.on("/settings/set", HTTP_POST, handle_settings_set);
    } else {
        // No credentials stored or connection timed out → fall back to AP mode
        s_apModeLocal = true;
        if (s_apMode)    *s_apMode = true;
        WiFi.softAP(AP_SSID);
        if (s_ipAddress) strncpy(s_ipAddress, WiFi.softAPIP().toString().c_str(), 23);
        Serial.println(F("[wifi] No credentials / connection failed. Starting setup AP."));
        Serial.print(F("[wifi] Connect to SSID: "));
        Serial.println(AP_SSID);
        Serial.print(F("[wifi] Then open: http://"));
        Serial.println(WiFi.softAPIP());
        s_server.on("/",     handle_ap_root);
        s_server.on("/save", HTTP_POST, handle_save);
    }

    s_server.begin();
}

void webserver_handle() {
    s_server.handleClient();

    // In station mode, snapshot any new pH reading into the history ring buffer
    if (!s_apModeLocal && s_mutex != nullptr) {
        mutex_enter_blocking(s_mutex);
        uint32_t cnt = *s_readingCount;
        float    ph  = *s_phValue;
        mutex_exit(s_mutex);

        if (cnt > s_lastCount && ph >= 0.0f) {
            s_history[s_histHead] = ph;
            s_histHead = (s_histHead + 1) % HISTORY_SIZE;
            if (s_histCount < HISTORY_SIZE) s_histCount++;
            s_lastCount = cnt;
        }
    }
}

bool webserver_tune_active() {
    return (millis() - s_tuneLastPoll) < 6000;
}