// R061: Look at / Along path zero the Azimuth / Yaw offset in the same user step (Undo restores mode + old azimuth),
// loading a state never resets it; Path → Shape block uses grouped sliders / steppers / segments without overlaps.
import assert from 'node:assert/strict';
import test from 'node:test';
import path from 'node:path';
import fs from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { createRequire } from 'node:module';
import { serve } from '../scripts/serve.mjs';
import { pickOption } from './browser-helpers.mjs';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const SHOTS_DIR = process.env.VERB_BROWSER_SHOTS_DIR || path.resolve(__dirname, '../../out/R061/UI/shots/test');
const require = createRequire(import.meta.url);
const { chromium } = require('C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
const chrome = 'C:/Program Files/Google/Chrome/Application/chrome.exe';

async function withPage(fn, viewport = { width: 1600, height: 1200 }) {
  const { server, url } = await serve({ port: 0 });
  let browser;
  try {
    browser = await chromium.launch({ executablePath: chrome });
    const page = await browser.newPage({ viewport, reducedMotion: 'reduce' });
    page.setDefaultTimeout(6000);
    const errors = [];
    page.on('pageerror', e => errors.push(e.message));
    await page.goto(`${url}/?fixture=default-physical&dev=0`);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    const run = command => page.evaluate(c => window.verbRoom.store.command(c), command);
    await fn(page, run);
    assert.deepEqual(errors, []);
  } finally {
    await browser?.close();
    server.closeAllConnections?.();
    await new Promise(resolve => server.close(resolve));
  }
}
// host automation / a loaded state (not the UI): canonical value straight into the mock
const automate = (page, id, value) => page.evaluate(([i, v]) => window.verbRoom.bridge.automate(i, v), [id, value]);
const value = (page, id) => page.evaluate(i => window.verbRoom.store.state.parameters.values[i], id);
const effective = (page, id) => page.evaluate(async i => {
  const { withPathPoses } = await import('/src/viewport/movement-path.js');
  return withPathPoses(window.verbRoom.store.state).parameters.values[i];
}, id);
const pathOf = (page, o) => page.evaluate(i => window.verbRoom.store.state.document.paths?.[i] ?? null, o);
const settle = page => page.evaluate(async () => {
  const s = window.verbRoom.store;
  for (let i = 0; i < 200 && s.commandSlots < 256; i++) await new Promise(r => setTimeout(r, 5));
  await new Promise(r => setTimeout(r, 60));
});
const wrap = a => { const r = a - 360 * Math.round(a / 360); return Math.abs(r) < 1e-9 ? 0 : r; };
const near = (a, b, msg) => assert.ok(Math.abs(wrap(a - b)) < 0.05, `${msg}: ${a} vs ${b}`);

test('R061 Look at: choosing the target zeroes Azimuth in one step; offset stays free; Undo/Redo pair mode + azimuth', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await run({ op: 'source.add' });
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }, false));
    await page.waitForSelector('[data-orientation-mode="0"]');
    await automate(page, 's1az', 137);
    await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1az === 137);
    const depth0 = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0);

    // Look at without a target: nothing is sent and nothing is reset yet.
    await pickOption(page, 'Orientation', 'Look at');
    await page.waitForSelector('.orient-pending-note');
    assert.equal((await pathOf(page, 0))?.lookAt, undefined, 'mode is not sent before a target is chosen');
    assert.equal(await value(page, 's1az'), 137, 'no reset before a target');

    const target = await page.evaluate(() => window.verbRoom.store.state.document.sources[1].name);
    await pickOption(page, 'Look at target', target);
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths?.[0]?.lookTarget === 1 && window.verbRoom.store.state.parameters.values.s1az === 0);
    await settle(page);
    const depth1 = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0);
    assert.equal(depth1 - depth0, 1, 'mode + target is one undo step');
    const [x0, y0, x1, y1] = await page.evaluate(() => { const v = window.verbRoom.store.state.parameters.values; return [v.s1x, v.s1y, v.s2x, v.s2y]; });
    const bearing = Math.atan2(y1 - y0, x1 - x0) * 180 / Math.PI;
    near(await effective(page, 's1az'), bearing, 'object faces the target');
    // R062: the reset is carried by path.setFlags (resetAzimuth: true) so the plug-in performs the host gesture
    // and pairs the parameter with the same undo step (no WebView-side relay companion).
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.capabilities.contractMinor), 5);
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.capabilities.features['orientation.resetAzimuth']?.available), true);
    const sentFlags = await page.evaluate(() => window.verbRoom.bridge.audit.filter(a => a.direction === 'out' && a.message.kind === 'command' && a.message.payload?.op === 'path.setFlags').map(a => a.message.payload));
    assert.equal(sentFlags.at(-1)?.resetAzimuth, true, 'path.setFlags sends resetAzimuth: true');
    const relay = await page.evaluate(() => window.verbRoom.bridge.audit.filter(a => a.direction === 'relay-out' && a.message.id === 's1az'));
    assert.equal(relay.length, 0, 'WebView sends no separate relay gesture for orientation reset');
    // the host slider is labelled as the offset
    const label = page.locator('[data-parameter="s1az"] .parameter-name');
    assert.equal(await label.textContent(), 'Az offset, deg');
    assert.match(await page.locator('.orient-offset-note').textContent(), /offset: 0 = faces the target/);
    assert.match(await page.locator('[data-parameter="s1az"] [role=slider]').getAttribute('title'), /0 = faces the target/);
    assert.equal(await page.locator('[data-focus-key="along-azimuth-offset-0"]').count(), 0, 'one offset field only');

    // free offset afterwards
    const readout = page.locator('[data-parameter="s1az"] input.readout');
    await readout.dblclick();
    await readout.fill('30');
    await readout.press('Enter');
    await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1az === 30);
    near(await effective(page, 's1az'), bearing + 30, 'offset +30 is added to Look at');
    // moving the target keeps facing it (no reset)
    await automate(page, 's2x', x1 + 1.5);
    await page.waitForFunction(v => window.verbRoom.store.state.parameters.values.s2x === v, x1 + 1.5);
    assert.equal(await value(page, 's1az'), 30, 'target motion never resets the offset');

    await page.screenshot({ path: path.join(SHOTS_DIR, 'look-at-offset.png') });

    // Undo: back to Manual and the old 137
    await run({ op: 'history.undo' });
    await page.waitForFunction(() => !window.verbRoom.store.state.document.paths?.[0]?.lookAt && window.verbRoom.store.state.parameters.values.s1az === 137);
    near(await effective(page, 's1az'), 137, 'manual azimuth restored');
    // Redo: Look at again with 0 (now paired in history on both native and mock)
    assert.equal(await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.canRedo), true, 'orientation step is redoable');
    await run({ op: 'history.redo' });
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths?.[0]?.lookAt === true && window.verbRoom.store.state.parameters.values.s1az === 0);
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }, false));
    await page.waitForSelector('[data-orientation-target="0"]');
    // A later target change resets again (Listener), Undo returns to the previous target and its azimuth
    await automate(page, 's1az', -20);
    await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1az === -20);
    await pickOption(page, 'Look at target', 'Listener');
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths?.[0]?.lookTarget === 32 && window.verbRoom.store.state.parameters.values.s1az === 0);
    await run({ op: 'history.undo' });
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths?.[0]?.lookTarget === 1 && window.verbRoom.store.state.parameters.values.s1az === -20);
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }, false));
    await page.waitForSelector('[data-orientation-mode="0"]');
    // back to Manual: nothing else changes
    await pickOption(page, 'Orientation', 'Manual');
    await page.waitForFunction(() => !window.verbRoom.store.state.document.paths?.[0]?.lookAt);
    await settle(page);
    assert.equal(await value(page, 's1az'), -20, 'switching to Manual leaves the azimuth');
    assert.equal(await page.locator('[data-parameter="s1az"] .parameter-name').textContent(), 'Azimuth, deg');
  });
});

