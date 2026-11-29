// QR scanner app: camera capture on the main thread, decoding in a worker (WebAssembly).
const $ = (sel) => document.querySelector(sel);
const body = document.body;
const { ui: M, lang: LANG } = JSON.parse($('#i18n').textContent);
const fmt = (s, vars = {}) => s.replace(/\{(\w+)\}/g, (_, k) => String(vars[k] ?? ''));

const els = {
  viewer: $('#viewer'),
  video: $('#video'),
  overlay: $('#overlay'),
  idle: $('#idle'),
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
  lang: $('#lang'),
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
let toastTimer = 0;
function toast(text) {
  els.toast.textContent = text;
  els.toast.classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => els.toast.classList.remove('show'), 2600);
}
function setStatus(text, mode = '') {
  els.status.textContent = text;
  els.status.dataset.mode = mode;
}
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

// ---------------------------------------------------------------- decoding engine
let worker = null;
let engineReady = null;
let offscreen = false;
let nextId = 1;
const pending = new Map();

function engine() {
  if (engineReady) return engineReady;
  engineReady = new Promise((resolve, reject) => {
    worker = new Worker(new URL(body.dataset.worker, document.baseURI));
    const fail = (msg) => {
      engineReady = null;
      worker?.terminate();
      worker = null;
      const err = new Error(msg);
      err.engine = true;
      reject(err);
    };
    worker.onerror = (e) => fail(e.message || 'worker error');
    worker.onmessage = (e) => {
      const m = e.data;
      if (m.type === 'ready') {
        offscreen = m.offscreen;
        worker.onmessage = onWorkerMessage;
        resolve();
      } else if (m.type === 'error') {
        fail(m.message);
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
  if (m.type === 'error') p.reject(new Error(m.message));
  else p.resolve(m);
}

function request(msg, transfer = []) {
  const id = nextId++;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject });
    worker.postMessage({ ...msg, id }, transfer);
  });
}

// ---------------------------------------------------------------- content types
function parseWifi(s) {
  // WIFI:T:WPA;S:name;P:pass;H:false;;   (\ escapes ; , : \ ")
  const out = {};
  let key = '';
  let val = '';
  let inKey = true;
  for (let i = 5; i < s.length; i++) {
    const c = s[i];
    if (c === '\\' && i + 1 < s.length) {
      val += s[++i];
    } else if (inKey && c === ':') {
      inKey = false;
    } else if (inKey) {
      key += c;
    } else if (c === ';') {
      if (key) out[key.toUpperCase()] = val;
      key = '';
      val = '';
      inKey = true;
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
    const u = new URL(s.trim());
    return SAFE_SCHEMES.has(u.protocol) ? u : null;
  } catch {
    return null;
  }
}

function classify(text) {
  const s = text.trim();
  const lower = s.toLowerCase();
  if (/^https?:\/\/\S+$/i.test(s)) {
    const u = safeUrl(s);
    if (u) return { type: 'url', url: u };
  }
  if (lower.startsWith('wifi:')) return { type: 'wifi', wifi: parseWifi(s) };
  if (lower.startsWith('mailto:') || lower.startsWith('matmsg:')) {
    const addr = lower.startsWith('matmsg:') ? (/TO:([^;]+)/i.exec(s) || [])[1] : null;
    const u = safeUrl(addr ? `mailto:${addr}` : s);
    return { type: 'email', url: u };
  }
  if (lower.startsWith('tel:')) return { type: 'tel', url: safeUrl(s) };
  if (lower.startsWith('smsto:') || lower.startsWith('sms:')) {
    const num = s.slice(s.indexOf(':') + 1).split(':')[0];
    return { type: 'sms', url: safeUrl(`sms:${num}`) };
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
      return { type: 'geo', url: u };
    }
  }
  if (lower.startsWith('begin:vcard') || lower.startsWith('mecard:')) return { type: 'contact' };
  if (lower.startsWith('otpauth://')) return { type: 'otp' };
  return { type: 'text' };
}

// ---------------------------------------------------------------- copy / share
async function copy(text) {
  try {
    await navigator.clipboard.writeText(text);
  } catch {
    const ta = el('textarea', { class: 'sr-only', readonly: true });
    ta.value = text;
    document.body.append(ta);
    ta.select();
    document.execCommand('copy');
    ta.remove();
  }
  toast(M.copied);
}

