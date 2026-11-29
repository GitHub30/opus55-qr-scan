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

// language switch
await page.selectOption('#lang', { label: '日本語' });
await page.waitForURL((u) => !u.pathname.includes('/en/'));
check((await page.getAttribute('html', 'lang')) === 'ja', 'language dropdown navigates');

// service worker
const sw = await page.evaluate(async () => {
  const reg = await navigator.serviceWorker.ready;
  return Boolean(reg.active);
});
check(sw, 'service worker active');

check(errors.length === 0, `no console errors ${errors.join(' | ')}`);
await browser.close();
process.exit(failed ? 1 : 0);
