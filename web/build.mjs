#!/usr/bin/env node
// Static site generator for the QR scanner web app (no dependencies).
//
//   node web/build.mjs [--out web/dist] [--site https://example.github.io/repo/]
//
// Inputs:  web/i18n/*.json, web/src/*, web/public/* (icons, qrscan.wasm built by
//          web/wasm/build.sh)
// Output:  one static page per language (ja at the root, others in /<lang>/),
//          fingerprinted assets, per-language web app manifests, a service worker,
//          sitemap.xml, robots.txt, llms.txt and 404.html.
import { createHash } from 'node:crypto';
import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const args = process.argv.slice(2);
const opt = (name, def) => {
  const i = args.indexOf(name);
  return i >= 0 ? args[i + 1] : def;
};
const OUT = opt('--out', join(HERE, 'dist'));
const SITE = opt('--site', process.env.SITE_URL || 'https://github30.github.io/opus55-qr-scan/').replace(/\/?$/, '/');
const REPO = 'https://github.com/GitHub30/opus55-qr-scan';

const LANGS = ['ja', 'en', 'zh', 'ko', 'vi'];
const DEFAULT_LANG = 'ja';
const T = Object.fromEntries(LANGS.map((l) => [l, JSON.parse(readFileSync(join(HERE, 'i18n', `${l}.json`), 'utf8'))]));
const dirOf = (l) => (l === DEFAULT_LANG ? '' : `${l}/`); // path relative to the site root
const absUrl = (l) => SITE + dirOf(l);

const esc = (s) =>
  String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
// JSON inside <script>: neutralise "</script>" and HTML comment openers
const jsonScript = (v) => JSON.stringify(v).replace(/</g, '\\u003c').replace(/>/g, '\\u003e').replace(/&/g, '\\u0026');
const hash = (buf) => createHash('sha256').update(buf).digest('hex').slice(0, 10);

rmSync(OUT, { recursive: true, force: true });
mkdirSync(join(OUT, 'assets'), { recursive: true });

// ---- public files (icons, wasm, ...) copied as they are
const PUBLIC = join(HERE, 'public');
if (!existsSync(join(PUBLIC, 'qrscan.wasm'))) {
  console.error('web/public/qrscan.wasm is missing: run web/wasm/build.sh first');
  process.exit(1);
}
cpSync(PUBLIC, OUT, { recursive: true });

// ---- fingerprinted assets
function emit(name, ext, content) {
  const file = `assets/${name}.${hash(content)}.${ext}`;
  writeFileSync(join(OUT, file), content);
  return file;
}
const wasmFile = emit('qrscan', 'wasm', readFileSync(join(PUBLIC, 'qrscan.wasm')));
rmSync(join(OUT, 'qrscan.wasm'));
// the worker is a classic script: the loader module is inlined without its export
const loader = readFileSync(join(HERE, 'src', 'qrscan-wasm.js'), 'utf8').replace(/^export /gm, '');
const workerFile = emit('worker', 'js', `${loader}\n${readFileSync(join(HERE, 'src', 'worker.js'), 'utf8')}`);
const cssFile = emit('style', 'css', readFileSync(join(HERE, 'src', 'style.css')));
const appFile = emit('app', 'js', readFileSync(join(HERE, 'src', 'app.js')));

// ---- per-language manifests
for (const l of LANGS) {
  const m = T[l].meta;
  const manifest = {
    id: new URL(SITE).pathname, // unique on the shared github.io origin
    name: m.appName,
    short_name: m.shortName,
    description: m.description,
    lang: m.htmlLang,
    dir: 'ltr',
    start_url: `./${dirOf(l)}?source=pwa`,
    scope: './',
    display: 'fullscreen',
    display_override: ['fullscreen', 'standalone'],
    orientation: 'any',
    background_color: '#0b1020',
    theme_color: '#0b1020',
    categories: ['utilities', 'productivity'],
    icons: [
      { src: 'icons/icon-192.png', sizes: '192x192', type: 'image/png', purpose: 'any' },
      { src: 'icons/icon-512.png', sizes: '512x512', type: 'image/png', purpose: 'any' },
      { src: 'icons/maskable-512.png', sizes: '512x512', type: 'image/png', purpose: 'maskable' },
      { src: 'icons/icon.svg', sizes: 'any', type: 'image/svg+xml', purpose: 'any' },
    ],
    screenshots: existsSync(join(PUBLIC, 'screenshots'))
      ? [
          { src: 'screenshots/narrow.png', sizes: '1080x1920', type: 'image/png', form_factor: 'narrow', label: m.appName },
          { src: 'screenshots/wide.png', sizes: '1920x1080', type: 'image/png', form_factor: 'wide', label: m.appName },
        ]
      : undefined,
  };
  writeFileSync(join(OUT, `manifest.${l}.webmanifest`), JSON.stringify(manifest, null, 1));
}