// ---------------------------------------------------------------- results dialog
function resultItem(r) {
  const info = classify(r.text);
  const actions = el('div', { class: 'actions' });
  actions.append(el('button', { class: 'btn', type: 'button', text: M.copy, onclick: () => copy(r.text) }));
  if (navigator.share) {
    actions.append(
      el('button', {
        class: 'btn',
        type: 'button',
        text: M.share,
        onclick: () => navigator.share(info.type === 'url' ? { url: info.url.href } : { text: r.text }).catch(() => {}),
      }),
    );
  }
  let detail = null;
  if (info.url) {
    const isWeb = info.url.protocol === 'http:' || info.url.protocol === 'https:';
    actions.prepend(
      el('a', {
        class: 'btn primary',
        href: info.url.href,
        target: isWeb ? '_blank' : null,
        rel: 'noopener noreferrer nofollow',
        referrerpolicy: 'no-referrer',
        text: M.open,
      }),
    );
    if (isWeb) {
      detail = el(
        'p',
        { class: 'host' },
        el('span', { class: info.url.protocol === 'https:' ? 'lock' : 'unlock', 'aria-hidden': 'true' }),
        el('strong', { text: info.url.hostname }),
        el('span', { class: 'muted', text: ` — ${M.linkWarning}` }),
      );
    }
  }
  if (info.type === 'wifi') {
    const w = info.wifi;
    const dl = el('dl', { class: 'kv' });
    const row = (k, v) => v && dl.append(el('dt', { text: k }), el('dd', { text: v }));
    row(M.wifiSsid, w.S);
    row(M.wifiSec, w.T || 'nopass');
    row(M.wifiPass, w.P);
    detail = dl;
    if (w.P) actions.prepend(el('button', { class: 'btn primary', type: 'button', text: M.copyPass, onclick: () => copy(w.P) }));
  }
  return el(
    'article',
    { class: 'result-item' },
    el(
      'p',
      { class: 'badges' },
      el('span', { class: 'badge', text: M.types[info.type] }),
      el('span', { class: 'badge subtle', text: `${r.format === 'MicroQR' ? 'Micro QR M' : 'QR v'}${r.version}${r.ec ? ` · ${r.ec}` : ''}` }),
    ),
    el('p', { class: 'payload', dir: 'auto', text: r.text }),
    detail,
    actions,
  );
}

function showResults(results) {
  els.resultBody.replaceChildren(...results.map(resultItem));
  if (results.length > 1) els.resultBody.prepend(el('p', { class: 'muted', text: fmt(M.codeCount, { n: results.length }) }));
  if (!els.dialog.open) els.dialog.showModal();
}

els.dialog.addEventListener('click', (e) => {
  if (e.target === els.dialog || e.target.closest('[data-close]')) els.dialog.close();
});
els.dialog.addEventListener('close', () => {
  lastHit.t = Date.now();
  if (cam.stream) resumeScanning();
});

// ---------------------------------------------------------------- history
const HISTORY_MAX = 50;
let history = store.get('history', []);
if (!Array.isArray(history)) history = [];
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
          el('span', { class: 'history-text', dir: 'auto', text: h.text }),
          el('time', { datetime: new Date(h.t).toISOString(), text: timeFmt.format(h.t) }),
        ),
      ),
    ),
  );
  els.noHistory.hidden = history.length > 0;
  els.clearHistory.hidden = history.length === 0;
}

