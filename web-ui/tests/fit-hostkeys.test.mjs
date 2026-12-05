// Regression: Fit range two-step button with the plugin's host-keys click-blur installed (as juce.js does in the real editor).
// Run from web-ui: node --test tests/fit-hostkeys.test.mjs (WEBUI=<web-ui copy dir> tests another copy).
import assert from 'node:assert/strict';
import test from 'node:test';
import path from 'node:path';
import { createRequire } from 'node:module';
import { fileURLToPath, pathToFileURL } from 'node:url';
const require = createRequire(import.meta.url);
const { chromium } = require('C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
const chrome = 'C:/Program Files/Google/Chrome/Application/chrome.exe';
const webui = path.resolve(process.env.WEBUI || path.join(path.dirname(fileURLToPath(import.meta.url)), '..'));
const { serve } = await import(pathToFileURL(path.join(webui, 'scripts/serve.mjs')).href);

async function withPage(fn, { hostKeys = true } = {}) {
  const server = await serve({ port: 0 }); let browser;
  try {
    browser = await chromium.launch({ executablePath: chrome });
    const page = await browser.newPage({ viewport: { width: 1280, height: 800 } });
    await page.goto(server.url);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    if (hostKeys) await page.evaluate(async () => {
      const { installHostKeys } = await import('/src/bridge/native/host-keys.js');
      window.__keys = installHostKeys({ editorOwnsKeys: true, send() {} });   // same options as bridge/juce.js
    });
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }));
    await fn(page);
  } finally { await browser?.close(); server.server.closeAllConnections(); await new Promise(r => server.server.close(r)); }
}
const range = page => page.evaluate(() => JSON.stringify(window.verbRoom.store.state.document.scene.automationRange ?? null));

test('Fit range: second mouse click fits even though host-keys blurs the clicked button', { timeout: 60000 }, async () => {
  await withPage(async page => {
    const fit = page.locator('[data-fit-range="1"]').first(); await fit.waitFor();
    const before = await range(page);
    await fit.click();
    assert.equal(await fit.textContent(), 'Confirm fit');
    assert.equal(await range(page), before, 'first click only arms');
    await fit.click();
    await page.waitForFunction(() => document.querySelectorAll('[data-fit-range="1"]').length === 0, null, { timeout: 5000 });
    const ar = await page.evaluate(() => window.verbRoom.store.state.document.scene.automationRange);
    assert.ok(ar && ar.xM[1] - ar.xM[0] < 399, 'range was fitted');
  });
});

test('Fit range: armed button still disarms when keyboard focus moves away (Tab)', { timeout: 60000 }, async () => {
  await withPage(async page => {
    const fit = page.locator('[data-fit-range="1"]').first(); await fit.waitFor();
    await fit.focus(); await page.keyboard.press('Enter');          // keyboard activation keeps focus (detail 0)
    assert.equal(await fit.textContent(), 'Confirm fit');
    await page.keyboard.press('Tab');
    await page.waitForFunction(() => document.querySelector('[data-fit-range="1"]')?.textContent === 'Fit range', null, { timeout: 2000 });
    const before = await range(page);
    await page.waitForTimeout(300);
    assert.equal(await range(page), before, 'nothing was fitted');
  });
});

test('Fit range: armed button disarms after 5 s with no confirmation', { timeout: 60000 }, async () => {
  await withPage(async page => {
    const fit = page.locator('[data-fit-range="1"]').first(); await fit.waitFor();
    await fit.click(); assert.equal(await fit.textContent(), 'Confirm fit');
    await page.waitForFunction(() => document.querySelector('[data-fit-range="1"]')?.textContent === 'Fit range', null, { timeout: 7000 });
  });
});