// ---- pages
const ICON = `<svg class="logo" viewBox="0 0 64 64" aria-hidden="true" focusable="false"><rect width="64" height="64" rx="16" fill="url(#lg)"/><defs><linearGradient id="lg" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#4f8cff"/><stop offset="1" stop-color="#8b5cf6"/></linearGradient></defs><path d="M14 24v-6a4 4 0 0 1 4-4h6M40 14h6a4 4 0 0 1 4 4v6M50 40v6a4 4 0 0 1-4 4h-6M24 50h-6a4 4 0 0 1-4-4v-6" fill="none" stroke="#fff" stroke-width="4" stroke-linecap="round"/><path d="M23 23h7v7h-7zM34 23h7v7h-7zM23 34h7v7h-7zM35 35h3v3h-3zM39 39h3v3h-3zM35 40h2v2h-2zM40 34h2v2h-2z" fill="#fff"/></svg>`;

const svgIcon = (d) => `<svg viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="${d}"/></svg>`;
const I = {
  torch: svgIcon('M9 2h6l-1 5h3l-7 15 1-10H8z'),
  switch: svgIcon('M4 7h11l-3-3m3 3-3 3M20 17H9l3 3m-3-3 3-3'),
  image: svgIcon('M4 5h16v14H4zM4 15l4-4 4 4 3-3 5 5M15 9.5a1 1 0 1 0 0-.01'),
  full: svgIcon('M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5'),
  stop: svgIcon('M7 7h10v10H7z'),
  globe: svgIcon('M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18zm-9 9h18M12 3c2.5 2.6 3.8 5.6 3.8 9s-1.3 6.4-3.8 9c-2.5-2.6-3.8-5.6-3.8-9S9.5 5.6 12 3z'),
  download: svgIcon('M12 4v11m0 0-4-4m4 4 4-4M5 19h14'),
};

