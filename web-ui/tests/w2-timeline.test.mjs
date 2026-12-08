import assert from 'node:assert/strict';
import test from 'node:test';
import { createRequire } from 'node:module';
import { mkdir } from 'node:fs/promises';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { serve } from '../scripts/serve.mjs';
import { independentPointTiming, newKeyTime } from '../src/components/timeline-model.js';
import { compilePath, evaluateAzimuthKeys, withPathPoses, withTimelinePosition } from '../src/viewport/movement-path.js';

const points = [[1, 3, 1.5], [3, 3, 1.5], [5, 3, 1.5], [7, 3, 1.5], [9, 3, 1.5]];

test('W2 Independent clamps to adjacent markers and preserves automatic times', () => {
  const p = { points, enabled: true, start: 10, end: 90, times: [null, 25, null, null, null] };
  assert.deepEqual(compilePath(p).computedTimes, [0, 25, 50, 75, 100]);
  const patch = independentPointTiming(p, 1, 90, false);
  assert.equal(patch.time, 49.99);
  assert.deepEqual(compilePath({ ...p, times: patch.times }).computedTimes, [0, 49.99, 50, 75, 100]);
  assert.equal(independentPointTiming(p, 2, 10, false).time, 25.01);
  assert.equal(independentPointTiming(p, 0, 30, false), null);
  const bounded = { ...p, points: [...points, [11, 3, 1.5]], times: [null, null, 40, null, 80, null] };
  const withinWindow = independentPointTiming(bounded, 1, 30, false);
  assert.equal(withinWindow.times[3], null, 'Auto points past the next key stay automatic');
  assert.equal(compilePath({ ...bounded, times: withinWindow.times }).computedTimes[3], compilePath(bounded).computedTimes[3]);
  const linked = newKeyTime(p, 1, 56, false);
  assert.deepEqual(compilePath({ ...p, times: [null, linked, null, null, null] }).computedTimes,
    [0, 57.5, 71.66666666666667, 85.83333333333334, 100]);
});

test('W2 detached viewport pose and multi-turn angle share an editable Position', () => {
  const p = { points, enabled: true, azKeys: [{ t: 0, az: 0 }, { t: 100, az: 720 }] };
  const state = { document: { paths: [p] }, parameters: { values: { s1path: 0.75 } } };
  const view = { timelineOpen: true, timelineFollowDaw: false, timelinePositions: { s1path: 0.25 } };
  const preview = withPathPoses(withTimelinePosition(state, view)).parameters.values;
  assert.equal(preview.s1x, 3);
  assert.equal(preview.s1az, 180);
  assert.equal(state.parameters.values.s1path, 0.75);
  assert.equal(withTimelinePosition(state, { ...view, timelineFollowDaw: true }), state);
  assert.equal(evaluateAzimuthKeys(p.azKeys, 0.5, true), 360);
  assert.deepEqual([0, 0.125, 0.25, 0.5, 0.875, 1].map(u => evaluateAzimuthKeys(p.azKeys, u)), [0, 90, 180, 0, -90, 0]);
});

