import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { existsSync } from 'node:fs';
import { serve } from '../scripts/serve.mjs';
import { pickOption } from './browser-helpers.mjs';
import { validator, readFixture } from './helpers.mjs';
import { createMockBridge } from '../src/bridge/mock.js';
import { createStore } from '../src/state/store.js';

test('portal contract and mock preserve legacy documents, bounds and identity', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();
  assert.equal('portals' in store.state.document, false);
  for (const payload of [{ op: 'portal.create' }, { op: 'portal.set', id: 1 }, { op: 'portal.delete', id: 1 }]) {
    const envelope = { schemaVersion: 1, sessionId: 'test', kind: 'command', requestId: 'p', payload };
    assert.throws(() => validator.assert(envelope));
    validator.assert({ ...envelope, baseRevision: '1' });
    assert.throws(() => validator.assert({ ...envelope, baseRevision: '1', payload: { ...payload, unexpected: true } }));
  }
  const add = () => store.command({ op: 'portal.create' });
  const { portalId: id } = (await add()).payload.details;
  const get = () => store.state.document.portals?.[0];
  const initial = get();
  assert.deepEqual(initial, {
    id, name: 'FX portal', type: 'echo', enabled: true, positionM: [0, 0, 2],
    azimuthDeg: -90, widthM: 8, levelDb: -3,
    echo: { enabled: true, delayMode: 'distance', delayMs: 70, feedback: 0.34, taps: 5,
      diffusion: 0.60, damping: 0.58, spread: 0.65, modDepth: 0.20 },
    dispersion: { enabled: false, lengthMs: 15, centreHz: 1000, widthOct: 3, direction: 'down', buildUp: false, effectiveMs: 15 },
    order: ['echo', 'dispersion']
  });
  const set = patch => store.command({ op: 'portal.set', id, ...patch });
  let request = 0;
  const sendRaw = payload => bridge.send({ schemaVersion: 1, sessionId: 'test', kind: 'command',
    requestId: `invalid-portal-${++request}`, baseRevision: store.state.revision, payload });
  for (const payload of [
    { op: 'portal.create', type: 'pitch' }, { op: 'portal.set', id, type: 'pitch' },
    { op: 'portal.set', id }, { op: 'portal.set', id, echo: {} },
    { op: 'portal.set', id: 999, enabled: true },
    { op: 'portal.set', id, echo: { feedback: 0.86 } },
    { op: 'portal.set', id, positionM: [0, 0, -1] }
  ]) assert.equal((await sendRaw(payload)).payload.code, 'invalid');
  await set({ echo: { delayMode: 'time', taps: 8 } });
  assert.deepEqual(get().echo, { ...initial.echo, delayMode: 'time', taps: 8 });
  await store.command({ op: 'history.undo' });
  assert.deepEqual(get(), initial);
  await store.command({ op: 'history.redo' });
  assert.equal(get().echo.delayMode, 'time');
  store.setView({ portalEdit: id }, false);
  await store.command({ op: 'portal.delete', id });
  assert.equal(store.view.portalEdit, null);
  assert.equal('portals' in store.state.document, false);
  await store.command({ op: 'history.undo' });
  assert.equal(get().id, id);
  await store.command({ op: 'history.redo' });
  assert.equal('portals' in store.state.document, false);
  assert.ok((await add()).payload.details.portalId > id);
  for (let i = 1; i < 8; i++) await add();
  assert.equal(store.state.document.portals.length, 8);
  assert.equal((await add()).payload.code, 'budgetExceeded');
  const saved = store.state.document.portals;
  await store.command({ op: 'comparison.capture', slot: 'A' });
  await store.command({ op: 'comparison.activate', slot: 'B' });
  store.setView({ portalEdit: saved[0].id }, false);
  await store.command({ op: 'portal.delete', id: saved[0].id });
  await store.command({ op: 'comparison.activate', slot: 'A' });
  assert.deepEqual(store.state.document.portals, saved);
  store.setView({ portalEdit: saved[0].id }, false);
  await bridge.selectFixture('default-physical');
  assert.equal(store.view.portalEdit, null);
  assert.equal('portals' in store.state.document, false);
});

