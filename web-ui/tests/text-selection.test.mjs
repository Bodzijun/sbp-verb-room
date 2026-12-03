import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { serve } from '../scripts/serve.mjs';

const require = createRequire(import.meta.url);

test('UI text is selectable in editable fields and copyable diagnostics', async t => {
  const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve();
  t.after(() => server.close());
  const browser = await chromium.launch({
    headless: true,
    executablePath: process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe'
  });
  t.after(() => browser.close());
  const page = await browser.newPage({ permissions: ['clipboard-read', 'clipboard-write'] });
  await page.goto(`${url}/?fixture=large-hall#mix`);
  await page.waitForFunction(() => window.verbRoom?.store.ready);
  assert.equal(await page.locator('body').evaluate(el => getComputedStyle(el).userSelect), 'none');
  assert.equal(await page.locator('.footer-version').evaluate(el => getComputedStyle(el).userSelect), 'text');

  const field = page.locator('.mix-output-knobs input').first();
  await field.focus();
  assert.equal(await field.evaluate(el => getComputedStyle(el).userSelect), 'text');
  await page.keyboard.press('ControlOrMeta+a');
  assert.equal(await field.evaluate(el => el.value.slice(el.selectionStart, el.selectionEnd)), await field.inputValue());
  await field.blur();

  // The Diagnostics action is available in the native bridge. Render its element on the mock page.
  await page.evaluate(() => {
    const diagnostics = document.createElement('pre');
    diagnostics.setAttribute('data-ui-diagnostics', 'true');
    diagnostics.textContent = 'WebView ready';
    Object.assign(diagnostics.style, { position: 'fixed', top: '0', left: '0', zIndex: '3000' });
    document.body.append(diagnostics);
  });
  const diagnostics = page.locator('pre[data-ui-diagnostics]');
  assert.equal(await diagnostics.evaluate(el => getComputedStyle(el).userSelect), 'text');
  const bounds = await diagnostics.boundingBox();
  const y = bounds.y + bounds.height / 2;
  await page.mouse.move(bounds.x, y);
  await page.mouse.down();
  await page.mouse.move(bounds.x + bounds.width - 1, y, { steps: 6 });
  await page.mouse.up();
  assert.equal(await page.evaluate(() => getSelection().toString()), 'WebView ready');
  await page.keyboard.press('ControlOrMeta+c');
  assert.equal(await page.evaluate(() => navigator.clipboard.readText()), 'WebView ready');
});
