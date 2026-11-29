// QR scanner app: camera capture on the main thread, decoding in a worker (WebAssembly).
const $ = (sel) => document.querySelector(sel);
const body = document.body;
const { ui: M, lang: LANG } = JSON.parse($('#i18n').textContent);
const fmt = (s, vars = {}) => s.replace(/\{(\w+)\}/g, (_, k) => String(vars[k] ?? ''));

// GitHub Pages cannot send frame-ancestors: refuse to run inside a frame (clickjacking).
if (window.top !== window.self) {
  const a = document.createElement('a');
  a.href = location.href;
  a.target = '_blank';
  a.rel = 'noopener';
  a.textContent = M.framed;
  body.replaceChildren(a);
  throw new Error('framed');
}

const els = {
  viewer: $('#viewer'),
  video: $('#video'),
  overlay: $('#overlay'),
  status: $('#status'),
  start: $('#start'),
  stop: $('#stop'),
  torch: $('#torch'),
  switchCam: $('#switch'),
  zoomWrap: $('#zoom-wrap'),
  zoom: $('#zoom'),
  pick: $('#pick'),
  pick2: $('#pick2'),
  file: $('#file'),
  fullscreen: $('#fullscreen'),
  continuous: $('#opt-continuous'),
  sound: $('#opt-sound'),
  dialog: $('#result'),
  resultBody: $('#result-body'),
  toast: $('#toast'),
  historyList: $('#history-list'),
  noHistory: $('#no-history'),
  clearHistory: $('#clear-history'),
  install: $('#install'),
};

// ---------------------------------------------------------------- storage helpers
const store = {
  get(key, def) {
    try {
      const v = localStorage.getItem(`qrscan:${key}`);
      return v === null ? def : JSON.parse(v);
    } catch {
      return def;
    }
  },
  set(key, value) {
    try {
      localStorage.setItem(`qrscan:${key}`, JSON.stringify(value));
    } catch {
      /* private mode or quota: settings simply are not kept */
    }
  },
};

// ---------------------------------------------------------------- UI helpers
function el(tag, attrs = {}, ...children) {
  const n = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v === undefined || v === null || v === false) continue;
    if (k === 'class') n.className = v;
    else if (k === 'text') n.textContent = v;
    else if (k.startsWith('on')) n.addEventListener(k.slice(2), v);
    else n.setAttribute(k, v === true ? '' : v);
  }
  for (const c of children) if (c) n.append(c);
  return n;
}

let toastTimer = 0;
function toast(text, action) {
  // inside an open modal dialog everything outside it is inert and hidden by the backdrop
  const host = els.dialog.open ? els.dialog : body;
  if (els.toast.parentNode !== host) host.append(els.toast);
  els.toast.replaceChildren(el('span', { text }));
  if (action) els.toast.append(el('button', { class: 'btn small', type: 'button', text: action.label, onclick: action.run }));
  els.toast.classList.toggle('has-action', Boolean(action));
  els.toast.classList.add('show');
  clearTimeout(toastTimer);
  if (!action) toastTimer = setTimeout(() => els.toast.classList.remove('show'), 2600);
}
function setStatus(text, mode = '') {
  els.status.textContent = text;
  els.status.dataset.mode = mode;
}

/** Bidi controls can make a payload read differently (e.g. "gnp.exe" shown as "exe.png"). */
const BIDI = /[‎‏‪-‮⁦-⁩]/g;
const visible = (s) => s.replace(BIDI, (c) => `⟦U+${c.codePointAt(0).toString(16).toUpperCase()}⟧`);

// ---------------------------------------------------------------- decoding engine
let worker = null;
let engineReady = null;
let offscreen = false;
let nextId = 1;
const pending = new Map();

function engineFailed(msg) {
  engineReady = null;
  worker?.terminate();
  worker = null;
  for (const p of pending.values()) p.reject(Object.assign(new Error(msg), { engine: true }));
  pending.clear();
}