function page(l) {
  const { meta: m, ui: u, content: c } = T[l];
  const base = l === DEFAULT_LANG ? './' : '../';
  const url = absUrl(l);
  const alternates = LANGS.map(
    (x) => `<link rel="alternate" hreflang="${T[x].meta.htmlLang}" href="${absUrl(x)}">`,
  ).join('\n  ');
  const ld = {
    '@context': 'https://schema.org',
    '@graph': [
      {
        '@type': 'WebApplication',
        '@id': `${url}#app`,
        name: m.appName,
        alternateName: ['QR Scanner', 'qrscan'],
        url,
        description: m.description,
        inLanguage: m.htmlLang,
        applicationCategory: 'UtilitiesApplication',
        operatingSystem: 'Any (web browser)',
        browserRequirements: 'Requires JavaScript, WebAssembly and a camera (HTTPS).',
        isAccessibleForFree: true,
        offers: { '@type': 'Offer', price: '0', priceCurrency: 'USD' },
        featureList: c.features.map((f) => `${f.t}: ${f.d}`),
        image: `${SITE}og.png`,
        screenshot: `${SITE}screenshots/narrow.png`,
        softwareHelp: { '@type': 'CreativeWork', url: `${url}#howto` },
        codeRepository: REPO,
        availableLanguage: LANGS.map((x) => T[x].meta.htmlLang),
      },
      {
        '@type': 'WebPage',
        '@id': `${url}#page`,
        url,
        name: m.title,
        description: m.description,
        inLanguage: m.htmlLang,
        isPartOf: { '@type': 'WebSite', '@id': `${SITE}#site`, name: m.appName, url: SITE },
        mainEntity: { '@id': `${url}#app` },
        primaryImageOfPage: `${SITE}og.png`,
      },
      {
        '@type': 'HowTo',
        '@id': `${url}#howto`,
        name: c.howTitle,
        inLanguage: m.htmlLang,
        step: c.steps.map((s, i) => ({ '@type': 'HowToStep', position: i + 1, text: s })),
      },
      {
        '@type': 'FAQPage',
        '@id': `${url}#faq`,
        inLanguage: m.htmlLang,
        mainEntity: c.faq.map((f) => ({
          '@type': 'Question',
          name: f.q,
          acceptedAnswer: { '@type': 'Answer', text: f.a },
        })),
      },
    ],
  };
  // When the user opens the app, these strings drive the dynamic parts.
  const runtime = { lang: m.htmlLang, ui: u, base };
  const langItems = LANGS.map(
    (x) =>
      `<li><a href="${base}${dirOf(x)}" hreflang="${T[x].meta.htmlLang}" lang="${T[x].meta.htmlLang}"${x === l ? ' aria-current="true"' : ''}>${esc(T[x].meta.langName)}</a></li>`,
  ).join('');
  const langLinks = LANGS.map(
    (x) =>
      `<li><a href="${base}${dirOf(x)}" hreflang="${T[x].meta.htmlLang}" lang="${T[x].meta.htmlLang}"${x === l ? ' aria-current="page"' : ''}>${esc(T[x].meta.langName)}</a></li>`,
  ).join('');
  const csp = [
    "default-src 'self'",
    "script-src 'self' 'wasm-unsafe-eval'",
    "style-src 'self'",
    "img-src 'self' data: blob:",
    "media-src 'self' blob: mediastream:",
    "connect-src 'self'",
    "worker-src 'self'",
    "manifest-src 'self'",
    "object-src 'none'",
    "base-uri 'none'",
    "form-action 'none'",
  ].join('; ');

  return `<!doctype html>
<html lang="${m.htmlLang}" dir="ltr">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
  <meta http-equiv="Content-Security-Policy" content="${csp}">
  <meta name="referrer" content="strict-origin-when-cross-origin">
  <title>${esc(m.title)}</title>
  <meta name="description" content="${esc(m.description)}">
  <meta name="robots" content="index, follow, max-image-preview:large">
  <link rel="canonical" href="${url}">
  ${alternates}
  <link rel="alternate" hreflang="x-default" href="${absUrl(DEFAULT_LANG)}">
  <meta name="color-scheme" content="dark light">
  <meta name="theme-color" content="#0b1020">
  <link rel="manifest" href="${base}manifest.${l}.webmanifest">
  <link rel="icon" href="${base}icons/icon.svg" type="image/svg+xml">
  <link rel="icon" href="${base}icons/favicon-32.png" sizes="32x32" type="image/png">
  <link rel="apple-touch-icon" href="${base}icons/apple-touch-icon.png">
  <meta name="mobile-web-app-capable" content="yes">
  <meta name="apple-mobile-web-app-capable" content="yes">
  <meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
  <meta name="apple-mobile-web-app-title" content="${esc(m.shortName)}">
  <meta name="application-name" content="${esc(m.appName)}">
  <meta property="og:type" content="website">
  <meta property="og:site_name" content="${esc(m.appName)}">
  <meta property="og:title" content="${esc(m.title)}">
  <meta property="og:description" content="${esc(m.description)}">
  <meta property="og:url" content="${url}">
  <meta property="og:image" content="${SITE}og.png">
  <meta property="og:image:type" content="image/png">
  <meta property="og:image:width" content="1200">
  <meta property="og:image:height" content="630">
  <meta property="og:image:alt" content="${esc(m.ogAlt)}">
  <meta property="og:locale" content="${m.ogLocale}">
  ${LANGS.filter((x) => x !== l).map((x) => `<meta property="og:locale:alternate" content="${T[x].meta.ogLocale}">`).join('\n  ')}
  <meta name="twitter:card" content="summary_large_image">
  <meta name="twitter:title" content="${esc(m.title)}">
  <meta name="twitter:description" content="${esc(m.description)}">
  <meta name="twitter:image" content="${SITE}og.png">
  <meta name="twitter:image:alt" content="${esc(m.ogAlt)}">
  <link rel="stylesheet" href="${base}${cssFile}">
  <link rel="modulepreload" href="${base}${appFile}">
  <link rel="help" href="${base}llms.txt" type="text/plain" title="llms.txt">
  <script type="application/ld+json">${jsonScript(ld)}</script>
</head>
<body data-worker="${base}${workerFile}" data-wasm="${base}${wasmFile}" data-sw="${base}sw.js" data-scope="${base}">
  <a class="skip" href="#viewer">${esc(u.skip)}</a>
  <header class="topbar">
    <a class="brand" href="${base}${dirOf(l)}">${ICON}<span>${esc(m.appName)}</span></a>
    <div class="topbar-actions">
      <button id="install" class="btn ghost" type="button" hidden aria-label="${esc(u.install)}" title="${esc(u.install)}">${I.download}<span>${esc(u.install)}</span></button>
      <details class="lang-menu">
        <summary aria-label="${esc(u.langLabel)}: ${esc(m.langName)}">${I.globe}<span>${esc(m.langName)}</span></summary>
        <ul>${langItems}</ul>
      </details>
    </div>
  </header>

  <main id="main">
    <section class="scanner" aria-labelledby="title">
      <div class="intro">
        <h1 id="title">${esc(c.h1)}</h1>
        <p class="tagline">${esc(m.description.split(/(?<=[。.])\s*/)[0])}</p>
      </div>
      <div class="viewer" id="viewer" tabindex="-1">
        <video id="video" playsinline muted disablepictureinpicture aria-hidden="true"></video>
        <canvas id="overlay" aria-hidden="true"></canvas>
        <div class="frame" aria-hidden="true"><i></i><i></i><i></i><i></i><b></b></div>
        <div class="idle" id="idle">
          <button id="start" class="btn primary big" type="button">${esc(u.start)}</button>
          <p class="hint">${esc(u.hint)}</p>
        </div>
        <p class="status" id="status" role="status" aria-live="polite">${esc(u.idle)}</p>
        <div class="dropzone" aria-hidden="true"><span>${esc(u.dropHere)}</span></div>
        <div class="controls" role="toolbar" aria-label="${esc(m.appName)}">
          <button id="torch" class="icon-btn" type="button" aria-pressed="false" hidden aria-label="${esc(u.torchOn)}" title="${esc(u.torchOn)}">${I.torch}</button>
          <button id="switch" class="icon-btn" type="button" hidden aria-label="${esc(u.switchCam)}" title="${esc(u.switchCam)}">${I.switch}</button>
          <label id="zoom-wrap" class="zoom" hidden><span class="sr-only">${esc(u.zoom)}</span><input id="zoom" type="range" min="1" max="1" step="0.1" value="1"></label>
          <button id="pick" class="icon-btn" type="button" aria-label="${esc(u.fromImage)}" title="${esc(u.fromImage)}">${I.image}</button>
          <button id="fullscreen" class="icon-btn" type="button" aria-label="${esc(u.fullscreen)}" title="${esc(u.fullscreen)}" hidden>${I.full}</button>
          <button id="stop" class="icon-btn" type="button" aria-label="${esc(u.stop)}" title="${esc(u.stop)}" hidden>${I.stop}</button>
        </div>
      </div>
      <div class="options">
        <label class="switch"><input id="opt-continuous" type="checkbox"><span>${esc(u.continuous)}</span></label>
        <label class="switch"><input id="opt-sound" type="checkbox" checked><span>${esc(u.sound)}</span></label>
        <button id="pick2" class="btn ghost" type="button">${I.image}<span>${esc(u.fromImage)}</span></button>
      </div>
      <input id="file" type="file" accept="image/*" hidden>
    </section>

    <section class="card history" aria-labelledby="history-h">
      <div class="card-head">
        <h2 id="history-h">${esc(u.historyTitle)}</h2>
        <button id="clear-history" class="btn ghost small" type="button" hidden>${esc(u.clearHistory)}</button>
      </div>
      <p id="no-history" class="muted">${esc(u.noHistory)}</p>
      <ul id="history-list" class="history-list"></ul>
    </section>

    <section class="card about" aria-labelledby="features-h">
      <h2 id="features-h">${esc(c.featuresTitle)}</h2>
      <p class="lead">${esc(c.lead)}</p>
      <ul class="features">
        ${c.features.map((f) => `<li><h3>${esc(f.t)}</h3><p>${esc(f.d)}</p></li>`).join('\n        ')}
      </ul>
    </section>

    <section class="card" id="howto" aria-labelledby="howto-h">
      <h2 id="howto-h">${esc(c.howTitle)}</h2>
      <ol class="steps">
        ${c.steps.map((s) => `<li>${esc(s)}</li>`).join('\n        ')}
      </ol>
    </section>

    <section class="card" id="faq" aria-labelledby="faq-h">
      <h2 id="faq-h">${esc(c.faqTitle)}</h2>
      ${c.faq.map((f) => `<details><summary>${esc(f.q)}</summary><p>${esc(f.a)}</p></details>`).join('\n      ')}
    </section>
  </main>

  <footer class="footer">
    <p>${esc(c.footer)}</p>
    <nav aria-label="${esc(c.otherLangs)}"><ul class="langs">${langLinks}</ul></nav>
    <p><a href="${REPO}" rel="noopener">${esc(c.source)}</a> · <a href="${base}llms.txt" type="text/plain">llms.txt</a></p>
  </footer>

  <dialog id="result" class="sheet" aria-labelledby="result-h">
    <div class="sheet-head">
      <h2 id="result-h">${esc(u.resultTitle)}</h2>
      <button class="icon-btn close" type="button" data-close aria-label="${esc(u.close)}" title="${esc(u.close)}">${svgIcon('M6 6l12 12M18 6 6 18')}</button>
    </div>
    <div id="result-body" class="sheet-body"></div>
    <div class="sheet-foot"><button class="btn" type="button" data-close>${esc(u.scanAgain)}</button></div>
  </dialog>
  <div id="toast" class="toast" role="status" aria-live="polite"></div>

  <script type="application/json" id="i18n">${jsonScript(runtime)}</script>
  <script type="module" src="${base}${appFile}"></script>
</body>
</html>
`;
}

