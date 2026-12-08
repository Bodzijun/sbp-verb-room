import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { existsSync } from 'node:fs';
import { mkdir, writeFile } from 'node:fs/promises';
import { join } from 'node:path';
import { serve } from '../scripts/serve.mjs';
import { validator, readFixture } from './helpers.mjs';
import { createMockBridge, FIXTURES } from '../src/bridge/mock.js';
import { createStore } from '../src/state/store.js';
import { DISPERSION_DEFAULTS, PORTAL_MODULE_ORDER } from '../src/state/portal-modules.js';

const FX_FIXTURE = 'portal-out-targets';

test('R061-D5 FX portal fixtures and contract 1.3 document defaults', async t => {
  const read = async name => {
    if (name !== 'snapshot.default-physical') return readFixture(name);
    const copy = structuredClone(await readFixture(`snapshot.${FX_FIXTURE}`));
    const state = copy.messages.find(m => m.kind === 'snapshot').payload;
    state.capabilities.contractMinor = 3;
    delete state.capabilities.features['portals.modules'];
    state.document.portals = state.document.portals.slice(0, 1);
    const [legacy] = state.document.portals;
    delete legacy.order;
    delete legacy.dispersion;
    delete legacy.echo.enabled;
    validator.assert(copy.messages.find(m => m.kind === 'snapshot'));
    return copy;
  };
  const bridge = await createMockBridge({ read, validator, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();
  assert.equal(store.state.capabilities.contractMinor, 4);
  assert.equal(store.state.capabilities.features['portals.modules'].available, true);
  const [legacy] = store.state.document.portals;
  assert.equal(legacy.echo.enabled, true);
  assert.deepEqual(legacy.dispersion, { ...DISPERSION_DEFAULTS, effectiveMs: 15 });
  assert.deepEqual(legacy.order, PORTAL_MODULE_ORDER);

  const fixtures = await Promise.all(FIXTURES.filter(name => !['energy-result', 'error-resync'].includes(name))
    .map(name => readFixture(`snapshot.${name}`)));
  for (const fixture of fixtures) {
    const message = fixture.messages.find(m => m.kind === 'snapshot');
    validator.assert(message);
    for (const portal of message.payload.document.portals ?? []) {
      assert.equal(portal.type, 'echo');
      assert.equal(typeof portal.echo.enabled, 'boolean');
      assert.deepEqual([...portal.order].sort(), ['dispersion', 'echo']);
      assert.equal(typeof portal.dispersion.effectiveMs, 'number');
    }
  }
  await bridge.selectFixture(FX_FIXTURE);
  const [before, solo, geometry] = store.state.document.portals;
  assert.deepEqual([before.echo.enabled, before.dispersion.enabled, before.dispersion.buildUp, before.order],
    [true, true, true, ['dispersion', 'echo']]);
  assert.deepEqual([solo.id, solo.echo.enabled, solo.dispersion.enabled, solo.dispersion.effectiveMs], [7, false, true, 33.6]);
  assert.deepEqual([geometry.echo.enabled, geometry.dispersion.enabled], [false, false]);
});

test('R061-D5 mock module patch validation, order normalization and undo/redo', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();
  const { portalId: id } = (await store.command({ op: 'portal.create' })).payload.details;
  const portal = () => store.state.document.portals[0];
  const depth = () => store.telemetry['history.changed'].undoDepth;
  assert.equal(portal().name, 'FX portal');
  assert.equal(store.telemetry['history.changed'].undoLabel, 'Create FX portal');
  const initial = portal(), originalDepth = depth();
  let request = 0;
  for (const [patch, field] of [
    [{ type: 'dispersive' }, 'type'], [{ dispersive: {} }, 'dispersive'], [{ echo: { enabled: 1 } }, 'echo.enabled'],
    [{ dispersion: 3 }, 'dispersion'], [{ dispersion: { enabled: 1 } }, 'dispersion.enabled'],
    [{ dispersion: { lengthMs: -1 } }, 'dispersion.lengthMs'], [{ dispersion: { lengthMs: 101 } }, 'dispersion.lengthMs'],
    [{ dispersion: { centreHz: 99 } }, 'dispersion.centreHz'], [{ dispersion: { centreHz: 8001 } }, 'dispersion.centreHz'],
    [{ dispersion: { widthOct: 0.4 } }, 'dispersion.widthOct'], [{ dispersion: { widthOct: 6.1 } }, 'dispersion.widthOct'],
    [{ dispersion: { direction: 'sideways' } }, 'dispersion.direction'], [{ dispersion: { buildUp: 1 } }, 'dispersion.buildUp'],
    [{ dispersion: { lengthMs: 40, effectiveMs: 40 } }, 'dispersion'], [{ effectiveMs: 40 }, 'effectiveMs'],
    [{ order: ['echo', 'echo'] }, 'order'], [{ order: 'echo' }, 'order'], [{ order: ['pitch'] }, 'order']
  ]) {
    const payload = { op: 'portal.set', id, ...patch };
    const reply = await bridge.send({ schemaVersion: 1, sessionId: 'test', kind: 'command',
      requestId: `fx-invalid-${++request}`, baseRevision: store.state.revision, payload });
    assert.equal(reply.payload.code, 'invalid', JSON.stringify(payload));
    assert.equal(reply.payload.field, field, JSON.stringify(payload));
  }
  assert.deepEqual(portal(), initial);
  assert.equal(depth(), originalDepth);

  const set = patch => store.command({ op: 'portal.set', id, ...patch });
  await set({ echo: { enabled: false }, order: ['dispersion'], dispersion: {
    enabled: true, lengthMs: 60, centreHz: 2000, widthOct: 6, direction: 'up', buildUp: true
  } });
  const changed = portal();
  assert.deepEqual(changed.echo, { ...initial.echo, enabled: false });
  assert.deepEqual(changed.order, ['dispersion', 'echo']);
  assert.equal(changed.dispersion.effectiveMs, 8.2);
  assert.equal(depth(), originalDepth + 1);
  await store.command({ op: 'history.undo' });
  assert.deepEqual(portal(), initial);
  await store.command({ op: 'history.redo' });
  assert.deepEqual(portal(), changed);
  await set({ order: [], dispersion: { enabled: false } });
  assert.deepEqual(portal().order, PORTAL_MODULE_ORDER);
  assert.equal(portal().dispersion.effectiveMs, 60);
  assert.equal(portal().dispersion.buildUp, true);
  await set({ dispersion: { enabled: true, lengthMs: 0 } });
  assert.equal(portal().dispersion.effectiveMs, 0);
});

function layoutAudit() {
  const panel = document.querySelector('.portals-panel');
  const nodes = [...panel.querySelectorAll('span,button,input,p,h3,h4,[role=slider]')]
    .filter(node => node.getBoundingClientRect().width > 0);
  const leaves = nodes.filter(node => !nodes.some(other => other !== node && node.contains(other)));
  const boxes = leaves.map(node => ({ node, rect: node.getBoundingClientRect() }));
  const label = node => node.getAttribute('aria-label') || node.textContent.trim() || node.className;
  const overlaps = [];
  for (const [i, { node, rect: a }] of boxes.entries()) {
    for (const { node: other, rect: b } of boxes.slice(i + 1)) {
      if (Math.min(a.right, b.right) - Math.max(a.left, b.left) > 1.5 && Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top) > 1.5)
        overlaps.push(`${label(node)} × ${label(other)}`);
    }
  }
  const { width, left, right } = panel.getBoundingClientRect();
  const outside = boxes.filter(({ rect }) => rect.left < left - 1 || rect.right > right + 1).map(({ node }) => label(node));
  const clipped = leaves.filter(node => node.clientWidth > 0 && node.tagName !== 'INPUT' &&
    node.scrollWidth > node.clientWidth + 1 && getComputedStyle(node).textOverflow !== 'ellipsis').map(label);
  return { width, overlaps, outside, clipped };
}