test('R061 Along path: entering zeroes Azimuth, faces the path heading, keys are kept, Undo restores; Yaw for the listener', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await run({ op: 'path.set', object: 0, points: [[1, 1, 1.5], [4, 1, 1.5], [4, 5, 1.5]], enabled: true, azKeys: [{ t: 0, az: 10 }, { t: 100, az: 50 }] });
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }, false));
    await page.waitForSelector('[data-orientation-mode="0"]');
    await automate(page, 's1az', 45);
    await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1az === 45);
    await pickOption(page, 'Orientation', 'Along path');
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths?.[0]?.orient === true && window.verbRoom.store.state.parameters.values.s1az === 0);
    assert.equal((await pathOf(page, 0)).azKeys.length, 2, 'Azimuth keys preserved');
    const heading = await page.evaluate(async () => {
      const { pathYaw, pathId, pathGroupDriver } = await import('/src/viewport/movement-path.js');
      const s = window.verbRoom.store.state, p = s.document.paths[0];
      return pathYaw(p, s.parameters.values[pathId(pathGroupDriver(s.document.paths, 0))] || 0);
    });
    near(await effective(page, 's1az'), heading, 'object faces along the path');
    assert.equal(await page.locator('[data-parameter="s1az"] .parameter-name').textContent(), 'Az offset, deg');
    assert.match(await page.locator('.orient-offset-note').textContent(), /offset: 0 = along the path/);
    await run({ op: 'history.undo' });
    await page.waitForFunction(() => !window.verbRoom.store.state.document.paths?.[0]?.orient && window.verbRoom.store.state.parameters.values.s1az === 45);
    assert.equal((await pathOf(page, 0)).azKeys.length, 2);

    // listener: Yaw
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'listener', index: 0 }] }, false));
    await page.waitForSelector('[data-orientation-mode="32"]');
    await automate(page, 'laz', -60);
    await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.laz === -60);
    await pickOption(page, 'Orientation', 'Along path');
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths?.[32]?.orient === true && window.verbRoom.store.state.parameters.values.laz === 0);
    assert.equal(await page.locator('[data-parameter="laz"] .parameter-name').textContent(), 'Yaw offset, deg');
    await run({ op: 'history.undo' });
    await page.waitForFunction(() => !window.verbRoom.store.state.document.paths?.[32]?.orient && window.verbRoom.store.state.parameters.values.laz === -60);
  });
});

