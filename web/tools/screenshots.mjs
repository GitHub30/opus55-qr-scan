// Screenshots for the manifest (and for reviewing the design).
//   node web/tools/screenshots.mjs <base-url> <fake-video.y4m> <out-dir>
import { createRequire } from 'node:module';
import { mkdirSync } from 'node:fs';
const require = createRequire(import.meta.url);
const { chromium } = require('playwright');
const [base, y4m, out] = process.argv.slice(2);
mkdirSync(out, { recursive: true });
const browser = await chromium.launch({
  args: ['--use-fake-ui-for-media-stream', '--use-fake-device-for-media-stream', `--use-file-for-fake-video-capture=${y4m}`],
});
for (const [name, vp, scale, scheme] of [
  ['narrow', { width: 360, height: 640 }, 3, 'dark'],
  ['wide', { width: 1280, height: 720 }, 1.5, 'dark'],
  ['review-mobile-light', { width: 390, height: 844 }, 1, 'light'],
  ['review-desktop', { width: 1366, height: 900 }, 1, 'dark'],
]) {
  const ctx = await browser.newContext({ viewport: vp, deviceScaleFactor: scale, colorScheme: scheme, permissions: ['camera'] });
  const page = await ctx.newPage();
  await page.goto(base);
  if (name.startsWith('review')) await page.screenshot({ path: `${out}/${name}-idle.png`, fullPage: name === 'review-desktop' });
  await page.click('#start');
  await page.waitForSelector('#result[open]', { timeout: 20000 });
  await page.waitForTimeout(400);
  await page.screenshot({ path: `${out}/${name}.png` });
  await ctx.close();
}
await browser.close();
console.log('screenshots written to', out);