const require = createRequire(import.meta.url);
const { chromium } = require('C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
const chrome = 'C:/Program Files/Google/Chrome/Application/chrome.exe';
const shots = fileURLToPath(new URL('../../out/R053/W2/shots/', import.meta.url));

test('W2 browser: Follow DAW, 720 degree input, offset and point gesture undo/redo', { timeout: 60000 }, async () => {
  await mkdir(shots, { recursive: true });
  const server = await serve({ port: 0 });
  let browser;
  try {
    browser = await chromium.launch({ executablePath: chrome });
    const page = await browser.newPage({ viewport: { width: 1280, height: 760 } });
    await page.goto(server.url);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    const run = command => page.evaluate(c => window.verbRoom.store.command(c), command);
    const setHostPosition = u => page.evaluate(v => {
      const b = window.verbRoom.bridge.parameters;
      b.begin('s1path'); b.change('s1path', v); b.end('s1path');
    }, u);
    const screenshot = name => page.screenshot({ path: join(shots, name + '.png') });
    await run({ op: 'path.set', object: 0, points, enabled: true, times: [null, 25, null, null, null] });
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }], timelineOpen: true }));
    await page.click('[data-focus-key="tab-sources"]');
    const follow = page.getByRole('button', { name: 'Follow DAW', exact: true });
    const dragMode = page.getByRole('button', { name: 'Independent point timing' });
    assert.equal(await follow.getAttribute('aria-pressed'), 'true');
    assert.equal(await dragMode.textContent(), 'Linked');
    const row = page.locator('.tl-row[data-object="0"]');
    const track = row.locator('.tl-inner');
    const ph = row.locator('.tl-ph');
    const az = page.locator('.tl-az-row[data-az-object="0"]');
    await setHostPosition(0.2);
    await page.waitForFunction(() => document.querySelector('.tl-row[data-object="0"] .tl-ph').style.left === '20%');
    await screenshot('01-follow-daw-on');
    await follow.click();
    assert.equal(await follow.getAttribute('aria-pressed'), 'false');
    const rect = await track.boundingBox();
    await page.mouse.click(rect.x + rect.width * 0.4, rect.y + 10);
    await page.waitForFunction(() => Math.abs(window.verbRoom.store.view.timelinePositions.s1path - 0.4) < 0.01);
    const local = await page.evaluate(() => window.verbRoom.store.view.timelinePositions.s1path);
    assert.ok(Math.abs(local - 0.4) < 0.01);
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.parameters.values.s1path), 0.2);
    await setHostPosition(0.8);
    assert.ok(Math.abs(parseFloat(await ph.evaluate(e => e.style.left)) - local * 100) < 0.01);
    await screenshot('02-follow-daw-off');
    await az.getByRole('button', { name: /Add azimuth key at playhead/ }).click();
    await page.waitForFunction(t => window.verbRoom.store.state.document.paths[0].azKeys?.[0]?.t === t,
      Number((local * 100).toFixed(4)));

    await run({ op: 'path.setAzimuthKeys', object: 0, keys: [{ t: 0, az: 0 }, { t: 100, az: 0 }] });
    await az.locator('[data-az-key="1"]').click();
    const angle = page.locator('.tl-az-angle-input');
    await angle.dblclick();
    await angle.fill('720');
    await angle.press('Enter');
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths[0].azKeys?.[1]?.az === 720);
    assert.match(await az.locator('[data-az-key="1"]').getAttribute('aria-label'), /720°/);
    await screenshot('03-azimuth-720');

    const positions = () => row.locator('[data-point]').evaluateAll(nodes =>
      Object.fromEntries(nodes.map(n => [n.dataset.point, n.style.left])));
    const dragPoint = async target => {
      const handle = await row.locator('.tl-key[data-point="1"]').boundingBox();
      const box = await track.boundingBox();
      await page.mouse.move(handle.x + handle.width / 2, handle.y + handle.height / 2);
      await page.mouse.down();
      await page.mouse.move(box.x + box.width * target, handle.y + handle.height / 2, { steps: 5 });
      await page.mouse.up();
      await page.waitForFunction(() => !document.querySelector('.tl-header')?.closest('[data-gesture-active]'));
    };
    const original = await positions();
    await dragPoint(0.4);
    assert.notEqual((await positions())[2], original[2]);
    await run({ op: 'history.undo' });
    assert.deepEqual(await positions(), original);
    await dragMode.click();
    const depth = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed'].undoDepth);
    await dragPoint(0.65);
    const moved = await positions();
    assert.notEqual(moved[1], original[1]);
    assert.equal(moved[2], original[2]);
    assert.equal(moved[3], original[3]);
    assert.equal(await page.evaluate(() => window.verbRoom.store.telemetry['history.changed'].undoDepth), depth + 1);
    await screenshot('04-independent');
    await run({ op: 'history.undo' });
    assert.deepEqual(await positions(), original);
    await run({ op: 'history.redo' });
    assert.deepEqual(await positions(), moved);

    await run({ op: 'history.undo' });
    const auto = row.locator('.tl-auto[data-point="2"]');
    const autoHandle = await auto.boundingBox();
    const box = await track.boundingBox();
    await page.mouse.move(autoHandle.x + autoHandle.width / 2, autoHandle.y + autoHandle.height / 2);
    await page.mouse.down();
    await page.mouse.move(box.x + box.width * 0.6, autoHandle.y + autoHandle.height / 2, { steps: 5 });
    assert.notEqual(await auto.evaluate(e => e.style.left), original[2], 'Auto marker follows pointer before commit');
    await page.mouse.up();
    await page.waitForFunction(() => !document.querySelector('.tl-header')?.closest('[data-gesture-active]'));
    assert.equal((await positions())[3], original[3]);

    // R061: the Along path offset field is shown only for a legacy (non-zero) orientOffset; Azimuth in Pose is the offset.
    await run({ op: 'path.setFlags', object: 0, orientMode: 'along', orientOffset: 5 });
    const offset = page.getByRole('textbox', { name: 'Extra azimuth offset' });
    await offset.dblclick();
    await offset.fill('90');
    await offset.press('Enter');
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths[0].orientOffset === 90);
    await follow.click();
    assert.equal(await ph.evaluate(e => e.style.left), '80%');
  } finally {
    await browser?.close();
    server.server.closeAllConnections();
    await new Promise(resolve => server.server.close(resolve));
  }
});
