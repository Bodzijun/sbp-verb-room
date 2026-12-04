import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { validator, readFixture } from './helpers.mjs';
import { serve } from '../scripts/serve.mjs';
import { createMockBridge } from '../src/bridge/mock.js';
import { createStore } from '../src/state/store.js';
import {
  computeModulationTelemetry, driverMeta, normalizeRoute, previewRouteDriverRaw, simulateMidiOut, supportsModRoute
} from '../src/components/modulation-model.js';

const snapshot = async () => structuredClone((await readFixture('snapshot.spatial-routing')).messages.find(m => m.kind === 'snapshot').payload);

test('A2 schema permits legacy snapshots and conditionally validates spatial references', async () => {
  for (const name of ['snapshot.zones-creative', 'snapshot.zones-midi-creative', 'snapshot.spatial-routing'])
    validator.assert(await readFixture(name), 'fixture');
  const state = await snapshot();
  const route = state.document.modulation.routes[2];
  assert.ok(supportsModRoute(state, route));
  delete state.capabilities.features['modulation.spatialRouting'];
  assert.ok(!supportsModRoute(state, route), 'minor 3 alone does not authorize the driver');
  assert.ok(supportsModRoute(state, { driver: 'distanceToListener' }));
  const checkInput = r => validator.errors(r, 'command', 'ModRouteInput');
  assert.deepEqual(checkInput(route), []);
  const { refObject, ...missing } = route;
  assert.ok(checkInput(missing).length);
  assert.deepEqual(checkInput({ ...missing, enabled: false }), []);
  assert.deepEqual(validator.errors(missing, 'state', 'ModRoute'), []);
  assert.ok(checkInput({ ...route, refObject: 32 }).length);
  assert.ok(checkInput({ ...route, driver: 'heightAboveFloor' }).length);
  assert.ok(checkInput({ ...missing, object: 32, driver: 'angleOffAxis' }).length);
  assert.equal(normalizeRoute({ ...route, driver: 'x' }).refObject, undefined);
  assert.equal(normalizeRoute({ ...route, refObject: 0 }).refObject, 0);
  assert.deepEqual(['heightAboveFloor', 'angleOffAxis', 'sourceToSourceDistance'].map(id => driverMeta(id).defaultIn),
    [[0, 3], [0, 180], [0, 15]]);
});

test('A2 mock reads overlapping floor plates, horizontal yaw and 3D source separation', async () => {
  const s = await snapshot();
  const [height, angle, distance] = s.document.modulation.routes;
  const verts = [[0, 0], [3, 0], [3, 3], [0, 3]];
  s.document.scene.floorZones = [null, 1, 2].map(heightM => ({ heightM, vertices: verts }));
  s.document.scene.ceilingZones = [{ heightM: 2.5, vertices: verts }];
  const v = s.parameters.values;
  Object.assign(v, { s1x: 3, s1y: 1, s1z: 3, s1az: 0, s2x: 6, s2y: 5, s2z: 15, lx: 3, ly: 1, lz: 6, laz: 133, size: 150 });
  assert.deepEqual([height, angle, distance].map(r => previewRouteDriverRaw(s, r)), [1, 90, 13]);
  v.s1z = 1.25;
  assert.equal(previewRouteDriverRaw(s, height), 0.25);
  v.s1x = 3.01;
  assert.equal(previewRouteDriverRaw(s, height), 1.25);
  assert.equal(previewRouteDriverRaw(s, { ...height, object: 32 }), 4);
  Object.assign(v, { lx: 5, ly: 1, lz: 1.25, s1az: 180 });
  assert.equal(previewRouteDriverRaw(s, angle), 180);
  v.s1az = 0;
  assert.equal(previewRouteDriverRaw(s, angle), 0);
  distance.refObject = 31;
  const telem = computeModulationTelemetry(s);
  assert.deepEqual(telem.routes[2], { raw: 0, value: 0, active: false });
  assert.equal(telem.previews[2].raw, null);
});

