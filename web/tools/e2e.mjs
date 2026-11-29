// End-to-end check with Playwright and a fake camera.
//   node web/tools/e2e.mjs <base-url> <fake-video.y4m> [expected-text]
import { createRequire } from 'node:module';
const require = createRequire(import.meta.url);
const { chromium } = require('playwright');

const [base, y4m, expected = 'https://example.com/hello-qrscan?x=1'] = process.argv.slice(2);
const browser = await chromium.launch({
  args: ['--use-fake-ui-for-media-stream', '--use-fake-device-for-media-stream', `--use-file-for-fake-video-capture=${y4m}`],
});
const ctx = await browser.newContext({ permissions: ['camera'], viewport: { width: 412, height: 860 } });
const page = await ctx.newPage();
const errors = [];
page.on('console', (m) => m.type() === 'error' && errors.push(m.text()));
page.on('pageerror', (e) => errors.push(String(e)));
let failed = false;
const check = (ok, what) => {
  console.log(`${ok ? 'PASS' : 'FAIL'} ${what}`);
  if (!ok) failed = true;
};

for (const [path, lang] of [['', 'ja'], ['en/', 'en'], ['zh/', 'zh-CN'], ['ko/', 'ko'], ['vi/', 'vi']]) {
  await page.goto(base + path);
  check((await page.getAttribute('html', 'lang')) === lang, `${path || '/'} lang=${lang}`);
}

await page.goto(base + 'en/');
await page.click('#start');
await page.waitForSelector('#result[open]', { timeout: 20000 });
const text = await page.textContent('#result .payload');
check(text === expected, `camera scan -> ${JSON.stringify(text)}`);
check((await page.getAttribute('#result a.btn.primary', 'href')) === expected, 'open link points to the URL');
check((await page.getAttribute('#result a.btn.primary', 'rel')).includes('noopener'), 'link rel noopener');
await page.click('#result .sheet-foot [data-close]');
check((await page.locator('#history-list li').count()) === 1, 'history has the result');
await page.waitForTimeout(1200);
check(!(await page.locator('#result[open]').count()), 'same code does not reopen the result at once');
await page.click('#stop');

// image files: Wi-Fi payload with escapes, and a javascript: URL that must not become a link
if (process.env.WIFI_PNG) {
  await page.setInputFiles('#file', process.env.WIFI_PNG);
  await page.waitForSelector('#result[open]', { timeout: 20000 });
  const dd = await page.locator('#result dd').allTextContents();
  check(dd[0] === 'Cafe ;Guest' && dd[2] === 'pa:ss', `wifi parsed ${JSON.stringify(dd)}`);
  await page.click('#result .sheet-foot [data-close]');
}
if (process.env.JS_PNG) {
  await page.setInputFiles('#file', process.env.JS_PNG);
  await page.waitForSelector('#result[open]', { timeout: 20000 });
  check((await page.locator('#result a').count()) === 0, 'javascript: payload gets no link');
  await page.click('#result .sheet-foot [data-close]');
}
const shot = await page.screenshot({ path: '/tmp/claude-0/e2e-after.png' });
check(shot.length > 0, 'screenshot');

// language switch (disclosure menu of links)
await page.click('.lang-menu summary');
await page.click('.lang-menu a[hreflang="ja"]');
await page.waitForURL((u) => !u.pathname.includes('/en/'));
check((await page.getAttribute('html', 'lang')) === 'ja', 'language dropdown navigates');

// adversarial-review regressions -------------------------------------------------
// wifi password is not stored in history
const stored = await page.evaluate(() => localStorage.getItem('qrscan:history'));
check(stored && !stored.includes('pa:ss') && !stored.includes('pa\\\\:ss'), 'wifi password not stored');
if (process.env.USSD_PNG) {
  await page.setInputFiles('#file', process.env.USSD_PNG);
  await page.waitForSelector('#result[open]', { timeout: 20000 });
  check((await page.locator('#result a').count()) === 0, 'USSD tel: gets no call link');
  await page.click('#result .actions .btn'); // copy -> toast inside the dialog
  check(await page.waitForSelector('#result #toast.show', { timeout: 3000 }).then(() => true, () => false), 'toast shown inside the open dialog');
  await page.click('#result .sheet-foot [data-close]');
}
if (process.env.BIDI_PNG) {
  await page.setInputFiles('#file', process.env.BIDI_PNG);
  await page.waitForSelector('#result[open]', { timeout: 20000 });
  const shown = await page.textContent('#result .payload');
  check(shown.includes('⟦U+202E⟧') && (await page.textContent('#result .host strong')) === 'xn--pple-43d.com', 'bidi control and punycode host shown');
  await page.click('#result .sheet-foot [data-close]');
}

// poisoned history does not break start-up; overlapping starts leave a working camera
{
  const c2 = await browser.newContext({ permissions: ['camera'] });
  await c2.addInitScript(() => {
    localStorage.setItem('qrscan:history', JSON.stringify([null, { text: 'x', t: 'bad' }, { t: 1e20 }, { text: 'ok item', t: 1 }]));
    localStorage.setItem('qrscan:granted', 'true');
  });
  const p2 = await c2.newPage();
  const errs2 = [];
  p2.on('pageerror', (e) => errs2.push(String(e)));
  await p2.goto(base + 'en/');
  check((await p2.locator('#history-list li').count()) === 1, 'invalid history entries dropped');
  await p2.click('#start', { force: true }).catch(() => {}); // races the auto-start
  await p2.waitForSelector('#result[open]', { timeout: 20000 });
  check(await p2.evaluate(() => document.body.classList.contains('live')), 'camera live after racing starts');
  // open a history item while the camera runs: the dialog must keep showing it
  await p2.click('#result .sheet-foot [data-close]');
  await p2.click('#history-list li:last-child button');
  await p2.waitForTimeout(2500);
  check((await p2.textContent('#result .payload')) === 'ok item', 'history item not replaced by a live scan');
  await p2.click('#result .sheet-foot [data-close]');
  await p2.click('#stop');
  const live = await p2.evaluate(() => [...document.querySelectorAll('video')].some((v) => v.srcObject));
  check(!live, 'stop releases the camera');
  check(errs2.length === 0, `no page errors with poisoned storage ${errs2.join(' | ')}`);
  await c2.close();
}

// service worker
const sw = await page.evaluate(async () => {
  const reg = await navigator.serviceWorker.ready;
  return Boolean(reg.active);
});
check(sw, 'service worker active');

check(errors.length === 0, `no console errors ${errors.join(' | ')}`);
await browser.close();
process.exit(failed ? 1 : 0);
