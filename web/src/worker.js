// Decoding worker. build.mjs prepends qrscan-wasm.js (loadQrScan) to this file.
//
// Messages in:
//   { type: 'init', wasmUrl }
//   { type: 'frame', id, effort, bitmap }                 ImageBitmap (needs OffscreenCanvas)
//   { type: 'frame', id, effort, data, width, height }    RGBA ArrayBuffer
//   { type: 'image', id, blob }                           image file (thorough effort)
// Messages out:
//   { type: 'ready', offscreen } | { type: 'result', id, results, width, height, ms }
//   { type: 'error', id, stage, message }
/* global loadQrScan */

const MAX_IMAGE_SIDE = 4096; // larger photos are scaled down (the decoder uses a pyramid anyway)
let engine = null;
let wasmUrl = '';
let canvas = null;
let ctx = null;

function pixels(source, width, height) {
  if (!canvas) {
    canvas = new OffscreenCanvas(width, height);
    ctx = canvas.getContext('2d', { willReadFrequently: true, alpha: false });
  }
  if (canvas.width !== width || canvas.height !== height) {
    canvas.width = width;
    canvas.height = height;
  }
  ctx.drawImage(source, 0, 0, width, height);
  return ctx.getImageData(0, 0, width, height).data;
}

function scaleFor(w, h) {
  const s = Math.min(1, MAX_IMAGE_SIDE / Math.max(w, h));
  return [Math.max(1, Math.round(w * s)), Math.max(1, Math.round(h * s))];
}

self.onmessage = async (e) => {
  const m = e.data || {};
  try {
    if (m.type === 'init') {
      wasmUrl = m.wasmUrl;
      if (!engine) engine = await loadQrScan(fetch(wasmUrl));
      self.postMessage({ type: 'ready', offscreen: typeof OffscreenCanvas !== 'undefined' });
      return;
    }
    // after a trap (e.g. out of memory) the module state is unreliable: start afresh
    if (!engine && wasmUrl) engine = await loadQrScan(fetch(wasmUrl));
    if (!engine) throw new Error('engine not ready');
    if (m.type === 'frame') {
      let rgba;
      let width = m.width;
      let height = m.height;
      if (m.bitmap) {
        width = m.bitmap.width;
        height = m.bitmap.height;
        rgba = pixels(m.bitmap, width, height);
        m.bitmap.close();
      } else {
        rgba = new Uint8Array(m.data);
      }
      const t0 = performance.now();
      const results = engine.decodeRGBA(rgba, width, height, m.effort | 0);
      self.postMessage({ type: 'result', id: m.id, results, width, height, ms: performance.now() - t0 });
    } else if (m.type === 'image') {
      // createImageBitmap applies the EXIF orientation, as a viewer would show the photo
      let bmp;
      try {
        bmp = await createImageBitmap(m.blob);
      } catch (err) {
        self.postMessage({ type: 'error', id: m.id, stage: 'image', imageError: true, message: String(err) });
        return;
      }
      const [width, height] = scaleFor(bmp.width, bmp.height);
      const rgba = pixels(bmp, width, height);
      bmp.close();
      const t0 = performance.now();
      const results = engine.decodeRGBA(rgba, width, height, 2);
      self.postMessage({ type: 'result', id: m.id, results, width, height, ms: performance.now() - t0 });
    }
  } catch (err) {
    if (err instanceof WebAssembly.RuntimeError) engine = null;
    self.postMessage({ type: 'error', id: m.id, stage: m.type, message: String((err && err.message) || err) });
  }
};
