import assert from 'node:assert/strict';
import test from 'node:test';
import { createRequire } from 'node:module';
import { serve } from '../scripts/serve.mjs';

const require = createRequire(import.meta.url);
const { chromium } = require('C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
const chrome = 'C:/Program Files/Google/Chrome/Application/chrome.exe';

async function withPage(fn) {
  const server = await serve({ port: 0 });
  let browser;
  try {
    browser = await chromium.launch({ executablePath: chrome });
    const page = await browser.newPage({ viewport: { width: 1280, height: 800 } });
    await page.goto(server.url);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    const run = command => page.evaluate(c => window.verbRoom.store.command(c), command);
    await fn(page, run);
  } finally {
    await browser?.close();
    server.server.closeAllConnections();
    await new Promise(resolve => server.server.close(resolve));
  }
}

test('W3 Capture DAW pass lives in Bake late tail and is blocked while Motion is on', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }));
    const record = page.locator('[data-record-pass="0"]');
    await record.waitFor();
    assert.equal(await record.textContent(), 'Capture DAW pass for Bake');
    assert.equal(await page.getByText('Record automation', { exact: false }).count(), 0, 'old name is gone');
    assert.equal(await page.getByText('Host automation', { exact: true }).count(), 0, 'old heading is gone');
    // The capture button sits in the same block as the Bake button.
    const sameBlock = await page.evaluate(() => {
      const r = document.querySelector('[data-record-pass="0"]'), b = document.querySelector('[data-bake-path="0"]');
      return r.closest('.path-bake-actions') === b.closest('.path-bake-actions');
    });
    assert.equal(sameBlock, true);
    assert.equal(await record.isEnabled(), true);
    await run({ op: 'tail.setMotion', enabled: true });
    await page.waitForFunction(() => document.querySelector('[data-record-pass="0"]')?.disabled === true);
    assert.match(await record.getAttribute('title'), /Turn off Motion to capture a DAW pass for Bake/);
    await run({ op: 'tail.setMotion', enabled: false });
    await page.waitForFunction(() => document.querySelector('[data-record-pass="0"]')?.disabled === false);
  });
});

test('W3 Fit range appears next to Pose only while the automation range is the default', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }));
    const fit = page.locator('[data-fit-range="1"]').first();
    await fit.waitFor();
    assert.equal(await fit.textContent(), 'Fit range');
    assert.match(await fit.getAttribute('title'), /±200 m.*looks flat in the host/);
    const inPose = await fit.evaluate(e => !!e.closest('.main-acc-pose, [data-acc-key="pose"], .acc-body'));
    assert.equal(inPose, true);
    // First click only arms the button: nothing changes yet.
    const before = await page.evaluate(() => JSON.stringify(window.verbRoom.store.state.document.scene.automationRange ?? null));
    await fit.click();
    assert.equal(await fit.textContent(), 'Confirm fit');
    assert.equal(await page.evaluate(() => JSON.stringify(window.verbRoom.store.state.document.scene.automationRange ?? null)), before);
    await fit.click();
    await page.waitForFunction(() => document.querySelectorAll('[data-fit-range="1"]').length === 0);
    const ar = await page.evaluate(() => window.verbRoom.store.state.document.scene.automationRange);
    assert.ok(ar && ar.xM[1] - ar.xM[0] < 399, 'range was fitted to the scene');
    // Listener selection shows no button once fitted.
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'listener', index: 0 }] }));
    assert.equal(await page.locator('[data-fit-range="1"]').count(), 0);
    // Reset brings it back, also for the listener.
    await run({ op: 'room.setAutomationRange', reset: true });
    await page.locator('[data-fit-range="1"]').first().waitFor();
  });
});