function engine() {
  if (engineReady) return engineReady;
  engineReady = new Promise((resolve, reject) => {
    worker = new Worker(new URL(body.dataset.worker, document.baseURI));
    const failInit = (msg) => {
      engineFailed(msg);
      reject(Object.assign(new Error(msg), { engine: true }));
    };
    worker.onerror = (e) => failInit(e.message || 'worker error');
    worker.onmessage = (e) => {
      const m = e.data;
      if (m.type === 'ready') {
        offscreen = m.offscreen;
        worker.onmessage = onWorkerMessage;
        // a worker that dies later fails every request still waiting for it
        worker.onerror = (ev) => {
          engineFailed(ev.message || 'worker error');
          if (cam.stream) stopCamera(false);
          setStatus(M.errEngine, 'error');
        };
        resolve();
      } else if (m.type === 'error') {
        failInit(m.message);
      }
    };
    worker.postMessage({ type: 'init', wasmUrl: new URL(body.dataset.wasm, document.baseURI).href });
  });
  return engineReady;
}

function onWorkerMessage(e) {
  const m = e.data;
  const p = pending.get(m.id);
  if (!p) return;
  pending.delete(m.id);
  if (m.type === 'error') p.reject(Object.assign(new Error(m.message), { stage: m.stage, imageError: m.imageError }));
  else p.resolve(m);
}

function request(msg, transfer = []) {
  if (!worker) return Promise.reject(Object.assign(new Error('no engine'), { engine: true }));
  const id = nextId++;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject });
    worker.postMessage({ ...msg, id }, transfer);
  });
}

// ---------------------------------------------------------------- content types
function parseWifi(s) {
  // WIFI:T:WPA;S:name;P:pass;H:false;;   (\ escapes ; , : \ " in keys and values)
  const out = Object.create(null);
  let key = '';
  let val = '';
  let inKey = true;
  for (let i = 5; i < s.length; i++) {
    let c = s[i];
    const escaped = c === '\\' && i + 1 < s.length;
    if (escaped) c = s[++i];
    if (!escaped && inKey && c === ':') {
      inKey = false;
    } else if (!escaped && !inKey && c === ';') {
      if (key) out[key.toUpperCase()] = val;
      key = '';
      val = '';
      inKey = true;
    } else if (inKey) {
      key += c;
    } else {
      val += c;
    }
  }
  if (key && !inKey) out[key.toUpperCase()] = val;
  return out;
}

/** Links the app may open: only these schemes, never javascript:/data:/file: etc. */
const SAFE_SCHEMES = new Set(['http:', 'https:', 'mailto:', 'tel:', 'sms:']);
function safeUrl(s) {
  try {
    const u = new URL(String(s).trim());
    return SAFE_SCHEMES.has(u.protocol) ? u : null;
  } catch {
    return null;
  }
}

/** Fields of MECARD-style payloads (MATMSG:TO:x;SUB:y;BODY:z;;). */
function fields(s) {
  const out = Object.create(null);
  for (const m of s.slice(s.indexOf(':') + 1).matchAll(/([A-Z]+):((?:\\.|[^;])*)/gi)) {
    out[m[1].toUpperCase()] = m[2].replace(/\\(.)/g, '$1');
  }
  return out;
}