function remember(results) {
  for (const r of results) {
    history = history.filter((h) => h.text !== r.text);
    history.unshift({ text: r.text, format: r.format, version: r.version, ec: r.ec, t: Date.now() });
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
function beep() {
  if (!els.sound.checked) return;
  try {
    audio ||= new AudioContext();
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
  navigator.vibrate?.(40);
}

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
const cam = { stream: null, track: null, deviceId: store.get('device', null), devices: [], scanning: false, busy: false, misses: 0 };
const grabCanvas = document.createElement('canvas');
const grabCtx = grabCanvas.getContext('2d', { willReadFrequently: true, alpha: false });
let lastHit = { text: '', t: 0 };

function cameraError(err) {
  const name = err && err.name;
  if (name === 'NotAllowedError' || name === 'SecurityError') return M.errDenied;
  if (name === 'NotFoundError' || name === 'OverconstrainedError') return M.errNoCamera;
  return M.errCamera;
}

async function startCamera() {
  if (!window.isSecureContext) return setStatus(M.errInsecure, 'error');
  if (!navigator.mediaDevices?.getUserMedia) return setStatus(M.errNoCamera, 'error');
  stopCamera(false);
  setStatus(M.loading, 'busy');
  els.start.disabled = true;
  const enginePromise = engine();
  try {
    const video = {
      width: { ideal: 1920 },
      height: { ideal: 1080 },
      ...(cam.deviceId ? { deviceId: { exact: cam.deviceId } } : { facingMode: { ideal: 'environment' } }),
    };
    let stream;
    try {
      stream = await navigator.mediaDevices.getUserMedia({ video, audio: false });
    } catch (err) {
      if (!cam.deviceId || err.name !== 'OverconstrainedError') throw err;
      cam.deviceId = null; // the saved camera is gone
      stream = await navigator.mediaDevices.getUserMedia({ video: { facingMode: { ideal: 'environment' } }, audio: false });
    }
    cam.stream = stream;
    cam.track = stream.getVideoTracks()[0];
    els.video.srcObject = stream;
    await els.video.play();
    store.set('granted', true);
    await setupTrackControls();
    await enginePromise;
    body.classList.add('live');
    els.stop.hidden = false;
    els.fullscreen.hidden = !document.fullscreenEnabled;
    resumeScanning();
  } catch (err) {
    stopCamera(false);
    setStatus(err && err.engine ? M.errEngine : cameraError(err), 'error');
  } finally {
    els.start.disabled = false;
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

function stopCamera(resetStatus = true) {
  cam.scanning = false;
  if (cam.stream) for (const t of cam.stream.getTracks()) t.stop();
  cam.stream = null;
  cam.track = null;
  els.video.srcObject = null;
  body.classList.remove('live');
  for (const b of [els.torch, els.switchCam, els.zoomWrap, els.stop, els.fullscreen]) b.hidden = true;
  drawQuads([], 0, 0);
  if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
  if (resetStatus) setStatus(M.idle);
}

function resumeScanning() {
  if (!cam.stream || cam.scanning) return;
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
    if (!cam.scanning) return;
    onFrameResult(res);
  } catch (err) {
    console.warn('frame failed', err);
  } finally {
    cam.busy = false;
    scheduleFrame();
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
  if (els.continuous.checked) {
    beep();
    remember(res.results);
    toast(`${M.found}: ${res.results[0].text.slice(0, 60)}`);
    return;
  }
  cam.scanning = false;
  beep();
  remember(res.results);
  setStatus(M.found, 'found');
  showResults(res.results);
}

els.start.addEventListener('click', () => {
  // unlock audio inside the user gesture (iOS)
  if (els.sound.checked && !audio) {
    try {
      audio = new AudioContext();
    } catch {
      /* no audio */
    }
  }
  startCamera();
});
els.stop.addEventListener('click', () => stopCamera());
els.switchCam.addEventListener('click', () => {
  if (cam.devices.length < 2) return;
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
  if (!document.hidden && cam.scanning) scheduleFrame();
});

// ---------------------------------------------------------------- images (file, drop, paste)
async function scanImage(blob) {
  if (!blob || !blob.type.startsWith('image/')) return;
  setStatus(M.loading, 'busy');
  try {
    await engine();
    let res;
    if (offscreen) {
      res = await request({ type: 'image', blob });
    } else {
      const bmp = await createImageBitmap(blob);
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
      setStatus(cam.stream ? M.scanning : M.idle, cam.stream ? 'live' : '');
      toast(M.noCode);
      return;
    }
    cam.scanning = false;
    beep();
    remember(res.results);
    setStatus(M.found, 'found');
    showResults(res.results);
  } catch (err) {
    console.warn(err);
    setStatus(M.errEngine, 'error');
  }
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
  scanImage([...(e.dataTransfer?.files || [])].find((f) => f.type.startsWith('image/')));
});
document.addEventListener('paste', (e) => {
  const item = [...(e.clipboardData?.items || [])].find((i) => i.type.startsWith('image/'));
  if (item) scanImage(item.getAsFile());
});

// ---------------------------------------------------------------- settings, language, install
els.continuous.checked = store.get('continuous', false);
els.sound.checked = store.get('sound', true);
els.continuous.addEventListener('change', () => store.set('continuous', els.continuous.checked));
els.sound.addEventListener('change', () => store.set('sound', els.sound.checked));

els.lang.addEventListener('change', () => {
  store.set('lang', els.lang.selectedOptions[0].lang);
  location.href = els.lang.value;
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
  if (!store.get('granted', false) || !navigator.permissions) return;
  try {
    const p = await navigator.permissions.query({ name: 'camera' });
    if (p.state === 'granted') startCamera();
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
        reg.addEventListener('updatefound', () => {
          const sw = reg.installing;
          sw?.addEventListener('statechange', () => {
            if (sw.state === 'activated') toast(hadController ? M.updateReady : M.offlineReady);
          });
        });
      })
      .catch(() => {});
  });
}