test('A2 mock reindexes reference, disables on deletion, restores by Undo and releases MIDI Gate', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, fixture: 'spatial-routing', delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();
  const routes = () => store.state.document.modulation.routes;
  const original = structuredClone(routes()[2]);
  const command = async p => (await store.command(p)).kind;
  assert.equal(await command({ op: 'modulation.setRoute', index: 2, route: { ...original, refObject: 0 } }), 'error');
  assert.equal(await command({ op: 'source.remove', index: 1 }), 'ack');
  assert.equal(routes()[2].refObject, undefined);
  assert.equal(routes()[2].enabled, false);
  assert.equal(await command({ op: 'history.undo' }), 'ack');
  assert.deepEqual(routes()[2], original);

  const memo = [];
  const gate = { ...original, midi: { mode: 'gate' } };
  assert.equal(simulateMidiOut([gate], [{ active: true, norm: 1 }], memo)[0].last[0], 0x90);
  const release = simulateMidiOut([{ ...gate, refObject: 2 }], [{ active: true, norm: 0 }], memo)[0];
  assert.equal(release.last[0], 0x80);
  assert.equal(release.count, 2);
});

test('A2 docked and floating editors share the reference picker and respect a legacy host', { timeout: 60000 }, async () => {
  const require = createRequire(import.meta.url);
  const pw = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve({ port: 0 });
  let browser;
  try {
    browser = await pw.chromium.launch({
      headless: true, executablePath: process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe'
    });
    const page = await browser.newPage({ viewport: { width: 1280, height: 760 }, reducedMotion: 'reduce' });
    const errors = [];
    page.setDefaultTimeout(8000);
    page.on('pageerror', e => errors.push(e.message));
    await page.goto(`${url}/?fixture=spatial-routing&dev=0`);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    const tab = page.locator('.bottom-modulation');
    const panel = page.locator('.mod-editor-panel');
    const row = index => tab.locator(`[data-route-index="${index}"]`);
    const options = () => page.locator('.dd-popup [role=option]');
    const combo = (container, name) => container.getByRole('combobox', { name, exact: true });
    await page.getByRole('tab', { name: 'Modulation' }).click();
    await page.evaluate(() => window.verbRoom.store.setView({ modFilter: 'all', modRoute: 2 }));
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.modulation.routes.length), 3);
    await combo(tab, 'Reference source').click();
    assert.deepEqual(await options().allTextContents(), ['02 Reference']);
    await page.keyboard.press('Escape');

    await page.locator('.viewport-toolbar [data-focus-key="viewport-mod-toggle"]').click();
    await combo(panel, 'Reference source').waitFor();
    await page.keyboard.press('Escape');
    await combo(tab, 'Modulation driver').click();
    await options().getByText('Height above floor', { exact: true }).click();
    await page.waitForFunction(() => window.verbRoom.store.state.document.modulation.routes[2].driver === 'heightAboveFloor');
    const route = await page.evaluate(() => window.verbRoom.store.state.document.modulation.routes[2]);
    assert.deepEqual(route.curve.inputRange, [0, 3]);
    assert.equal(route.refObject, undefined);
    await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
    await combo(tab, 'Reference source').waitFor();
    await page.evaluate(() => window.verbRoom.store.command({ op: 'source.remove', index: 1 }));
    await combo(tab, 'Reference source').getByText('Missing reference').waitFor();
    await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
    await combo(tab, 'Reference source').getByText('02 Reference').waitFor();
    await row(1).click();
    assert.equal(await combo(tab, 'Reference source').count(), 0);
    await combo(tab, 'Driver object').click();
    assert.ok(!(await options().allTextContents()).includes('Listener'));
    await page.keyboard.press('Escape');

    await page.route('**/src/bridge/mock.js', async request => {
      const response = await request.fetch();
      const body = (await response.text()).replace(
        "state.capabilities.features['modulation.spatialRouting'] = { available: true, status: 'available' };",
        "delete state.capabilities.features['modulation.spatialRouting'];"
      );
      await request.fulfill({ response, body });
    });
    await page.reload();
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    await page.getByRole('tab', { name: 'Modulation' }).click();
    await page.evaluate(() => window.verbRoom.store.setView({ modFilter: 'all', modRoute: 2 }));
    await tab.getByText('Read-only. This route requires spatial routing support from the plug-in.').waitFor();
    assert.equal(await combo(tab, 'Reference source').count(), 0);
    assert.equal(await row(2).getByRole('button', { name: 'Delete route 3' }).isDisabled(), true);
    await tab.getByRole('button', { name: 'Add modulation route' }).click();
    await page.waitForFunction(() => window.verbRoom.store.state.document.modulation.routes.length === 4);
    await combo(tab, 'Modulation driver').click();
    assert.ok(!(await options().allTextContents()).includes('Height above floor'));
    assert.deepEqual(errors, []);
  } finally {
    await browser?.close();
    server.close();
  }
});