function classify(text) {
  const s = text.trim();
  const lower = s.toLowerCase();
  if (/^https?:\/\/\S+$/i.test(s)) {
    const u = safeUrl(s);
    if (u) return { type: 'url', url: u, action: M.open };
  }
  if (lower.startsWith('wifi:')) return { type: 'wifi', wifi: parseWifi(s), secret: true };
  if (lower.startsWith('mailto:')) return { type: 'email', url: safeUrl(s), action: M.sendMail };
  if (lower.startsWith('matmsg:')) {
    const f = fields(s);
    const u = safeUrl(`mailto:${f.TO || ''}`);
    if (u) {
      if (f.SUB) u.searchParams.set('subject', f.SUB);
      if (f.BODY) u.searchParams.set('body', f.BODY);
    }
    return { type: 'email', url: u, action: M.sendMail };
  }
  if (lower.startsWith('tel:')) {
    // * and # make USSD / MMI codes (e.g. call forwarding): never offer a call button
    let num = s.slice(4);
    try {
      num = decodeURIComponent(num);
    } catch {
      /* keep it as it is */
    }
    if (/[*#]/.test(num)) return { type: 'tel', warn: M.dangerousTel };
    return { type: 'tel', url: safeUrl(s), action: M.call };
  }
  if (lower.startsWith('smsto:') || lower.startsWith('sms:')) {
    const rest = s.slice(s.indexOf(':') + 1);
    const cut = lower.startsWith('smsto:') ? rest.indexOf(':') : -1;
    const num = (cut >= 0 ? rest.slice(0, cut) : rest).split('?')[0];
    if (/[*#]/.test(num)) return { type: 'sms', warn: M.dangerousTel };
    let u;
    if (lower.startsWith('sms:')) {
      u = safeUrl(s);
    } else {
      u = safeUrl(`sms:${num}`);
      if (u && cut >= 0) u.search = `?body=${encodeURIComponent(rest.slice(cut + 1))}`;
    }
    return { type: 'sms', url: u, action: M.sendSms };
  }
  const geo = /^geo:(-?\d+(?:\.\d+)?),(-?\d+(?:\.\d+)?)/i.exec(s);
  if (geo) {
    const lat = Number(geo[1]);
    const lon = Number(geo[2]);
    if (Math.abs(lat) <= 90 && Math.abs(lon) <= 180) {
      const u = new URL('https://www.openstreetmap.org/');
      u.searchParams.set('mlat', String(lat));
      u.searchParams.set('mlon', String(lon));
      u.hash = `map=16/${lat}/${lon}`;
      return { type: 'geo', url: u, action: M.openMap };
    }
  }
  if (lower.startsWith('begin:vcard') || lower.startsWith('mecard:')) return { type: 'contact' };
  if (lower.startsWith('otpauth://') || lower.startsWith('otpauth-migration://')) return { type: 'otp', secret: true };
  return { type: 'text' };
}

// ---------------------------------------------------------------- copy / share
async function copy(text) {
  let ok = false;
  try {
    await navigator.clipboard.writeText(text);
    ok = true;
  } catch {
    const ta = el('textarea', { class: 'sr-only', readonly: true });
    ta.value = text;
    (els.dialog.open ? els.dialog : body).append(ta);
    ta.select();
    try {
      ok = document.execCommand('copy');
    } catch {
      ok = false;
    }
    ta.remove();
  }
  toast(ok ? M.copied : M.copyFailed);
}

// ---------------------------------------------------------------- results dialog
const WIFI_SEC = { WPA: 'WPA/WPA2', WPA2: 'WPA2', WPA3: 'WPA3', SAE: 'WPA3', WEP: 'WEP', NOPASS: M.wifiNone, '': M.wifiNone };

function resultItem(r) {
  const info = classify(r.text);
  const actions = el('div', { class: 'actions' });
  if (!r.redacted) actions.append(el('button', { class: 'btn', type: 'button', text: M.copy, onclick: () => copy(r.text) }));
  if (navigator.share && !info.secret && !r.redacted) {
    actions.append(
      el('button', {
        class: 'btn',
        type: 'button',
        text: M.share,
        onclick: () => navigator.share(info.type === 'url' ? { url: info.url.href } : { text: r.text }).catch(() => {}),
      }),
    );
  }
  const details = [];
  if (info.url) {
    const isWeb = info.url.protocol === 'http:' || info.url.protocol === 'https:';
    actions.prepend(
      el('a', {
        class: 'btn primary',
        href: info.url.href,
        target: isWeb ? '_blank' : null,
        rel: 'noopener noreferrer nofollow',
        referrerpolicy: 'no-referrer',
        text: info.action || M.open,
      }),
    );
    if (isWeb) {
      details.push(
        el(
          'p',
          { class: 'host' },
          el('strong', { dir: 'ltr', text: info.url.hostname }),
          info.url.protocol === 'http:' ? el('span', { class: 'badge warn', text: 'HTTP' }) : null,
          el('span', { class: 'muted', text: ` — ${M.linkWarning}` }),
        ),
      );
    } else {
      let shown = info.url.href;
      try {
        shown = decodeURI(shown);
      } catch {
        /* keep the encoded form */
      }
      details.push(el('p', { class: 'host' }, el('strong', { dir: 'ltr', text: visible(shown) })));
    }
  }
  if (info.warn) details.push(el('p', { class: 'warn-text', text: info.warn }));
  if (info.type === 'wifi') {
    const w = info.wifi;
    const dl = el('dl', { class: 'kv' });
    const row = (k, v) => v && dl.append(el('dt', { text: k }), el('dd', { text: visible(v) }));
    row(M.wifiSsid, w.S);
    row(M.wifiSec, WIFI_SEC[(w.T || '').toUpperCase()] || w.T);
    if (!r.redacted) row(M.wifiPass, w.P);
    if (/^true$/i.test(w.H || '')) dl.append(el('dt', { text: M.wifiHidden }), el('dd', { text: '✓' }));
    details.push(dl);
    if (w.P && !r.redacted) actions.prepend(el('button', { class: 'btn primary', type: 'button', text: M.copyPass, onclick: () => copy(w.P) }));
  }
  if (info.secret && !r.redacted && r.live) details.push(el('p', { class: 'muted', text: M.notSaved }));
  return el(
    'article',
    { class: 'result-item' },
    el(
      'p',
      { class: 'badges' },
      el('span', { class: 'badge', text: M.types[info.type] }),
      el('span', { class: 'badge subtle', text: `${r.format === 'MicroQR' ? 'Micro QR M' : 'QR v'}${r.version}${r.ec ? ` · ${r.ec}` : ''}` }),
    ),
    el('p', { class: 'payload', dir: 'auto', text: visible(r.text) }),
    ...details,
    actions,
  );
}

function showResults(results) {
  cam.scanning = false; // nothing replaces what the user is looking at
  els.resultBody.replaceChildren(...results.map(resultItem));
  if (results.length > 1) els.resultBody.prepend(el('p', { class: 'muted', text: fmt(M.codeCount, { n: results.length }) }));
  if (!els.dialog.open) els.dialog.showModal();
}

els.dialog.addEventListener('click', (e) => {
  if (e.target === els.dialog || e.target.closest('[data-close]')) els.dialog.close();
});
els.dialog.addEventListener('close', () => {
  if (els.toast.parentNode !== body) body.append(els.toast);
  lastHit.t = Date.now();
  if (cam.stream) resumeScanning();
  else setStatus(M.idle);
});

// ---------------------------------------------------------------- history
const HISTORY_MAX = 50;
const TEXT_MAX = 8000;
function loadHistory() {
  const raw = store.get('history', []);
  if (!Array.isArray(raw)) return [];
  return raw
    .filter(
      (h) =>
        h &&
        typeof h === 'object' &&
        typeof h.text === 'string' &&
        h.text.length <= TEXT_MAX &&
        Number.isFinite(h.t) &&
        Math.abs(h.t) < 8.64e15,
    )
    .slice(0, HISTORY_MAX)
    .map((h) => ({
      text: h.text,
      format: h.format === 'MicroQR' ? 'MicroQR' : 'QR',
      version: Number.isInteger(h.version) ? h.version : 0,
      ec: typeof h.ec === 'string' ? h.ec.slice(0, 1) : '',
      t: h.t,
      redacted: h.redacted === true,
    }));
}
let history = loadHistory();
const timeFmt = new Intl.DateTimeFormat(LANG, { dateStyle: 'short', timeStyle: 'short' });

function renderHistory() {
  els.historyList.replaceChildren(
    ...history.map((h) =>
      el(
        'li',
        {},
        el(
          'button',
          { type: 'button', class: 'history-item', onclick: () => showResults([h]) },
          el('span', { class: 'history-text', dir: 'auto', text: visible(h.text) }),
          el('time', { datetime: new Date(h.t).toISOString(), text: timeFmt.format(h.t) }),
        ),
      ),
    ),
  );
  els.noHistory.hidden = history.length > 0;
  els.clearHistory.hidden = history.length === 0;
}

/**
 * The site shares its origin (github30.github.io) with other pages, so secrets are
 * never stored: Wi-Fi passwords are removed, OTP secrets are not kept at all.
 */
function remember(results) {
  for (const r of results) {
    const info = classify(r.text);
    if (info.type === 'otp') continue;
    let text = r.text;
    let redacted = false;
    if (info.type === 'wifi' && info.wifi.P) {
      text = text.replace(/(^WIFI:|;)(P:)((?:\\.|[^;])*)/i, '$1$2•••');
      redacted = true;
    }
    if (text.length > TEXT_MAX) continue;
    history = history.filter((h) => h.text !== text);
    history.unshift({ text, format: r.format, version: r.version, ec: r.ec, t: Date.now(), redacted });
  }
  history = history.slice(0, HISTORY_MAX);
  store.set('history', history);
  renderHistory();
}

els.clearHistory.addEventListener('click', () => {
  history = [];
  store.set('history', history);
  renderHistory();
});

// ---------------------------------------------------------------- feedback
let audio = null;
function unlockAudio() {
  if (!els.sound.checked) return;
  try {
    audio ||= new AudioContext();
    if (audio.state === 'suspended') audio.resume().catch(() => {});
  } catch {
    /* no audio */
  }
}
function beep() {
  navigator.vibrate?.(40);
  if (!els.sound.checked) return;
  try {
    audio ||= new AudioContext();
    if (audio.state === 'suspended') audio.resume().catch(() => {});
    const o = audio.createOscillator();
    const g = audio.createGain();
    o.frequency.value = 1320;
    g.gain.setValueAtTime(0.0001, audio.currentTime);
    g.gain.exponentialRampToValueAtTime(0.2, audio.currentTime + 0.01);
    g.gain.exponentialRampToValueAtTime(0.0001, audio.currentTime + 0.12);
    o.connect(g).connect(audio.destination);
    o.start();
    o.stop(audio.currentTime + 0.13);
  } catch {
    /* audio unavailable */
  }
}
// iOS keeps an AudioContext created outside a gesture suspended: resume on the first tap
document.addEventListener('pointerdown', unlockAudio, { once: true, capture: true });

// ---------------------------------------------------------------- overlay
const octx = els.overlay.getContext('2d');
function drawQuads(results, fw, fh) {
  const { clientWidth: cw, clientHeight: ch } = els.viewer;
  const dpr = Math.min(window.devicePixelRatio || 1, 2);
  if (els.overlay.width !== Math.round(cw * dpr) || els.overlay.height !== Math.round(ch * dpr)) {
    els.overlay.width = Math.round(cw * dpr);
    els.overlay.height = Math.round(ch * dpr);
  }
  octx.setTransform(1, 0, 0, 1, 0, 0);
  octx.clearRect(0, 0, els.overlay.width, els.overlay.height);
  if (!results.length || !fw) return;
  // the video is shown with object-fit: cover
  const s = Math.max(cw / fw, ch / fh);
  const ox = (cw - fw * s) / 2;
  const oy = (ch - fh * s) / 2;
  octx.setTransform(dpr, 0, 0, dpr, 0, 0);
  octx.lineWidth = 4;
  octx.lineJoin = 'round';
  octx.strokeStyle = '#34d399';
  octx.fillStyle = 'rgba(52, 211, 153, 0.18)';
  for (const r of results) {
    const c = r.corners;
    octx.beginPath();
    for (let k = 0; k < 4; k++) octx.lineTo(ox + c[2 * k] * s, oy + c[2 * k + 1] * s);
    octx.closePath();
    octx.fill();
    octx.stroke();
  }
}

// ---------------------------------------------------------------- camera
const cam = { stream: null, track: null, deviceId: null, devices: [], scanning: false, busy: false, misses: 0, token: 0 };
const savedDevice = store.get('device', null);
cam.deviceId = typeof savedDevice === 'string' ? savedDevice : null;
const grabCanvas = document.createElement('canvas');
const grabCtx = grabCanvas.getContext('2d', { willReadFrequently: true, alpha: false });
let lastHit = { text: '', t: 0 };

function cameraError(err) {
  const name = err && err.name;
  if (name === 'NotAllowedError' || name === 'SecurityError') return M.errDenied;
  if (name === 'NotFoundError' || name === 'OverconstrainedError') return M.errNoCamera;
  return M.errCamera;
}

function setStarting(on) {
  els.start.disabled = on;
  els.switchCam.disabled = on;
}

const superseded = () => Object.assign(new Error('superseded'), { superseded: true });

async function startCamera() {
  if (!window.isSecureContext) return setStatus(M.errInsecure, 'error');
  if (!navigator.mediaDevices?.getUserMedia) return setStatus(M.errNoCamera, 'error');
  releaseCamera();
  const token = ++cam.token; // a newer start or a stop supersedes this one
  const current = () => token === cam.token;
  setStatus(M.loading, 'busy');
  setStarting(true);
  const enginePromise = engine();
  enginePromise.catch(() => {}); // handled below; avoid an unhandled rejection meanwhile
  let stream = null;
  try {
    const video = {
      width: { ideal: 1920 },
      height: { ideal: 1080 },
      ...(cam.deviceId ? { deviceId: { exact: cam.deviceId } } : { facingMode: { ideal: 'environment' } }),
    };
    try {
      stream = await navigator.mediaDevices.getUserMedia({ video, audio: false });
    } catch (err) {
      if (!cam.deviceId || err.name !== 'OverconstrainedError') throw err;
      cam.deviceId = null; // the saved camera is gone
      stream = await navigator.mediaDevices.getUserMedia({ video: { facingMode: { ideal: 'environment' } }, audio: false });
    }
    if (!current()) throw superseded();
    cam.stream = stream;
    cam.track = stream.getVideoTracks()[0];
    cam.track.addEventListener('ended', () => {
      if (cam.stream === stream) {
        stopCamera(false);
        setStatus(M.cameraEnded, 'error');
      }
    });
    els.video.srcObject = stream;
    await els.video.play();
    if (!current()) throw superseded();
    store.set('granted', true);
    await setupTrackControls();
    await enginePromise;
    if (!current()) throw superseded();
    body.classList.add('live');
    els.stop.hidden = false;
    els.fullscreen.hidden = !document.fullscreenEnabled;
    if (document.activeElement === els.start || document.activeElement === body) els.stop.focus({ preventScroll: true });
    resumeScanning();
  } catch (err) {
    if (!current() || (err && err.superseded)) {
      // only release what this call acquired; a newer call owns cam.stream
      if (stream && cam.stream !== stream) for (const t of stream.getTracks()) t.stop();
      return;
    }
    stopCamera(false);
    setStatus(err && err.engine ? M.errEngine : cameraError(err), 'error');
  } finally {
    if (current()) setStarting(false);
  }
}

async function setupTrackControls() {
  const caps = cam.track.getCapabilities?.() || {};
  const settings = cam.track.getSettings?.() || {};
  if (settings.deviceId) cam.deviceId = settings.deviceId;
  els.torch.hidden = !caps.torch;
  els.torch.setAttribute('aria-pressed', 'false');
  els.torch.setAttribute('aria-label', M.torchOn);
  els.torch.title = M.torchOn;
  if (caps.zoom && caps.zoom.max > caps.zoom.min) {
    Object.assign(els.zoom, { min: caps.zoom.min, max: Math.min(caps.zoom.max, 10), step: caps.zoom.step || 0.1, value: settings.zoom || caps.zoom.min });
    els.zoomWrap.hidden = false;
  } else {
    els.zoomWrap.hidden = true;
  }
  if (caps.focusMode?.includes('continuous')) cam.track.applyConstraints({ advanced: [{ focusMode: 'continuous' }] }).catch(() => {});
  try {
    cam.devices = (await navigator.mediaDevices.enumerateDevices()).filter((d) => d.kind === 'videoinput');
  } catch {
    cam.devices = [];
  }
  els.switchCam.hidden = cam.devices.length < 2;
}

/** Stop the current stream (without cancelling a start in progress). */
function releaseCamera() {
  cam.scanning = false;
  cam.busy = false;
  if (cam.stream) for (const t of cam.stream.getTracks()) t.stop();
  cam.stream = null;
  cam.track = null;
  els.video.srcObject = null;
  body.classList.remove('live');
  for (const b of [els.torch, els.switchCam, els.zoomWrap, els.stop, els.fullscreen]) b.hidden = true;
  drawQuads([], 0, 0);
  if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
}

function stopCamera(resetStatus = true) {
  cam.token++; // cancels a start in progress
  setStarting(false);
  const hadFocus = els.viewer.contains(document.activeElement);
  releaseCamera();
  if (resetStatus) setStatus(M.idle);
  if (hadFocus) els.start.focus({ preventScroll: true });
}

function resumeScanning() {
  if (!cam.stream || cam.scanning || els.dialog.open) return;
  cam.scanning = true;
  cam.misses = 0;
  setStatus(M.scanning, 'live');
  scheduleFrame();
}

function scheduleFrame() {
  if (!cam.scanning) return;
  if (els.video.requestVideoFrameCallback) els.video.requestVideoFrameCallback(grabFrame);
  else requestAnimationFrame(grabFrame);
}

async function grabFrame() {
  if (!cam.scanning || cam.busy) return;
  const v = els.video;
  if (document.hidden || v.readyState < 2 || !v.videoWidth) return scheduleFrame();
  cam.busy = true;
  const stream = cam.stream;
  try {
    const w = v.videoWidth;
    const h = v.videoHeight;
    // every 8th frame without a result gets the slower fall-backs (tiny / damaged codes)
    const effort = cam.misses % 8 === 7 ? 1 : 0;
    let res;
    if (offscreen && window.createImageBitmap) {
      const bitmap = await createImageBitmap(v);
      res = await request({ type: 'frame', effort, bitmap }, [bitmap]);
    } else {
      if (grabCanvas.width !== w || grabCanvas.height !== h) Object.assign(grabCanvas, { width: w, height: h });
      grabCtx.drawImage(v, 0, 0, w, h);
      const data = grabCtx.getImageData(0, 0, w, h).data.buffer;
      res = await request({ type: 'frame', effort, data, width: w, height: h }, [data]);
    }
    if (cam.scanning && cam.stream === stream) onFrameResult(res);
  } catch (err) {
    if (!(err && err.engine)) console.warn('frame failed', err);
  } finally {
    if (cam.stream === stream) {
      cam.busy = false;
      scheduleFrame();
    }
  }
}

function onFrameResult(res) {
  drawQuads(res.results, res.width, res.height);
  if (!res.results.length) {
    cam.misses++;
    return;
  }
  cam.misses = 0;
  const now = Date.now();
  const key = res.results.map((r) => r.text).join('\n');
  // a code that was just reported is ignored until it has left the picture for a moment
  if (key === lastHit.text && now - lastHit.t < 1500) {
    lastHit.t = now;
    return;
  }
  lastHit = { text: key, t: now };
  beep();
  remember(res.results);
  if (els.continuous.checked) {
    const info = classify(res.results[0].text);
    toast(`${M.found}: ${info.secret ? M.types[info.type] : visible(res.results[0].text).slice(0, 60)}`);
    return;
  }
  setStatus(M.found, 'found');
  showResults(res.results.map((r) => ({ ...r, live: true })));
}

els.start.addEventListener('click', () => {
  unlockAudio();
  startCamera();
});
els.stop.addEventListener('click', () => stopCamera());
els.switchCam.addEventListener('click', () => {
  if (cam.devices.length < 2 || els.switchCam.disabled) return;
  const i = cam.devices.findIndex((d) => d.deviceId === cam.deviceId);
  cam.deviceId = cam.devices[(i + 1) % cam.devices.length].deviceId;
  store.set('device', cam.deviceId);
  startCamera();
});
els.torch.addEventListener('click', async () => {
  const on = els.torch.getAttribute('aria-pressed') !== 'true';
  try {
    await cam.track.applyConstraints({ advanced: [{ torch: on }] });
    els.torch.setAttribute('aria-pressed', String(on));
    els.torch.setAttribute('aria-label', on ? M.torchOff : M.torchOn);
    els.torch.title = on ? M.torchOff : M.torchOn;
  } catch {
    els.torch.hidden = true;
  }
});
els.zoom.addEventListener('input', () => {
  cam.track?.applyConstraints({ advanced: [{ zoom: Number(els.zoom.value) }] }).catch(() => {});
});
els.fullscreen.addEventListener('click', () => {
  if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
  else els.viewer.requestFullscreen({ navigationUI: 'hide' }).catch(() => {});
});
document.addEventListener('fullscreenchange', () => {
  const on = Boolean(document.fullscreenElement);
  els.fullscreen.setAttribute('aria-label', on ? M.exitFullscreen : M.fullscreen);
  els.fullscreen.title = on ? M.exitFullscreen : M.fullscreen;
});
document.addEventListener('visibilitychange', () => {
  if (document.hidden || !cam.stream) return;
  // iOS pauses the video (or ends the track) while the app is in the background
  if (cam.track && cam.track.readyState === 'ended') {
    startCamera();
    return;
  }
  if (els.video.paused) els.video.play().catch(() => {});
  if (cam.scanning) scheduleFrame();
});

// ---------------------------------------------------------------- images (file, drop, paste)
async function scanImage(blob) {
  if (!blob || (blob.type && !blob.type.startsWith('image/'))) return;
  const wasScanning = cam.scanning;
  cam.scanning = false;
  setStatus(M.reading, 'busy');
  try {
    await engine();
    let res;
    if (offscreen) {
      res = await request({ type: 'image', blob });
    } else {
      let bmp;
      try {
        bmp = await createImageBitmap(blob);
      } catch {
        throw Object.assign(new Error('decode'), { imageError: true });
      }
      const s = Math.min(1, 4096 / Math.max(bmp.width, bmp.height));
      const w = Math.max(1, Math.round(bmp.width * s));
      const h = Math.max(1, Math.round(bmp.height * s));
      Object.assign(grabCanvas, { width: w, height: h });
      grabCtx.drawImage(bmp, 0, 0, w, h);
      bmp.close();
      const data = grabCtx.getImageData(0, 0, w, h).data.buffer;
      res = await request({ type: 'frame', effort: 2, data, width: w, height: h }, [data]);
    }
    if (!res.results.length) {
      toast(M.noCode);
      restoreStatus(wasScanning);
      return;
    }
    beep();
    remember(res.results);
    setStatus(M.found, 'found');
    showResults(res.results.map((r) => ({ ...r, live: true })));
  } catch (err) {
    if (err && err.imageError) {
      toast(M.imageError);
      restoreStatus(wasScanning);
    } else {
      console.warn(err);
      setStatus(M.errEngine, 'error');
    }
  }
}

function restoreStatus(wasScanning) {
  if (!cam.stream) return setStatus(M.idle);
  if (wasScanning) resumeScanning();
  else setStatus(M.scanning, 'live');
}

for (const b of [els.pick, els.pick2]) b.addEventListener('click', () => els.file.click());
els.file.addEventListener('change', () => {
  scanImage(els.file.files[0]);
  els.file.value = '';
});
els.viewer.addEventListener('dragover', (e) => {
  e.preventDefault();
  els.viewer.classList.add('drag');
});
els.viewer.addEventListener('dragleave', () => els.viewer.classList.remove('drag'));
els.viewer.addEventListener('drop', (e) => {
  e.preventDefault();
  els.viewer.classList.remove('drag');
  scanImage([...(e.dataTransfer?.files || [])][0]);
});
document.addEventListener('paste', (e) => {
  const item = [...(e.clipboardData?.items || [])].find((i) => i.type.startsWith('image/'));
  if (item) scanImage(item.getAsFile());
});

// ---------------------------------------------------------------- settings, language, install
els.continuous.checked = store.get('continuous', false) === true;
els.sound.checked = store.get('sound', true) !== false;
els.continuous.addEventListener('change', () => store.set('continuous', els.continuous.checked));
els.sound.addEventListener('change', () => store.set('sound', els.sound.checked));

// language menu (a disclosure with links): close on outside click and Escape
const langMenu = $('.lang-menu');
for (const a of langMenu.querySelectorAll('a[hreflang]')) {
  a.addEventListener('click', () => store.set('lang', a.getAttribute('hreflang')));
}
document.addEventListener('click', (e) => {
  if (langMenu.open && !langMenu.contains(e.target)) langMenu.open = false;
});
langMenu.addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && langMenu.open) {
    langMenu.open = false;
    langMenu.querySelector('summary').focus();
  }
});

let installEvent = null;
window.addEventListener('beforeinstallprompt', (e) => {
  e.preventDefault();
  installEvent = e;
  els.install.hidden = false;
});
els.install.addEventListener('click', async () => {
  if (!installEvent) return;
  installEvent.prompt();
  await installEvent.userChoice.catch(() => {});
  installEvent = null;
  els.install.hidden = true;
});
window.addEventListener('appinstalled', () => {
  els.install.hidden = true;
});

// ---------------------------------------------------------------- start-up
renderHistory();

// Start the camera straight away when permission was granted before (no prompt).
(async () => {
  if (store.get('granted', false) !== true || !navigator.permissions) return;
  try {
    const p = await navigator.permissions.query({ name: 'camera' });
    if (p.state === 'granted' && !cam.stream && !els.start.disabled) startCamera();
  } catch {
    /* the camera permission name is not supported everywhere */
  }
})();

if ('serviceWorker' in navigator && window.isSecureContext) {
  window.addEventListener('load', () => {
    const hadController = Boolean(navigator.serviceWorker.controller);
    navigator.serviceWorker
      .register(new URL(body.dataset.sw, document.baseURI), { scope: new URL(body.dataset.scope, document.baseURI).pathname })
      .then((reg) => {
        // A new version waits until the user agrees: open tabs keep their own assets.
        const offer = (sw) => toast(M.updateReady, { label: M.reload, run: () => sw.postMessage({ type: 'skip-waiting' }) });
        if (reg.waiting && navigator.serviceWorker.controller) offer(reg.waiting);
        reg.addEventListener('updatefound', () => {
          const sw = reg.installing;
          sw?.addEventListener('statechange', () => {
            if (sw.state !== 'installed') return;
            if (navigator.serviceWorker.controller) offer(sw);
            else toast(M.offlineReady);
          });
        });
        let reloading = false;
        navigator.serviceWorker.addEventListener('controllerchange', () => {
          // the first install also changes the controller (clients.claim): no reload then
          if (reloading || !hadController) return;
          reloading = true;
          location.reload();
        });
      })
      .catch(() => {});
  });
}
