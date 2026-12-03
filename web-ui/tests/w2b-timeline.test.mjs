import assert from 'node:assert/strict';
import test from 'node:test';
import { createRequire } from 'node:module';
import { serve } from '../scripts/serve.mjs';

const require = createRequire(import.meta.url);
const { chromium } = require('C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
const chrome = 'C:/Program Files/Google/Chrome/Application/chrome.exe';
const points = [[1, 3, 1.5], [3, 3, 1.5], [5, 3, 1.5], [7, 3, 1.5], [9, 3, 1.5]];

async function withPage(fn) {
  const server = await serve({ port: 0 });
  let browser;
  try {
    browser = await chromium.launch({ executablePath: chrome });
    const page = await browser.newPage({ viewport: { width: 1280, height: 760 } });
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

test('W2b Linked: the first drag of an automatic point follows the pointer live', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await run({ op: 'path.set', object: 0, points, enabled: true });
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }], timelineOpen: true }));
    await page.click('[data-focus-key="tab-sources"]');
    const row = page.locator('.tl-row[data-object="0"]');
    const track = row.locator('.tl-inner');
    const auto = row.locator('.tl-auto[data-point="2"]');
    const before = parseFloat(await auto.evaluate(e => e.style.left));
    const handle = await auto.boundingBox(), box = await track.boundingBox();
    await page.mouse.move(handle.x + handle.width / 2, handle.y + handle.height / 2);
    await page.mouse.down();
    await page.mouse.move(box.x + box.width * 0.62, handle.y + handle.height / 2, { steps: 6 });
    const during = parseFloat(await auto.evaluate(e => e.style.left));
    assert.ok(during > before + 5, `dragged marker must move before release (${before} -> ${during})`);
    assert.ok(Math.abs(during - 62) < 4, `dragged marker sits under the pointer (${during} %)`);
    await page.mouse.up();
    await page.waitForFunction(() => !document.querySelector('.tl-header')?.closest('[data-gesture-active]'));
  });
});

test('W2b right-click on a source name clears only that source in one undo step', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await run({ op: 'source.add' });
    for (const object of [0, 1]) {
      await run({ op: 'path.set', object, points, enabled: true, times: [null, 25, null, 70, null] });
      await run({ op: 'path.setFlags', object, orientMode: 'manual' });
      await run({ op: 'path.setAzimuthKeys', object, keys: [{ t: 0, az: 0 }, { t: 100, az: 720 }] });
    }
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }], timelineOpen: true }));
    await page.click('[data-focus-key="tab-sources"]');
    await page.locator('.tl-row[data-object="0"] .tl-name').click({ button: 'right' });
    const menu = page.locator('.tl-menu[role="menu"]');
    assert.equal(await menu.getByRole('menuitem').count(), 2);
    assert.match(await menu.getByRole('menuitem').nth(0).textContent(), /timing keys \(2\)/);
    await menu.getByRole('menuitem', { name: /Clear timing keys/ }).click();
    await page.waitForFunction(() => (window.verbRoom.store.state.document.paths[0].times || []).every(t => t === null || t === undefined));
    const after = await page.evaluate(() => window.verbRoom.store.state.document.paths.map(p => ({ times: p.times, az: p.azKeys?.length ?? 0 })));
    assert.equal(after[0].az, 2, 'azimuth keys untouched by the timing clear');
    assert.equal(after[1].times[1], 25, 'the other source keeps its keys');
    assert.equal(after[1].az, 2);
    await page.locator('.tl-row[data-object="0"] .tl-name').click({ button: 'right' });
    await page.locator('.tl-menu').getByRole('menuitem', { name: /Clear azimuth keys/ }).click();
    await page.waitForFunction(() => (window.verbRoom.store.state.document.paths[0].azKeys || []).length === 0);
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.paths[1].azKeys.length), 2);
    await run({ op: 'history.undo' });
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.paths[0].azKeys.length), 2);
    await run({ op: 'history.undo' });
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.paths[0].times[1]), 25);
  });
});

test('W2b azimuth footer keeps the timeline height while keys are picked', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await run({ op: 'path.set', object: 0, points, enabled: true });
    await run({ op: 'path.setFlags', object: 0, orientMode: 'manual' });
    await run({ op: 'path.setAzimuthKeys', object: 0, keys: [{ t: 0, az: 0 }, { t: 100, az: 90 }] });
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }], timelineOpen: true }));
    await page.click('[data-focus-key="tab-sources"]');
    const height = () => page.locator('.timeline-panel').evaluate(e => Math.round(e.getBoundingClientRect().height));
    const empty = await height();
    assert.equal(await page.locator('.tl-az-footer').count(), 1);
    await page.locator('.tl-az-row[data-az-object="0"] [data-az-key="1"]').click();
    assert.equal(await page.locator('.tl-az-editor').count(), 1);
    assert.equal(await height(), empty, 'timeline height must not jump when an azimuth key is selected');
    await page.locator('.tl-az-row[data-az-object="0"] [data-az-key="0"]').click();
    assert.equal(await height(), empty);
  });
});

test('W2b azimuth slider keeps adding turns past the end of the track', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await run({ op: 'path.set', object: 0, points, enabled: true });
    await run({ op: 'path.setFlags', object: 0, orientMode: 'manual' });
    await run({ op: 'path.setAzimuthKeys', object: 0, keys: [{ t: 0, az: 0 }, { t: 100, az: 0 }] });
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }], timelineOpen: true }));
    await page.click('[data-focus-key="tab-sources"]');
    await page.locator('.tl-az-row[data-az-object="0"] [data-az-key="1"]').click();
    const slider = page.locator('.tl-az-slider');
    const rect = await slider.boundingBox();
    await page.mouse.move(rect.x + rect.width / 2, rect.y + rect.height / 2);
    await page.mouse.down();
    await page.mouse.move(rect.x + rect.width / 2 + rect.width * 1.5, rect.y + rect.height / 2, { steps: 10 });
    await page.mouse.up();
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths[0].azKeys?.[1]?.az > 400);
    const az = await page.evaluate(() => window.verbRoom.store.state.document.paths[0].azKeys[1].az);
    assert.ok(az > 400 && az < 700, `about 540 degrees (${az})`);
  });
});

test('W2b Sources outputs block can be hidden in Rows and Strips', { timeout: 60000 }, async () => {
  await withPage(async page => {
    await page.click('[data-focus-key="tab-sources"]');
    const toggle = page.locator('.source-outputs-toggle');
    assert.equal(await toggle.getAttribute('aria-pressed'), 'true');
    assert.ok(await page.locator('.stem-meter-channel').count() >= 4);
    await toggle.click();
    assert.equal(await page.locator('.source-outputs-toggle').getAttribute('aria-pressed'), 'false');
    assert.equal(await page.locator('.stem-meter-channel').count(), 0);
    await page.getByRole('button', { name: 'Strips', exact: true }).click();
    await page.waitForSelector('.source-strip');
    assert.equal(await page.locator('.stem-meter-channel').count(), 0);
    await page.locator('.source-outputs-toggle').click();
    assert.ok(await page.locator('.stem-meter-channel').count() >= 4);
  });
});
