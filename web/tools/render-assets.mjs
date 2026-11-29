// Render the PNG icons and the Open Graph image from SVG/HTML with Playwright.
//   node web/tools/render-assets.mjs
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const require = createRequire(import.meta.url);
const { chromium } = require('playwright');
const PUB = join(dirname(fileURLToPath(import.meta.url)), '..', 'public');
const svg = readFileSync(join(PUB, 'icons', 'icon.svg'), 'utf8');
const inner = svg.replace(/^<svg[^>]*>/, '').replace(/<\/svg>\s*$/, '');

const browser = await chromium.launch();
const page = await browser.newPage();
async function shot(html, w, h, file) {
  await page.setViewportSize({ width: w, height: h });
  await page.setContent(`<!doctype html><html><head><style>html,body{margin:0;width:${w}px;height:${h}px;overflow:hidden}</style></head><body>${html}</body></html>`);
  await page.screenshot({ path: join(PUB, file), omitBackground: true });
}
const icon = (size, rx = 16) =>
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="${size}" height="${size}">${inner.replace('rx="16"', `rx="${rx}"`)}</svg>`;
// rounded icon on transparency (any), square full-bleed for iOS and maskable (80% safe zone)
await shot(icon(32), 32, 32, 'icons/favicon-32.png');
await shot(icon(192), 192, 192, 'icons/icon-192.png');
await shot(icon(512), 512, 512, 'icons/icon-512.png');
await shot(icon(180, 0), 180, 180, 'icons/apple-touch-icon.png');
const mask = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="512" height="512">${inner
  .replace('rx="16"', 'rx="0"')
  .replace(/<path/g, '<path transform="translate(6.4 6.4) scale(0.8)"')}</svg>`;
await shot(mask, 512, 512, 'icons/maskable-512.png');

const og = `<div style="width:1200px;height:630px;box-sizing:border-box;padding:80px 90px;display:flex;flex-direction:column;justify-content:center;gap:28px;
  font-family:'IPAPGothic','IPAGothic',system-ui,sans-serif;color:#eef2ff;
  background:radial-gradient(900px 500px at 0% 0%,rgba(109,141,255,.45),transparent 60%),radial-gradient(800px 500px at 100% 100%,rgba(167,139,250,.4),transparent 60%),#0b1020">
  <div style="display:flex;align-items:center;gap:34px">${icon(150, 16)}
    <div><div style="font-size:84px;font-weight:700;letter-spacing:-1px">QR Scanner</div>
    <div style="font-size:40px;color:#c7d0f0">QR スキャナー</div></div></div>
  <div style="font-size:38px;line-height:1.4;color:#dbe3ff">Reads tiny, blurry and damaged QR &amp; Micro QR codes<br>on your device — WebAssembly, private, offline.</div>
  <div style="font-size:30px;color:#a9b6e8">日本語 · English · 中文 · 한국어 · Tiếng Việt</div></div>`;
await page.setViewportSize({ width: 1200, height: 630 });
await page.setContent(`<!doctype html><html><head><meta charset="utf-8"><style>html,body{margin:0}</style></head><body>${og}</body></html>`);
await page.screenshot({ path: join(PUB, 'og.png') });
await browser.close();
console.log('rendered icons and og.png');