test('R061-D5 Portals panel: FX controls, ordered tags, keyboard reorder and three viewport widths', { timeout: 120000 }, async t => {
  const require = createRequire(import.meta.url);
  let playwright;
  for (const candidate of [process.env.PLAYWRIGHT_MODULE, 'playwright', 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package'].filter(Boolean)) {
    try { playwright = require(candidate); break; } catch {}
  }
  assert.ok(playwright, 'Playwright module is available');
  const executablePath = process.env.CHROME_PATH || ['C:/Program Files/Google/Chrome/Application/chrome.exe',
    'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe'].find(existsSync);
  const { server, url } = await serve();
  t.after(() => new Promise(resolve => server.close(resolve)));
  const browser = await playwright.chromium.launch({ headless: true, executablePath });
  t.after(() => browser.close());
  const page = await browser.newPage({ viewport: { width: 1400, height: 1300 } });
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.goto(`${url}/?dev=0&fixture=${FX_FIXTURE}#edit`);
  await page.waitForFunction(() => window.verbRoom?.store.ready);
  await page.getByRole('tab', { name: 'Scene', exact: true }).click();
  await page.getByRole('button', { name: /Portals \(Preview\)/ }).click();
  const panel = page.locator('.portals-panel');
  const echo = panel.locator('[data-module=echo]');
  const dispersion = panel.locator('[data-module=dispersion]');
  const buildUp = dispersion.getByRole('switch', { name: 'Build-up' });
  const command = payload => page.evaluate(p => window.verbRoom.store.command(p), payload);
  const trace = () => page.evaluate(() => window.verbRoom.bridge.audit.filter(a => a.direction === 'out' && a.message.payload?.op?.startsWith('portal.'))
    .map(a => a.message.payload));
  const portal = () => page.evaluate(() => window.verbRoom.store.state.document.portals.find(p => p.id === window.verbRoom.store.view.portalEdit));
  const depth = () => page.evaluate(() => window.verbRoom.store.telemetry['history.changed'].undoDepth);
  const until = (fn, arg) => page.waitForFunction(fn, arg);
  const cards = () => panel.locator('[data-module]').evaluateAll(items => items.map(item => item.dataset.module));
  const entry = id => panel.locator(`.portal-item[data-portal-id="${id}"]`);
  const tags = id => entry(id).locator('.portal-tag').allTextContents();
  const slider = name => dispersion.getByRole('slider', { name, exact: true });

  assert.deepEqual(await tags(3), ['Disp', 'Echo']);
  assert.deepEqual(await tags(7), ['Disp']);
  assert.deepEqual(await tags(2), ['Geometry', 'Off']);
  await panel.getByRole('button', { name: 'Add FX portal', exact: true }).click();
  await echo.getByRole('slider', { name: 'Feedback', exact: true }).waitFor();
  const { id } = await portal();
  assert.equal((await portal()).name, 'FX portal');
  assert.deepEqual(await tags(id), ['Echo']);
  assert.equal(await panel.getByRole('combobox', { name: 'Portal Type' }).count(), 0);
  assert.equal(await buildUp.isDisabled(), true);
  await dispersion.getByRole('switch', { name: 'Dispersion Enabled' }).click();
  await until(() => document.querySelector('.portal-tag-dispersion') && !document.querySelector('.portal-build-up button').disabled);
  assert.deepEqual((await trace()).at(-1), { op: 'portal.set', id, dispersion: { enabled: true } });
  assert.deepEqual(await tags(id), ['Echo', 'Disp']);

  const beforeReorder = await depth();
  const up = dispersion.getByRole('button', { name: 'Move Dispersion up' });
  const down = dispersion.getByRole('button', { name: 'Move Dispersion down' });
  assert.equal(await down.isDisabled(), true);
  await up.press('Enter');
  await until(n => window.verbRoom.store.telemetry['history.changed'].undoDepth === n + 1, beforeReorder);
  assert.deepEqual(await cards(), ['dispersion', 'echo']);
  assert.deepEqual(await tags(id), ['Disp', 'Echo']);
  assert.deepEqual((await trace()).at(-1), { op: 'portal.set', id, order: ['dispersion', 'echo'] });
  assert.equal(await up.isDisabled(), true);
  assert.equal(await down.evaluate(node => document.activeElement === node), true);
  await command({ op: 'history.undo' });
  assert.deepEqual(await cards(), ['echo', 'dispersion']);
  await command({ op: 'history.redo' });
  assert.deepEqual(await cards(), ['dispersion', 'echo']);
  await down.press('Space');
  await until(() => document.querySelector('.portal-module')?.dataset.module === 'echo');
  await echo.getByRole('button', { name: 'Collapse Echo' }).click();
  await echo.getByRole('button', { name: 'Expand Echo' }).click();
  await echo.getByRole('slider', { name: 'Feedback', exact: true }).waitFor();
  await buildUp.click();
  await until(() => document.querySelector('.portal-build-up button').getAttribute('aria-checked') === 'true');
  assert.deepEqual((await trace()).at(-1), { op: 'portal.set', id, dispersion: { buildUp: true } });

  for (const [name, lo, hi] of [['Length', 0, 100], ['Frequency', 100, 8000], ['Width', 0.5, 6]]) {
    assert.equal(await slider(name).getAttribute('aria-valuemin'), String(lo));
    assert.equal(await slider(name).getAttribute('aria-valuemax'), String(hi));
  }
  const edit = async (name, key, value) => {
    const field = dispersion.getByRole('textbox', { name: `${name} value`, exact: true });
    await field.dblclick();
    await field.fill(String(value));
    await field.press('Enter');
    await until(({ id, key, value }) => window.verbRoom.store.state.document.portals.find(p => p.id === id).dispersion[key] === value, { id, key, value });
    assert.deepEqual((await trace()).at(-1), { op: 'portal.set', id, dispersion: { [key]: value } });
  };
  await edit('Length', 'lengthMs', 60);
  await edit('Width', 'widthOct', 6);
  const frequency = slider('Frequency');
  const startDepth = await depth();
  await frequency.click({ position: { x: (await frequency.boundingBox()).width / 2, y: 3 } });
  await until(n => window.verbRoom.store.telemetry['history.changed'].undoDepth === n + 1, startDepth);
  assert.ok(Math.abs((await portal()).dispersion.centreHz - Math.sqrt(100 * 8000)) < 40, 'track midpoint uses a log scale');
  const resetDepth = await depth();
  await frequency.dblclick();
  await until(n => window.verbRoom.store.telemetry['history.changed'].undoDepth === n + 1, resetDepth);
  assert.equal((await portal()).dispersion.centreHz, 1000);
  assert.deepEqual((await trace()).at(-1), { op: 'portal.set', id, dispersion: { centreHz: 1000 } });
  await edit('Frequency', 'centreHz', 2000);
  await dispersion.getByRole('button', { name: 'Up', exact: true }).click();
  await panel.getByText('60 ms (effective 8.2 ms) · limited by section budget', { exact: true }).waitFor();
  assert.deepEqual((await trace()).at(-1), { op: 'portal.set', id, dispersion: { direction: 'up' } });
  await echo.getByRole('switch', { name: 'Echo Enabled' }).click();
  await panel.getByText('Off — geometry only', { exact: true }).waitFor();
  assert.equal(await echo.getByRole('slider').count(), 0);
  assert.equal(await buildUp.isDisabled(), true);
  assert.match(await buildUp.getAttribute('aria-description'), /Enable Echo and Dispersion/);
  assert.equal(await buildUp.getAttribute('aria-checked'), 'true');
  assert.deepEqual((await trace()).at(-1), { op: 'portal.set', id, echo: { enabled: false } });
  await dispersion.getByRole('switch', { name: 'Dispersion Enabled' }).click();
  await until(id => document.querySelector(`.portal-item[data-portal-id="${id}"] .portal-tag-geometry`), id);
  assert.deepEqual((await trace()).at(-1), { op: 'portal.set', id, dispersion: { enabled: false } });

  const shots = process.env.VERB_FX_PORTAL_SHOTS;
  if (shots) await mkdir(shots, { recursive: true });
  const audit = [];
  await command({ op: 'portal.set', id: 3, name: 'Stage echo with a fairly long name to check wrapping' });
  await command({ op: 'portal.set', id, echo: { enabled: true }, dispersion: { ...DISPERSION_DEFAULTS, enabled: true } });
  for (const width of [1400, 1000, 760]) {
    await page.setViewportSize({ width, height: 1300 });
    await page.evaluate(() => window.verbRoom.store.setView({ portalEdit: null }, false));
    await panel.locator('.portal-list').waitFor();
    if (shots) await panel.screenshot({ path: join(shots, `${width}-list.png`) });
    for (const [portalId, name, first] of [[id, 'echo-dispersion', 'echo'], [3, 'dispersion-first', 'dispersion'], [7, 'dispersion-only-limited', 'echo'], [2, 'geometry', 'echo']]) {
      await entry(portalId).click();
      await until(first => document.querySelector('.portal-module')?.dataset.module === first, first);
      if (portalId === 7) await panel.getByText('60 ms (effective 33.6 ms) · limited by section budget', { exact: true }).waitFor();
      const { width: panelWidth, ...layout } = await page.evaluate(layoutAudit);
      assert.deepEqual(layout, { overlaps: [], outside: [], clipped: [] }, `${width}px ${name}`);
      audit.push({ width, panelWidth, name, ...layout });
      if (shots) await panel.screenshot({ path: join(shots, `${width}-${name}.png`) });
    }
  }
  if (shots) await writeFile(join(shots, 'audit.json'), JSON.stringify(audit, null, 2) + '\n');

  await page.evaluate(id => {
    const { store, bridge } = window.verbRoom;
    bridge.setFeature('portals.modules', { available: false, status: 'unavailable', reasonCode: 'test-off' });
    store.setView({ portalEdit: id }, false);
  }, id);
  await panel.getByRole('slider', { name: 'Taps', exact: true }).waitFor();
  assert.equal(await panel.locator('[data-module]').count(), 0);
  assert.deepEqual(errors, []);
});