for (const l of LANGS) {
  mkdirSync(join(OUT, dirOf(l)), { recursive: true });
  writeFileSync(join(OUT, dirOf(l), 'index.html'), page(l));
}

// ---- 404 (GitHub Pages serves it for unknown paths; links are absolute)
writeFileSync(
  join(OUT, '404.html'),
  `<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>404 — QR Scanner</title><meta name="robots" content="noindex"><link rel="stylesheet" href="${SITE}${cssFile}"></head>
<body><main class="notfound"><h1>404</h1><p>Page not found / ページが見つかりません</p>
<ul class="langs">${LANGS.map((x) => `<li><a href="${absUrl(x)}" hreflang="${T[x].meta.htmlLang}">${esc(T[x].meta.langName)}</a></li>`).join('')}</ul></main></body></html>
`,
);

// ---- sitemap, robots, llms.txt
const today = new Date().toISOString().slice(0, 10);
writeFileSync(
  join(OUT, 'sitemap.xml'),
  `<?xml version="1.0" encoding="UTF-8"?>
<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9" xmlns:xhtml="http://www.w3.org/1999/xhtml">
${LANGS.map(
  (l) => `  <url>
    <loc>${absUrl(l)}</loc>
    <lastmod>${today}</lastmod>
${LANGS.map((x) => `    <xhtml:link rel="alternate" hreflang="${T[x].meta.htmlLang}" href="${absUrl(x)}"/>`).join('\n')}
    <xhtml:link rel="alternate" hreflang="x-default" href="${absUrl(DEFAULT_LANG)}"/>
  </url>`,
).join('\n')}
</urlset>
`,
);
writeFileSync(join(OUT, 'robots.txt'), `User-agent: *\nAllow: /\n\nSitemap: ${SITE}sitemap.xml\n`);