test('R061 a loaded state with Look at and a non-zero azimuth keeps it (no reset on load)', { timeout: 60000 }, async () => {
  await withPage(async (page, run) => {
    await run({ op: 'source.add' });
    // the state as an older project stores it: Look at + target + azimuth 50 + legacy orientOffset 15
    await run({ op: 'path.setFlags', object: 0, orientMode: 'lookAt', lookTarget: 1, orientOffset: 15 });
    await automate(page, 's1az', 50);
    await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1az === 50);
    await run({ op: 'comparison.activate', slot: 'B' });   // B starts as a copy of A (this state)
    await run({ op: 'path.setFlags', object: 0, orientMode: 'manual', orientOffset: 0 });
    await automate(page, 's1az', 10);
    await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1az === 10);
    await run({ op: 'comparison.activate', slot: 'A' });   // load A: document + parameters replaced
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }, false));
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths?.[0]?.lookAt === true);
    await page.waitForSelector('[data-orientation-target="0"]');
    await page.waitForTimeout(250);
    assert.equal(await value(page, 's1az'), 50, 'azimuth is not reset by loading');
    assert.equal((await pathOf(page, 0)).orientOffset, 15, 'legacy offset is kept');
    // the legacy offset is visible and editable while it is not 0
    const legacy = page.locator('[data-focus-key="along-azimuth-offset-0"]');
    assert.equal(await legacy.count(), 1);
    const relay = await page.evaluate(() => window.verbRoom.bridge.audit.filter(a => a.direction === 'relay-out' && a.message.id === 's1az').length);
    assert.equal(relay, 0, 'no UI gesture touched the azimuth');
  });
});

