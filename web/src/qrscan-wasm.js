// Loader for qrscan.wasm (a WASI "reactor" built with clang, no Emscripten runtime).
// Works in browsers, workers and Node.

const enc = new TextDecoder();

/** Minimal WASI imports: the decoder only needs environment access and stderr. */
function wasiImports(getMemory) {
  const view = () => new DataView(getMemory().buffer);
  return {
    environ_get: () => 0,
    environ_sizes_get: (countPtr, sizePtr) => {
      view().setUint32(countPtr, 0, true);
      view().setUint32(sizePtr, 0, true);
      return 0;
    },
    fd_close: () => 0,
    fd_seek: () => 70, // ESPIPE
    fd_write: (fd, iovs, iovsLen, nwrittenPtr) => {
      let n = 0;
      const v = view();
      for (let i = 0; i < iovsLen; i++) n += v.getUint32(iovs + 8 * i + 4, true);
      v.setUint32(nwrittenPtr, n, true);
      return 0;
    },
    proc_exit: (code) => {
      throw new Error(`qrscan.wasm exited (${code})`);
    },
  };
}

/**
 * @param {BufferSource | Response | Promise<Response>} source
 * @returns {Promise<{decode(gray: Uint8Array, width: number, height: number, effort?: number): Array}>}
 */
export async function loadQrScan(source) {
  let memory;
  const imports = { wasi_snapshot_preview1: wasiImports(() => memory) };
  let instance;
  if (source instanceof ArrayBuffer || ArrayBuffer.isView(source)) {
    ({ instance } = await WebAssembly.instantiate(source, imports));
  } else {
    const res = await source;
    try {
      ({ instance } = await WebAssembly.instantiateStreaming(res.clone(), imports));
    } catch {
      ({ instance } = await WebAssembly.instantiate(await res.arrayBuffer(), imports));
    }
  }
  const ex = instance.exports;
  memory = ex.memory;
  ex._initialize();
  let buf = 0;
  let cap = 0;
  const reserve = (n) => {
    if (n > cap) {
      if (buf) ex.qs_free(buf);
      buf = ex.qs_alloc(n);
      if (!buf) throw new Error('qrscan.wasm: out of memory');
      cap = n;
    }
    return buf;
  };
  const result = (p) => {
    const bytes = new Uint8Array(memory.buffer, p); // view after any memory growth
    return JSON.parse(enc.decode(bytes.subarray(0, bytes.indexOf(0))));
  };
  const check = (w, h) => {
    if (!(Number.isInteger(w) && Number.isInteger(h) && w > 0 && h > 0 && w * h <= 64e6)) {
      throw new RangeError('qrscan: bad image size');
    }
  };
  return {
    /** Grey image (1 byte per pixel). effort: 0 fast, 1 normal, 2 thorough */
    decode(gray, width, height, effort = 0) {
      check(width, height);
      const n = width * height;
      if (gray.length < n) throw new RangeError('qrscan: buffer too small');
      const p = reserve(n);
      new Uint8Array(memory.buffer, p, n).set(gray.subarray(0, n));
      return result(ex.qs_decode(p, width, height, effort));
    },
    /** RGBA pixels as in ImageData.data. */
    decodeRGBA(rgba, width, height, effort = 0) {
      check(width, height);
      const n = width * height * 4;
      if (rgba.length < n) throw new RangeError('qrscan: buffer too small');
      const p = reserve(n);
      new Uint8Array(memory.buffer, p, n).set(rgba.subarray(0, n));
      return result(ex.qs_decode_rgba(p, width, height, effort));
    },
  };
}