test('Portals inspector sliders and gestures in all four projections through the mock bridge', async t => {
  const require = createRequire(import.meta.url);
  const candidates = [process.env.PLAYWRIGHT_MODULE, 'playwright',
    'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package'].filter(Boolean);
  let playwright;
  for (const candidate of candidates) {
    try { playwright = require(candidate); break; } catch {}
  }
  assert.ok(playwright, 'Playwright module is available');
  const executablePath = process.env.CHROME_PATH || [
    'C:/Program Files/Google/Chrome/Application/chrome.exe',
    'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe'
  ].find(existsSync);
  const { server, url } = await serve();
  t.after(() => new Promise(resolve => server.close(resolve)));
  const browser = await playwright.chromium.launch({ headless: true, executablePath });
  t.after(() => browser.close());
  const page = await browser.newPage({ viewport: { width: 1280, height: 820 } });
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.goto(`${url}/?dev=0#edit`);
  await page.waitForFunction(() => window.verbRoom?.store.ready);
  await page.getByRole('tab', { name: 'Scene', exact: true }).click();
  await page.getByRole('button', { name: /Portals \(Preview\)/ }).click();
  const add = page.getByRole('button', { name: 'Add FX portal', exact: true });
  await add.click();
  const panel = page.locator('.portals-panel');
  await panel.getByRole('slider', { name: 'X', exact: true }).waitFor();
  assert.equal(await panel.locator('input[type="number"]').count(), 0);
  assert.equal(await panel.locator('.value-slider .track[role="slider"]').count(), 16);
  assert.equal(await panel.locator('.value-slider .readout').count(), 16);
  const edit = async (label, value, path, expected = value) => {
    const field = panel.locator('.readout').and(panel.getByLabel(`${label} value`, { exact: true }));
    await field.dblclick();
    await field.fill(String(value));
    await field.press('Enter');
    await page.waitForFunction(({ path, expected }) => {
      const portal = window.verbRoom.store.state.document.portals[0];
      return path.reduce((value, key) => value?.[key], portal) === expected;
    }, { path, expected });
  };
  await edit('X', 2, ['positionM', 0]);
  await edit('Extra delay', 95, ['echo', 'delayMs']);
  await pickOption(page, 'Portal Delay mode', 'Time');
  await page.waitForFunction(() => window.verbRoom.store.state.document.portals[0].echo.delayMode === 'time');
  await edit('Delay', 120, ['echo', 'delayMs']);
  await edit('Feedback', 54, ['echo', 'feedback'], 0.54);
  await panel.getByRole('slider', { name: 'Feedback', exact: true }).press('Shift+ArrowRight');
  await page.waitForFunction(() => {
    const p = window.verbRoom.store.state.document.portals[0];
    return p.positionM[0] === 2 && p.echo.delayMode === 'time' && p.echo.delayMs === 120 && p.echo.feedback === 0.55;
  });
  const info = () => page.evaluate(() => {
    const { store } = window.verbRoom;
    return { position: store.state.document.portals[0].positionM, depth: store.telemetry['history.changed'].undoDepth };
  });
  const dragFromPortal = async (dx, dy) => {
    const [x, y] = await page.evaluate(async () => {
      const { project } = await import('/src/viewport/camera.js');
      const { store } = window.verbRoom;
      const rect = document.querySelector('.viewport canvas').getBoundingClientRect();
      const p = project(store.state.document.portals[0].positionM, store.view.camera, rect.width, rect.height);
      return [rect.x + p[0], rect.y + p[1]];
    });
    await page.mouse.move(x, y);
    await page.mouse.down();
    await page.mouse.move(x + dx, y + dy, { steps: 6 });
  };
  const command = op => page.evaluate(op => window.verbRoom.store.command({ op }), op);
  const projection = async view => {
    await page.evaluate(view => window.verbRoom.store.setView({ projection: view }, false), view);
    await page.waitForFunction(view => window.verbRoom.store.view.camera?.view === view, view);
    await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
  };
  for (const view of ['plan', '3d', 'front', 'side']) {
    await projection(view);
    assert.equal(await page.locator('.viewport[data-render-error]').count(), 0);
    const before = await info();
    await dragFromPortal(view === 'side' ? 0 : 45, view === 'front' || view === 'side' ? -22 : 22);
    await page.mouse.up();
    await page.waitForFunction(depth => window.verbRoom.store.telemetry['history.changed'].undoDepth === depth + 1, before.depth);
    const moved = await info();
    if (view === 'front') {
      assert.ok(moved.position[0] > before.position[0]);
      assert.equal(moved.position[1], before.position[1]);
      assert.ok(moved.position[2] > before.position[2]);
    } else if (view === 'side') {
      assert.deepEqual(moved.position.slice(0, 2), before.position.slice(0, 2));
      assert.ok(moved.position[2] > before.position[2]);
    } else {
      assert.notDeepEqual(moved.position.slice(0, 2), before.position.slice(0, 2));
      assert.equal(moved.position[2], before.position[2]);
    }
    await command('history.undo');
    assert.deepEqual(await info(), before);
    await command('history.redo');
    assert.deepEqual(await info(), moved);
  }

  const before = await info();
  await dragFromPortal(0, -22);
  await page.waitForFunction(z => window.verbRoom.store.state.document.portals[0].positionM[2] > z, before.position[2]);
  await page.keyboard.press('Escape');
  await page.mouse.up();
  await page.waitForFunction(position => JSON.stringify(window.verbRoom.store.state.document.portals[0].positionM) === JSON.stringify(position), before.position);
  assert.deepEqual(await info(), before);
  await page.keyboard.press('Delete');
  await page.waitForFunction(() => !window.verbRoom.store.state.document.portals && window.verbRoom.store.view.portalEdit === null);
  for (let i = 1; i <= 8; i++) {
    await add.click();
    await page.waitForFunction(count => window.verbRoom.store.state.document.portals?.length === count, i);
  }
  assert.equal(await add.isDisabled(), true);
  assert.deepEqual(errors, []);
});