test('R061 Path → Shape: grouped sliders (live, one undo step, Esc cancels), steppers and segments; no overlaps', { timeout: 90000 }, async () => {
  await fs.mkdir(SHOTS_DIR, { recursive: true });
  await withPage(async (page, run) => {
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }, false));
    await page.waitForSelector('.path-section');
    await pickOption(page, 'Path shape', 'Spiral');
    await page.waitForSelector('.path-shape-panel[data-shape-kind="spiral"]');
    const groups = await page.$$eval('.path-shape-panel [data-shape-group]', g => g.map(e => e.dataset.shapeGroup));
    assert.deepEqual(groups, ['position', 'size', 'height', 'orientation', 'traversal']);
    for (const key of ['radiusX', 'radiusY', 'z', 'zEnd', 'rotationDeg', 'startPhaseDeg']) assert.equal(await page.locator(`[data-shape-track="${key}"]`).count(), 1, `slider ${key}`);
    for (const key of ['cx', 'cy']) assert.equal(await page.locator(`[data-shape-track="${key}"]`).count(), 0, `centre ${key} stays numeric`);
    await page.getByRole('button', { name: 'Apply path shape', exact: true }).click();
    await page.waitForFunction(() => (window.verbRoom.store.state.document.paths?.[0]?.points?.length ?? 0) > 2);
    await settle(page);

    // slider drag: live points while dragging, one undo step at the end
    const undo0 = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0);
    const before = JSON.stringify((await pathOf(page, 0)).points);
    const track = page.locator('[data-shape-track="radiusX"]');
    const box = await track.boundingBox();
    await page.mouse.move(box.x + box.width * 0.15, box.y + box.height / 2);
    await page.mouse.down();
    await page.mouse.move(box.x + box.width * 0.8, box.y + box.height / 2, { steps: 6 });
    await settle(page);
    const live = JSON.stringify((await pathOf(page, 0)).points);
    assert.notEqual(live, before, 'path follows the slider live');
    await page.mouse.move(box.x + box.width * 0.9, box.y + box.height / 2, { steps: 4 });
    await page.mouse.up();
    await settle(page);
    const undo1 = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0);
    assert.equal(undo1 - undo0, 1, 'one slider drag = one undo step');
    const rx = await page.evaluate(() => window.verbRoom.store.view.pathShapePreview.params.radiusX);
    assert.equal(await page.locator('input[aria-label="Shape radius, m"]').inputValue(), String(Number(rx.toFixed(3))), 'readout follows the slider');
    await run({ op: 'history.undo' });
    await page.waitForFunction(b => JSON.stringify(window.verbRoom.store.state.document.paths[0].points) === b, before);

    // Esc during a drag cancels: no undo step, path restored
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }, false));
    await pickOption(page, 'Path shape', 'Spiral');
    await page.waitForSelector('.path-shape-panel[data-shape-kind="spiral"]');
    const undo2 = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0);
    const pts2 = JSON.stringify((await pathOf(page, 0)).points);
    const rot = page.locator('[data-shape-track="rotationDeg"]');
    const rb = await rot.boundingBox();
    await page.mouse.move(rb.x + rb.width * 0.5, rb.y + rb.height / 2);
    await page.mouse.down();
    await page.mouse.move(rb.x + rb.width * 0.9, rb.y + rb.height / 2, { steps: 5 });
    await settle(page);
    assert.notEqual(JSON.stringify((await pathOf(page, 0)).points), pts2, 'rotation drags live');
    await page.keyboard.press('Escape');
    await page.mouse.up();
    await page.waitForFunction(b => JSON.stringify(window.verbRoom.store.state.document.paths[0].points) === b, pts2);
    await settle(page);
    assert.equal(await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0), undo2, 'Esc adds no undo step');

    // keyboard on the slider, Shift = single step
    await page.locator('[data-shape-track="startPhaseDeg"]').focus();
    await page.keyboard.press('Shift+ArrowRight');
    await page.waitForFunction(() => window.verbRoom.store.view.pathShapePreview.params.startPhaseDeg === 1);
    // steppers and segments
    const turns = await page.evaluate(() => window.verbRoom.store.view.pathShapePreview.params.spiralTurns ?? 2);
    await page.getByRole('button', { name: 'More turns', exact: true }).click();
    await page.waitForFunction(t => window.verbRoom.store.view.pathShapePreview.params.spiralTurns === t + 1, turns);
    await page.getByRole('radio', { name: 'Clockwise (CW)', exact: true }).click();
    await page.waitForFunction(() => window.verbRoom.store.view.pathShapePreview.params.clockwise === true);
    assert.equal(await page.getByRole('radio', { name: 'Clockwise (CW)', exact: true }).getAttribute('aria-checked'), 'true');
    await page.getByRole('radio', { name: 'Out → In → Out', exact: true }).click();
    await page.waitForFunction(() => window.verbRoom.store.view.pathShapePreview.params.spiralOutIn === false);

    // layout audit at three block widths: no overlapping text, nothing outside the block, two columns in a wide block
    const audit = () => {
      const wrap = document.querySelector('.path-shape-wrap');
      const leaves = [...wrap.querySelectorAll('span,button,input,[role=slider],.dd')].filter(e => e.offsetParent && e.getBoundingClientRect().width > 0)
        .filter((e, _, all) => !all.some(o => o !== e && e.contains(o)));
      const w = wrap.getBoundingClientRect(), bad = [];
      for (let i = 0; i < leaves.length; i++) {
        const a = leaves[i].getBoundingClientRect();
        if (a.right > w.right + 1 || a.left < w.left - 1) bad.push(`outside ${leaves[i].textContent || leaves[i].className}`);
        for (let j = i + 1; j < leaves.length; j++) {
          const b = leaves[j].getBoundingClientRect();
          if (Math.min(a.right, b.right) - Math.max(a.left, b.left) > 1.5 && Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top) > 1.5) bad.push(`${leaves[i].textContent} × ${leaves[j].textContent}`);
        }
      }
      const labels = [...wrap.querySelectorAll('.path-shape-flabel')].filter(e => e.scrollWidth > e.clientWidth + 1 && !e.title);
      const cols = getComputedStyle(wrap.querySelector('[data-shape-group="size"] .path-shape-grid')).gridTemplateColumns.split(' ').length;
      return { width: Math.round(w.width), bad, untitled: labels.length, cols };
    };
    for (const [w, single] of [[1100, false], [1600, false], [1600, true]]) {
      await page.setViewportSize({ width: w, height: 1200 });
      if (single) await page.addStyleTag({ content: '.selected-card .card-grid{grid-template-columns:minmax(0,1fr)!important}' });
      await page.waitForTimeout(120);
      const r = await page.evaluate(audit);
      assert.deepEqual(r.bad, [], `no overlaps at ${r.width}px`);
      assert.equal(r.untitled, 0, 'clipped labels carry a title');
      assert.equal(r.cols, r.width >= 300 ? 2 : 1, `slider columns at ${r.width}px`);
      await page.locator('.path-shape-wrap').screenshot({ path: path.join(SHOTS_DIR, `shape-spiral-${r.width}px.png`) });
    }
  });
});