const en = T.en.content;
writeFileSync(
  join(OUT, 'llms.txt'),
  `# ${T.en.meta.appName}

> ${T.en.meta.description}

${en.lead}

- URL: ${SITE}
- Languages: ${LANGS.map((l) => `[${T[l].meta.langName}](${absUrl(l)})`).join(', ')}
- Source code: ${REPO} (C++17 decoder "qrscan", compiled to WebAssembly for this app)
- Price: free, no account, no ads
- Privacy: camera frames, images and results are processed on the device and never uploaded

## Features

${en.features.map((f) => `- **${f.t}**: ${f.d}`).join('\n')}

## How to use

${en.steps.map((s, i) => `${i + 1}. ${s}`).join('\n')}

## FAQ

${en.faq.map((f) => `### ${f.q}\n\n${f.a}`).join('\n\n')}

## Accuracy (benchmark of the decoder)

Measured on 2,005 synthetic images and 1,232 symbols in the public BoofCV photo set
(single thread). Details: ${REPO}#readme

- Synthetic images: qrscan 95.5% (fast mode 91.8%) vs zxing-cpp 84.1%
- Real photos: qrscan 87.6% vs zxing-cpp 79.6%
- Tiny codes at 1.25 px per module: qrscan 98.3%, other tested decoders 0%

## 日本語の概要

${T.ja.content.lead}
`,
);

// ---- service worker: precache everything the app needs offline
const precache = [
  ...LANGS.map((l) => `./${dirOf(l)}`),
  `./${cssFile}`,
  `./${appFile}`,
  `./${workerFile}`,
  `./${wasmFile}`,
  ...LANGS.map((l) => `./manifest.${l}.webmanifest`),
  './icons/icon.svg',
  './icons/icon-192.png',
  './icons/favicon-32.png',
];
const version = hash(precache.join('\n') + readFileSync(join(HERE, 'src', 'sw.js')));
writeFileSync(
  join(OUT, 'sw.js'),
  `const VERSION = ${JSON.stringify(version)};\nconst PRECACHE = ${JSON.stringify(precache)};\n${readFileSync(join(HERE, 'src', 'sw.js'), 'utf8')}`,
);
writeFileSync(join(OUT, '.nojekyll'), '');

console.log(`built ${LANGS.length} pages into ${OUT} (site ${SITE}, sw ${version})`);