test('A3 Direct occlusion validates a source and reports unavailable in the mock', async t => {
  const fixture = await readFixture('snapshot.direct-occlusion');
  validator.assert(fixture, 'fixture');
  const s = fixture.messages.find(m => m.kind === 'snapshot').payload;
  const [route] = s.document.modulation.routes;
  assert.deepEqual(validator.errors(route, 'command', 'ModRouteInput'), []);
  for (const [schema, name] of [['state', 'ModRoute'], ['command', 'ModRouteInput']])
    assert.ok(validator.errors({ ...route, object: 32 }, schema, name).length);
  assert.deepEqual(driverMeta(route.driver).defaultIn, [0, 100]);
  assert.equal(driverMeta(route.driver).unit, '% · 1 kHz');
  const { routes, previews } = computeModulationTelemetry(s);
  assert.deepEqual(routes, [{ raw: 0, value: 0, active: false }]);
  assert.equal(previews[0].raw, null);

  const bridge = await createMockBridge({ read: readFixture, validator, fixture: 'direct-occlusion', delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();
  await assert.rejects(store.command({ op: 'modulation.setRoute', index: 0, route: { ...route, object: 32 } }), /Contract validation/);
  assert.equal((await store.command({ op: 'modulation.setRoute', index: 0, route })).kind, 'ack');
  const status = store.telemetry['status.load']?.modulation?.routes?.[0];
  assert.deepEqual(status, { raw: 0, value: 0, active: false });
});

test('A3 docked and floating editors distinguish unavailable from a live zero or 75 percent', { timeout: 60000 }, async () => {
  const require = createRequire(import.meta.url);
  const pw = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve({ port: 0 });
  let browser;
  try {
    browser = await pw.chromium.launch({
      headless: true, executablePath: process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe'
    });
    const page = await browser.newPage({ viewport: { width: 1280, height: 760 }, reducedMotion: 'reduce' });
    page.setDefaultTimeout(8000);
    await page.goto(`${url}/?fixture=direct-occlusion&dev=0`);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    await page.getByRole('tab', { name: 'Modulation' }).click();
    await page.evaluate(() => window.verbRoom.store.setView({ modFilter: 'all', modRoute: 0 }));
    const tab = page.locator('.bottom-modulation');
    const panel = page.locator('.mod-editor-panel');
    const raw = panel.locator('.mod-live-val').first();
    const row = tab.locator('[data-route-index="0"]');
    await row.getByText('—', { exact: true }).first().waitFor();
    await page.locator('.viewport-toolbar [data-focus-key="viewport-mod-toggle"]').click();
    await panel.getByText('Driver unavailable', { exact: true }).waitFor();
    assert.equal(await raw.textContent(), '—');
    assert.equal(await panel.getByRole('combobox', { name: 'Modulation driver' }).textContent(), 'Direct occlusion');

    // Inject the same wire shape sent by the native engine.
    await page.evaluate(() => {
      const store = window.verbRoom.store;
      store.telemetry['status.load'].modulation.routes[0] = { raw: 75, value: 0.75, active: true };
      store.setView({ modRoute: 0 });
    });
    await panel.locator('.mod-live-val').filter({ hasText: '75.0 % · 1 kHz' }).waitFor();
    await row.locator('[title*="driver 75.0 % · 1 kHz"]').waitFor();
    await page.evaluate(() => {
      const store = window.verbRoom.store;
      store.telemetry['status.load'].modulation.routes[0] = { raw: 0, value: 0, active: true };
      store.setView({ modRoute: 0 });
    });
    await panel.locator('.mod-live-val').filter({ hasText: '0 % · 1 kHz' }).waitFor();
    await panel.getByText('Live', { exact: true }).waitFor();
  } finally {
    await browser?.close();
    server.close();
  }
});
