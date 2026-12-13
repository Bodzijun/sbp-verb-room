// R070-C4: Scene States (Preview) UI unit tests, Playwright browser scenarios, layout audit & screenshots.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { existsSync } from 'node:fs';
import { mkdir } from 'node:fs/promises';
import { join } from 'node:path';
import { serve } from '../scripts/serve.mjs';
import { validator, readFixture } from './helpers.mjs';
import { createMockBridge } from '../src/bridge/mock.js';
import { createStore } from '../src/state/store.js';
import {
  BAKE_PAUSED_REASON,
  BAKE_PAUSED_STATUS,
  MOTION_TAIL_FIXED_BADGE,
  effectiveSurfaceDisplay,
  evaluateStateAxis,
  findSurfaceOverrideInKey,
  hasBakedTable,
  humanizeSceneStatesReason,
  isOpenApertureMaterial,
  mapSceneStatesStatus,
  materialDisplayName,
  resolveSoundingStateKey,
  resolveSurfaceOverrideTargets,
  stateKeyColour,
  suggestNewKeyPosition
} from '../src/state/scene-states.js';
import { bakeFooterText, pathBakeView } from '../src/components/path-bake.js';
import { viewportPalette } from '../src/viewport/palette.js';

test('R070-C4 unit: key model, interpolation, override priority, material labels and viewport display', () => {
  assert.equal(materialDisplayName('Open'), 'Open aperture');
  assert.equal(materialDisplayName('Curtain_heavy_wall'), 'Heavy wall curtain (opaque)');
  assert.equal(materialDisplayName('Curtain_light_wall'), 'Light wall curtain (opaque)');
  assert.equal(materialDisplayName('Wooden_door'), 'Wooden door');

  assert.equal(isOpenApertureMaterial({ name: 'Open', alpha: [0,0,0,0,0,0,0], tau: [1,1,1,1,1,1,1] }), true);
  assert.equal(isOpenApertureMaterial({ name: 'CustomOpen', alpha: [0,0,0,0,0,0,0], tau: [1,1,1,1,1,1,1] }), true);
  assert.equal(isOpenApertureMaterial({ name: 'Curtain_heavy_wall', alpha: [0.35,0.55,0.72,0.8,0.82,0.8,0.75], tau: [0,0,0,0,0,0,0] }), false);

  const axis2 = { id: 1, name: 'Door', interp: 'linear', minMs: 50, keys: [
    { index: 0, pos: 0, name: 'Base', overrides: [] },
    { index: 1, pos: 1, name: 'Open', overrides: [] }
  ] };
  assert.equal(suggestNewKeyPosition(axis2), 0.5);
  assert.equal(suggestNewKeyPosition({ ...axis2, keys: [{ index: 0, pos: 0, name: 'Base', overrides: [] }, { index: 1, pos: 0.4, name: 'Mid', overrides: [] }] }), 1);

  const lin = evaluateStateAxis(axis2, 0.25);
  assert.equal(lin.keyA.index, 0);
  assert.equal(lin.keyB.index, 1);
  assert.ok(Math.abs(lin.weightB - 0.25) < 1e-9);
  assert.equal(lin.dominantKey.index, 0);

  const sm = evaluateStateAxis({ ...axis2, interp: 'smooth' }, 0.25);
  // smoothstep(0.25) = 0.0625 * (3 - 0.5) = 0.15625
  assert.ok(Math.abs(sm.weightB - 0.15625) < 1e-9);
  assert.equal(evaluateStateAxis(axis2, 0.75).dominantKey.index, 1);
  assert.equal(evaluateStateAxis(axis2, 1.4).dominantKey.index, 1);
  assert.equal(evaluateStateAxis(axis2, -0.2).dominantKey.index, 0);

  // Override priority: group beats base material; key 0 holds no overrides.
  const scene = {
    materials: [
      { name: 'Wooden_door', classId: 2, alpha: [0.1,0.1,0.1,0.1,0.1,0.1,0.1], tau: [0,0,0,0,0,0,0], scatterLF: 0.1, scatterHF: 0.2 },
      { name: 'Open', classId: 7, alpha: [0,0,0,0,0,0,0], tau: [1,1,1,1,1,1,1], scatterLF: 0, scatterHF: 0 },
      { name: 'Curtain_heavy_wall', classId: 4, alpha: [0.35,0.55,0.72,0.8,0.82,0.8,0.75], tau: [0,0,0,0,0,0,0], scatterLF: 0.2, scatterHF: 0.6 }
    ],
    walls: [
      { a: [0, 0], b: [2, 0], zBottomM: 0, zTopM: 3, material: 0, editor: { name: 'Door', group: 'Studio_Door', hidden: false, locked: false } },
      { a: [2, 0], b: [5, 0], zBottomM: 0, zTopM: 3, material: 0, editor: { name: 'Other wood', group: '', hidden: false, locked: false } }
    ]
  };
  const key1 = {
    index: 1, pos: 1, name: 'Open',
    overrides: [
      { target: { material: 0 }, material: 2 },
      { target: { group: 'Studio_Door' }, material: 1 }
    ]
  };
  const doorOv = findSurfaceOverrideInKey(scene, { kind: 'wall', index: 0 }, key1);
  assert.equal(doorOv.scope, 'group');
  assert.equal(doorOv.material.name, 'Open');
  const otherOv = findSurfaceOverrideInKey(scene, { kind: 'wall', index: 1 }, key1);
  assert.equal(otherOv.scope, 'material');
  assert.equal(otherOv.material.name, 'Curtain_heavy_wall');
  assert.equal(findSurfaceOverrideInKey(scene, { kind: 'wall', index: 0 }, { index: 0, pos: 0, name: 'Base', overrides: [] }), null);

  const targets = resolveSurfaceOverrideTargets(scene, [{ kind: 'wall', index: 0 }, { kind: 'wall', index: 1 }]);
  assert.deepEqual(targets.map(t => t.target), [{ group: 'Studio_Door' }, { material: 0 }]);

  const fullAxis = { ...axis2, keys: [axis2.keys[0], key1] };
  const roles = viewportPalette({});
  const d0 = effectiveSurfaceDisplay(scene, { kind: 'wall', index: 0 }, { axis: fullAxis, evalState: evaluateStateAxis(fullAxis, 0), x: 0, editKeyIndex: 1, preferences: {}, roles, role: 'wall' });
  assert.equal(d0.hasOverride, true);
  assert.equal(d0.inEditKey, true);
  assert.equal(d0.dashColour, stateKeyColour(1));
  assert.equal(d0.openFactor, 0);
  const dHalf = effectiveSurfaceDisplay(scene, { kind: 'wall', index: 0 }, { axis: fullAxis, evalState: evaluateStateAxis(fullAxis, 0.5), x: 0.5, editKeyIndex: null, preferences: {}, roles, role: 'wall' });
  assert.ok(Math.abs(dHalf.openFactor - 0.5) < 1e-6);
  const d1 = effectiveSurfaceDisplay(scene, { kind: 'wall', index: 0 }, { axis: fullAxis, evalState: evaluateStateAxis(fullAxis, 1), x: 1, editKeyIndex: null, preferences: {}, roles, role: 'wall' });
  assert.equal(d1.colour, roles.opening);
  assert.equal(d1.openFactor, 1);
  assert.equal(d1.isOpen, true);
});

test('R070-C4 unit: status-to-badge mapping, reasonCodes and Bake pause view', () => {
  const baseState = {
    capabilities: { features: { 'scene.states': { available: true, status: 'preview', limits: { axes: 1, keys: 3, overrides: 32, stateMemoryMB: 256 } } } },
    document: { scene: { stateAxes: [{ id: 1, name: 'Door', interp: 'linear', minMs: 50, keys: [
      { index: 0, pos: 0, name: 'Base', overrides: [] },
      { index: 1, pos: 0.5, name: 'Half', overrides: [] },
      { index: 2, pos: 1, name: 'Open', overrides: [] }
    ] }] } },
    load: {}
  };

  // Unavailable capability
  const unavail = mapSceneStatesStatus({ ...baseState, capabilities: { features: { 'scene.states': { available: false, status: 'unavailable', reasonCode: 'feature-unavailable' } } } }, {});
  assert.equal(unavail.available, false);
  assert.equal(unavail.phaseLabel, 'Unavailable');

  // Empty scene (no axis)
  const empty = mapSceneStatesStatus({ ...baseState, document: { scene: {} } }, {});
  assert.equal(empty.available, true);
  assert.equal(empty.hasAxis, false);
  assert.equal(empty.phaseLabel, 'No states');

  // Preparing + Motion fixed + Bake paused + near-budget memory
  const prep = mapSceneStatesStatus(baseState, {
    'status.load': {
      sceneStates: {
        phase: 'preparing',
        keys: [{ index: 0, state: 'ready' }, { index: 1, state: 'preparing' }, { index: 2, state: 'preparing' }],
        motionTailFixed: true,
        bakePaused: true,
        extraMemoryMB: 224.5,
        reasonCode: 'state-rebuilding'
      }
    }
  });
  assert.equal(prep.phaseLabel, 'Preparing (1/3)');
  assert.equal(prep.memoryWarn, true);
  assert.equal(prep.reasonText, 'Updating state tails…');
  assert.deepEqual(prep.badges.map(b => b.text), [MOTION_TAIL_FIXED_BADGE, BAKE_PAUSED_STATUS]);

  // Every C0/C1/C3b/C3c reasonCode produces readable English text
  for (const code of ['engine-not-connected', 'state-rebuilding', 'state-memory-budget', 'state-build-failed', 'state-motion-fixed', 'state-no-axis', 'state-base-key-readonly']) {
    assert.ok(humanizeSceneStatesReason(code).length > 5, code);
  }

  // R070-C3c: selectedKey precedence over x evaluation, null = none sounding, absent = fallback to x
  const stateAtZero = { ...baseState, sceneState: { values: [0, 0, 0, 0], effective: [0, 0, 0, 0] } };
  assert.equal(resolveSoundingStateKey(stateAtZero, {
    'status.load': { sceneStates: { phase: 'ready', keys: [], motionTailFixed: false, bakePaused: false, extraMemoryMB: 0, selectedKey: 2 } }
  }), 2, 'explicit selectedKey overrides x=0 evaluation');
  assert.equal(resolveSoundingStateKey(stateAtZero, {
    'status.load': { sceneStates: { phase: 'preparing', keys: [], motionTailFixed: false, bakePaused: false, extraMemoryMB: 0, selectedKey: null } }
  }), null, 'selectedKey: null means no key is sounding');
  const stateAtOne = { ...baseState, sceneState: { values: [1, 0, 0, 0], effective: [1, 0, 0, 0] } };
  assert.equal(resolveSoundingStateKey(stateAtOne, {
    'status.load': { sceneStates: { phase: 'ready', keys: [], motionTailFixed: false, bakePaused: false, extraMemoryMB: 0 } }
  }), 2, 'omitted selectedKey falls back to evaluateStateAxis(x)');
  assert.equal(resolveSoundingStateKey(stateAtOne, {
    'status.load': { sceneStates: { phase: 'ready', keys: [], motionTailFixed: true, bakePaused: false, extraMemoryMB: 0 } }
  }), 0, 'omitted selectedKey with motionTailFixed falls back to key 0');

  // Bake pause preserves baked status without erasing table
  const vPaused = pathBakeView({ state: 'baked', name: 'Source 1', object: 0 }, 0, { bakePaused: true });
  assert.equal(vPaused.text, BAKE_PAUSED_STATUS);
  assert.equal(vPaused.warn, true);
  assert.equal(vPaused.paused, true);
  assert.equal(bakeFooterText({ state: 'baked', name: 'Source 1', object: 0 }, { bakePaused: true }), BAKE_PAUSED_STATUS);
  assert.equal(bakeFooterText({ state: 'notBaked', object: -1 }, { bakePaused: true }), '');
  assert.equal(hasBakedTable({ load: {} }, { 'status.load': { pathBake: { state: 'baked' } } }), true);
  assert.equal(hasBakedTable({ load: {} }, { 'status.load': { pathBake: { state: 'notBaked' } } }), false);
});

test('R070-C4 unit: mock bridge 0.7 presets, bakePaused preservation and record/bake gating', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();

  // Catalog includes Open + opaque wall curtains
  await store.command({ op: 'catalogs.list' });
  const catNames = (store.telemetry['catalogs.list']?.materials || []).map(m => m.name);
  assert.ok(catNames.includes('Open'));
  assert.ok(catNames.includes('Curtain_heavy_wall'));
  assert.ok(catNames.includes('Curtain_light_wall'));

  // Seed baked table, then create axis + override with Curtain_heavy_wall
  bridge.setBakeStatus({ state: 'baked', name: 'Source 1', object: 0, percent: 100, bakeSource: 'drawn' });
  assert.equal(hasBakedTable(store.state, store.telemetry), true);
  assert.equal((await store.command({ op: 'sceneStates.setAxis', name: 'Curtains' })).kind, 'ack');
  assert.equal(store.telemetry['status.load']?.sceneStates?.bakePaused, false, 'empty axis with 0 overrides does not pause bake');

  const rOv = await store.command({ op: 'sceneStates.setOverride', key: 1, target: { material: 0 }, material: 'Curtain_heavy_wall' });
  assert.equal(rOv.kind, 'ack');
  const addedMat = store.state.document.scene.materials.find(m => m.name === 'Curtain_heavy_wall');
  assert.ok(addedMat);
  assert.deepEqual(addedMat.tau, [0, 0, 0, 0, 0, 0, 0]);
  assert.deepEqual(addedMat.alpha, [0.35, 0.55, 0.72, 0.8, 0.82, 0.8, 0.75]);
  assert.equal(store.telemetry['status.load']?.sceneStates?.bakePaused, true);
  assert.equal(store.telemetry['status.load']?.pathBake?.state, 'baked', 'saved baked table preserved while paused');

  // Both path.bake and path.recordPass rejected with BAKE_PAUSED_REASON
  const rBake = await store.command({ op: 'path.bake', object: 0 });
  assert.equal(rBake.kind, 'error');
  assert.equal(rBake.payload.code, 'notReady');
  assert.equal(rBake.payload.message, BAKE_PAUSED_REASON);
  const rRec = await store.command({ op: 'path.recordPass' });
  assert.equal(rRec.kind, 'error');
  assert.equal(rRec.payload.code, 'notReady');
  assert.equal(rRec.payload.message, BAKE_PAUSED_REASON);

  // Removing states restores bakePaused = false with baked table still intact
  assert.equal((await store.command({ op: 'sceneStates.removeAxis' })).kind, 'ack');
  assert.equal(store.telemetry['status.load']?.sceneStates?.bakePaused, false);
  assert.equal(store.telemetry['status.load']?.pathBake?.state, 'baked');
});

function layoutAudit(selector) {
  const panel = document.querySelector(selector);
  if (!panel) return { missing: true };
  const nodes = [...panel.querySelectorAll('span,button,input,p,small,h3,h4,[role=slider]')]
    .filter(node => {
      if (node.classList.contains('state-audition-tick')) return false;
      const r = node.getBoundingClientRect();
      return r.width > 0 && r.height > 0;
    });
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

test('R070-C4 browser: Scene States panel, Key Edit Mode, Audition, viewport, badges, Bake pause, unavailable & layout', { timeout: 120000 }, async t => {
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
  const page = await browser.newPage({ viewport: { width: 1360, height: 900 } });
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));

  const shots = process.env.VERB_R070_C4_SHOTS;
  if (shots) await mkdir(shots, { recursive: true });
  const snap = async name => { if (shots) await page.screenshot({ path: join(shots, name) }); };

  const until = (fn, arg) => page.waitForFunction(fn, arg);
  const auditOps = () => page.evaluate(() => window.verbRoom.bridge.audit
    .filter(a => a.direction === 'out' && a.message.kind === 'command')
    .map(a => a.message.payload));

  // 1. Empty scene (default-physical): "No states" + "Add axis"
  await page.goto(`${url}/?dev=0#edit-scene`);
  await page.waitForFunction(() => window.verbRoom?.store.ready);
  await page.getByRole('button', { name: /Scene States \(Preview\)/ }).click();
  const panel = page.locator('.scene-states-panel');
  await panel.locator('[data-state-add-axis]').waitFor();
  assert.match(await panel.textContent(), /No states/);
  await snap('01-panel-empty.png');

  // 2. Add axis, rename, switch interp, add 3rd key, test limits & Undo/Redo
  const linkRes = await page.evaluate(() => window.verbRoom.store.command({ op: 'surface.link', refs: [{ kind: 'wall', index: 1 }, { kind: 'wall', index: 2 }], groupName: 'Studio_Door' }));
  assert.equal(linkRes.kind, 'ack');
  await panel.locator('[data-state-add-axis]').click();
  await panel.locator('[data-state-key-select="1"]').waitFor();

  const axisName = panel.getByRole('textbox', { name: 'State control name', exact: true });
  await axisName.fill('Temp');
  await axisName.press('Escape');
  assert.equal(await axisName.inputValue(), 'State 1', 'Esc reverts axis name');
  await axisName.fill('Studio Door');
  await axisName.press('Enter');
  await until(() => window.verbRoom.store.state.document.scene.stateAxes?.[0]?.name === 'Studio Door');

  await panel.locator('[data-state-interp="smooth"]').click();
  await until(() => window.verbRoom.store.state.document.scene.stateAxes?.[0]?.interp === 'smooth');

  // With 2 keys, key 1 remove button is disabled (min 2 keys) and key 0 has no remove button
  assert.equal(await panel.locator('[data-state-remove-key="0"]').count(), 0);
  assert.equal(await panel.locator('[data-state-remove-key="1"]').isDisabled(), true);

  // Add key 2 (Half @ 0.50, from base) -> 3 keys reached, + Add key becomes disabled
  await panel.locator('[data-state-add-key-toggle]').click();
  await panel.locator('[data-state-new-key-name]').fill('Half');
  await panel.locator('[data-state-new-key-pos]').fill('0.50');
  await panel.locator('[data-state-add-key-submit]').click();
  await until(() => window.verbRoom.store.state.document.scene.stateAxes?.[0]?.keys?.length === 3);
  assert.equal(await panel.locator('[data-state-add-key-toggle]').isDisabled(), true);
  assert.equal(await panel.locator('[data-state-remove-key="2"]').isDisabled(), false);

  // R070-C3c: Inline key rename, reposition, validation errors & selectedKey sounding indicator
  assert.equal(await panel.locator('[data-state-key-name="0"]').count(), 0, 'Key 0 has no inline rename input');
  assert.equal(await panel.locator('[data-state-key-pos="0"]').count(), 0, 'Key 0 has no inline pos input');

  // Empty name error -> Escape clears and restores
  const k1Name = panel.locator('[data-state-key-name="1"]');
  const k1Pos = panel.locator('[data-state-key-pos="1"]');
  const k1Err = panel.locator('[data-state-key-error="1"]');
  await k1Name.fill('   ');
  await k1Name.press('Enter');
  await k1Err.waitFor({ state: 'visible' });
  assert.match(await k1Err.textContent(), /Enter a key name/);
  await k1Name.press('Escape');
  assert.equal(await k1Name.inputValue(), 'State 2');
  assert.equal(await k1Err.isHidden(), true);

  // Duplicate position error (key 2 is at 0.50) -> backend error shown inline
  await k1Pos.fill('0.50');
  await k1Pos.press('Enter');
  await k1Err.waitFor({ state: 'visible' });
  assert.match(await k1Err.textContent(), /already exists/i);
  await k1Pos.press('Escape');
  assert.equal(await k1Pos.inputValue(), '1.00');

  // Valid inline rename + reposition (moves key 1 from 1.00 -> 0.25 ahead of key 2 @ 0.50), then Undo both cleanly
  await k1Name.fill('Open Door');
  await k1Name.press('Enter');
  await until(() => window.verbRoom.store.state.document.scene.stateAxes?.[0]?.keys?.find(k => k.index === 1)?.name === 'Open Door');
  await panel.locator('[data-state-key-pos="1"]').fill('0.25');
  await panel.locator('[data-state-key-pos="1"]').press('Enter');
  await until(() => {
    const ks = window.verbRoom.store.state.document.scene.stateAxes?.[0]?.keys || [];
    return ks.length === 3 && ks[1].index === 1 && Math.abs(ks[1].pos - 0.25) < 1e-6 && ks[2].index === 2;
  });
  // Sounding indicator follows selectedKey (override selectedKey=2 even at x=0 -> key 2 Live; null -> none Live)
  await page.evaluate(() => window.verbRoom.bridge.setSceneStatesStatus({
    phase: 'ready',
    keys: [{ index: 0, state: 'ready' }, { index: 1, state: 'ready' }, { index: 2, state: 'ready' }],
    motionTailFixed: false,
    bakePaused: false,
    extraMemoryMB: 24,
    selectedKey: 2,
    values: [0, 0, 0, 0],
    effective: [0, 0, 0, 0]
  }));
  await until(() => document.querySelector('[data-state-key-index="2"]')?.dataset.sounding === 'true'
    && document.querySelector('[data-state-key-index="0"]')?.dataset.sounding === 'false');
  await snap('c3c-inline-edit-selectedkey.png');

  await page.evaluate(() => window.verbRoom.bridge.setSceneStatesStatus({
    phase: 'preparing',
    keys: [{ index: 0, state: 'preparing' }, { index: 1, state: 'preparing' }, { index: 2, state: 'preparing' }],
    motionTailFixed: false,
    bakePaused: false,
    extraMemoryMB: 0,
    selectedKey: null,
    values: [0, 0, 0, 0],
    effective: [0, 0, 0, 0]
  }));
  await until(() => [...document.querySelectorAll('[data-state-key-index]')].every(el => el.dataset.sounding === 'false'));

  // Restore mock auto-status & undo the 2 setKey edits so downstream C4 checks see original "State 2" @ 1.00
  await page.evaluate(async () => {
    window.verbRoom.bridge.setSceneStatesStatus(null);
    await window.verbRoom.store.command({ op: 'history.undo' });
    await window.verbRoom.store.command({ op: 'history.undo' });
  });
  await until(() => {
    const ks = window.verbRoom.store.state.document.scene.stateAxes?.[0]?.keys || [];
    return ks.length === 3 && ks[2].index === 1 && ks[2].name === 'State 2' && Math.abs(ks[2].pos - 1) < 1e-6;
  });

  // Exit auto-entered edit mode on key 2 to capture clean 3-key panel shot
  await page.keyboard.press('Escape');
  await until(() => window.verbRoom.store.view.stateKeyEdit == null);
  await snap('02-panel-states-ready.png');

  // 3. Key Edit Mode: click key 1 -> toolbar chip -> select Door wall -> pick Open aperture -> clear × -> re-apply -> Esc
  await panel.locator('[data-state-key-select="1"]').click();
  const chip = page.locator('[data-state-edit-chip="1"]');
  await chip.waitFor();
  assert.match(await chip.textContent(), /Editing: State 2/);

  const baseWallMatBefore = await page.evaluate(() => {
    const sc = window.verbRoom.store.state.document.scene;
    return sc.materials[sc.walls[1].material].name;
  });
  await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'wall', index: 1 }] }));
  const banner = page.locator('[data-state-override-banner="1"]');
  await banner.waitFor();
  assert.match(await banner.textContent(), /Studio_Door/);
  assert.match(await banner.textContent(), /\(inherited\)/);

  // Check 0.7 material labels in Material Picker (Open aperture + opaque wall curtains, no duplicate Open_aperture)
  const picker = page.locator('.material-picker');
  const openBtn = picker.locator('[data-material-name="Open"]');
  assert.equal(await openBtn.count(), 1);
  assert.equal((await openBtn.textContent()).trim(), 'Open aperture');
  assert.equal(await picker.locator('[data-material-name="Open_aperture"]').count(), 0);
  assert.match(await picker.locator('[data-material-name="Curtain_heavy_wall"]').textContent(), /Heavy wall curtain \(opaque\)/);
  assert.match(await picker.locator('[data-material-name="Curtain_light_wall"]').textContent(), /Light wall curtain \(opaque\)/);

  const opsBeforePick = (await auditOps()).length;
  await openBtn.click();
  await until(() => window.verbRoom.store.state.document.scene.stateAxes?.[0]?.keys?.find(k => k.index === 1)?.overrides?.length === 1);
  const pickOps = (await auditOps()).slice(opsBeforePick);
  assert.ok(pickOps.some(p => p.op === 'sceneStates.setOverride' && p.key === 1 && p.material === 'Open'));
  assert.ok(!pickOps.some(p => p.op === 'surface.applyPreset'), 'Key Edit Mode must never overwrite base material');
  const baseWallMatAfter = await page.evaluate(() => {
    const sc = window.verbRoom.store.state.document.scene;
    return sc.materials[sc.walls[1].material].name;
  });
  assert.equal(baseWallMatAfter, baseWallMatBefore);
  assert.match(await page.locator('[data-state-override-summary]').textContent(), /Base: .+ → State 2: Open aperture/);
  await snap('03-key-edit-mode-inspector.png');

  // Clear override via × button
  await page.locator('[data-clear-state-override]').click();
  await until(() => window.verbRoom.store.state.document.scene.stateAxes?.[0]?.keys?.find(k => k.index === 1)?.overrides?.length === 0);
  assert.match(await page.locator('[data-state-override-summary]').textContent(), /\(inherited\)/);

  // Re-apply Open aperture override for viewport audition verification
  await picker.locator('[data-material-name="Open"]').click();
  await until(() => window.verbRoom.store.state.document.scene.stateAxes?.[0]?.keys?.find(k => k.index === 1)?.overrides?.length === 1);

  // Exit Key Edit Mode via Esc and confirm normal base material picking still works
  await page.keyboard.press('Escape');
  await until(() => window.verbRoom.store.view.stateKeyEdit == null);
  assert.equal(await page.locator('[data-state-edit-chip]').count(), 0);
  assert.equal(await page.locator('[data-state-override-banner]').count(), 0);

  const opsBeforeBasePick = (await auditOps()).length;
  await picker.locator('[data-material-name="Curtain_light_wall"]').click();
  await until(() => {
    const sc = window.verbRoom.store.state.document.scene;
    return sc.materials[sc.walls[1].material].name === 'Curtain_light_wall';
  });
  assert.ok((await auditOps()).slice(opsBeforeBasePick).some(p => p.op === 'surface.applyPreset' && p.preset === 'Curtain_light_wall'));
  await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
  await until(prev => {
    const sc = window.verbRoom.store.state.document.scene;
    return sc.materials[sc.walls[1].material].name === prev;
  }, baseWallMatBefore);

  // 4. Audition 0 -> 0.5 -> 1.0 (no Undo) + Viewport dashed override & semi-transparent Open aperture + Host sync
  await page.getByRole('tab', { name: 'Scene', exact: true }).click();
  const track = panel.locator('[data-state-audition-track]');
  await track.waitFor();
  const depthBeforeAud = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed'].undoDepth);
  const box = await track.boundingBox();
  await page.mouse.move(box.x + box.width * 0.5, box.y + box.height / 2);
  await page.mouse.down();
  // Host update while dragging must not clobber the active drag
  await page.evaluate(() => window.verbRoom.bridge.setSceneStateValue(0.1));
  await page.mouse.move(box.x + box.width * 0.99, box.y + box.height / 2);
  await page.mouse.up();
  await until(() => (window.verbRoom.store.state.sceneState?.values?.[0] ?? 0) > 0.95);
  const depthAfterAud = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed'].undoDepth);
  assert.equal(depthAfterAud, depthBeforeAud, 'Audition writes st1 without creating an Undo step');
  await until(() => Number(document.querySelector('.viewport')?.dataset.stateOverridesDrawn || 0) >= 1
    && Number(document.querySelector('.viewport')?.dataset.stateOpenDrawn || 0) >= 1);
  await snap('04-viewport-audition-open.png');

  // External host automation updates Audition slider & eff display cleanly
  await page.evaluate(() => window.verbRoom.bridge.setSceneStateValue(0.35, 0.62));
  await until(() => document.querySelector('.state-audition-readout')?.value === '0.35');
  assert.equal((await panel.locator('.state-audition-eff').textContent()).trim(), 'eff 0.62');

  // 5. Badges: Motion On -> "States: tail fixed in Motion (Preview)" + Bake paused
  await page.evaluate(() => window.verbRoom.store.command({ op: 'tail.setMotion', enabled: true }));
  await until(() => document.querySelector('[data-state-badge="motion-tail-fixed"]')
    && document.querySelector('[data-state-badge="bake-paused"]')
    && document.querySelector('[data-viewport-state-badge="motion-tail-fixed"]'));
  assert.equal((await page.locator('[data-state-badge="motion-tail-fixed"]').textContent()).trim(), MOTION_TAIL_FIXED_BADGE);
  assert.equal((await page.locator('[data-state-badge="bake-paused"]').textContent()).trim(), BAKE_PAUSED_STATUS);
  assert.equal((await page.locator('[data-viewport-state-badge="motion-tail-fixed"]').textContent()).trim(), MOTION_TAIL_FIXED_BADGE);
  await snap('05-badges-motion-and-bake-paused.png');

  // Turn Motion off so Bake buttons are tested purely under Scene States bakePaused
  await page.evaluate(() => window.verbRoom.store.command({ op: 'tail.setMotion', enabled: false }));
  await until(() => !document.querySelector('[data-state-badge="motion-tail-fixed"]'));
  await page.evaluate(() => {
    window.verbRoom.bridge.setBakeStatus({ state: 'baked', name: 'Source 1', object: 0, percent: 100, bakeSource: 'drawn' });
    window.verbRoom.store.setView({ page: 'main', selection: [{ kind: 'source', index: 0 }] });
  });
  const bakeBtn = page.locator('[data-bake-path="0"]');
  const recBtn = page.locator('[data-record-pass="0"]');
  await bakeBtn.waitFor();
  assert.equal(await bakeBtn.isDisabled(), true);
  assert.equal(await recBtn.isDisabled(), true);
  assert.equal(await bakeBtn.getAttribute('title'), BAKE_PAUSED_REASON);
  assert.equal(await recBtn.getAttribute('title'), BAKE_PAUSED_REASON);
  assert.match(await page.locator('.path-bake-status').textContent(), /Bake paused: Scene States/);
  await snap('05b-bake-paused-main.png');

  // 6. Remove states with confirmation + Undo/Redo
  await page.evaluate(() => window.verbRoom.store.setView({ page: 'edit', inspectorTab: 'scene', selection: [] }));
  await panel.locator('[data-state-remove-axis]').click();
  await panel.locator('[data-state-remove-confirm]').click();
  await panel.locator('[data-state-add-axis]').waitFor();
  assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.scene.stateAxes), undefined);
  await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
  await panel.locator('[data-state-key-select="1"]').waitFor();
  await page.evaluate(() => window.verbRoom.store.command({ op: 'history.redo' }));
  await panel.locator('[data-state-add-axis]').waitFor();

  // 7. Baked-table warning confirmation before creating states
  await page.evaluate(() => {
    window.verbRoom.store.view.stateBakeWarnAck = false;
    window.verbRoom.bridge.setBakeStatus({ state: 'baked', name: 'Source 1', object: 0, percent: 100, bakeSource: 'drawn' });
  });
  await panel.locator('[data-state-add-axis]').click();
  const confirmBox = panel.locator('[data-state-bake-confirm-box]');
  await confirmBox.waitFor();
  assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.scene.stateAxes), undefined, 'axis not created before confirmation');
  await snap('07-baked-table-confirm.png');
  await panel.locator('[data-state-bake-confirm]').click();
  await panel.locator('[data-state-key-select="1"]').waitFor();

  // 8. Capability unavailable -> section marked "unavailable", zero errors
  await page.evaluate(() => window.verbRoom.bridge.setFeature('scene.states', { available: false, status: 'unavailable', reasonCode: 'feature-unavailable' }));
  await panel.locator('.unavailable').waitFor();
  assert.match(await page.locator('[data-acc="scene.sceneStates"] .acc-head').textContent(), /unavailable/i);
  await snap('06-capability-unavailable.png');

  // 9. Layout audit at 1400, 1000, 760 widths on snapshot.scene-states + live section header hint sync
  await page.evaluate(async () => {
    window.verbRoom.bridge.setFeature('scene.states', { available: true, status: 'preview', limits: { axes: 1, keys: 3, overrides: 32, stateMemoryMB: 256 } });
    await window.verbRoom.store.fixture('scene-states');
    window.verbRoom.store.setView({ page: 'edit', inspectorTab: 'scene', selection: [], stateKeyEdit: 1 });
  });
  await panel.locator('[data-state-edit-summary="1"]').waitFor();
  // Live header hint: preparing -> ready updates without rebuilding the section, both open and collapsed
  const hintLoc = page.locator('[data-acc="scene.sceneStates"] .acc-head [data-state-section-hint]');
  await hintLoc.waitFor();
  assert.equal((await hintLoc.textContent()).trim(), '3 / 3 · Ready');
  await page.evaluate(() => {
    window.__hintNodeBefore = document.querySelector('[data-acc="scene.sceneStates"] .acc-head [data-state-section-hint]');
    window.verbRoom.bridge.setSceneStatesStatus({
      phase: 'preparing',
      keys: [{ index: 0, state: 'ready' }, { index: 1, state: 'preparing' }, { index: 2, state: 'preparing' }],
      motionTailFixed: false,
      bakePaused: true,
      extraMemoryMB: 12.5,
      selectedKey: 0
    });
  });
  await until(() => document.querySelector('[data-acc="scene.sceneStates"] .acc-head [data-state-section-hint]')?.textContent?.trim() === '3 / 3 · Preparing (1/3)');
  assert.equal(await page.evaluate(() => window.__hintNodeBefore === document.querySelector('[data-acc="scene.sceneStates"] .acc-head [data-state-section-hint]')), true, 'header hint updates in place without re-rendering section');
  await page.evaluate(() => {
    window.verbRoom.bridge.setSceneStatesStatus({
      phase: 'ready',
      keys: [{ index: 0, state: 'ready' }, { index: 1, state: 'ready' }, { index: 2, state: 'ready' }],
      motionTailFixed: false,
      bakePaused: true,
      extraMemoryMB: 24.0,
      selectedKey: 0
    });
  });
  await until(() => document.querySelector('[data-acc="scene.sceneStates"] .acc-head [data-state-section-hint]')?.textContent?.trim() === '3 / 3 · Ready');
  // Also verify live update while accordion is collapsed
  await page.locator('[data-acc="scene.sceneStates"] .acc-head').click();
  await until(() => document.querySelector('[data-acc="scene.sceneStates"] .acc-head')?.getAttribute('aria-expanded') === 'false');
  await page.evaluate(() => {
    window.verbRoom.bridge.setSceneStatesStatus({
      phase: 'preparing',
      keys: [{ index: 0, state: 'preparing' }, { index: 1, state: 'preparing' }, { index: 2, state: 'preparing' }],
      motionTailFixed: false,
      bakePaused: true,
      extraMemoryMB: 4.0,
      selectedKey: null
    });
  });
  await until(() => document.querySelector('[data-acc="scene.sceneStates"] .acc-head [data-state-section-hint]')?.textContent?.trim() === '3 / 3 · Preparing (0/3)');
  await page.evaluate(() => window.verbRoom.bridge.setSceneStatesStatus(null));
  await until(() => document.querySelector('[data-acc="scene.sceneStates"] .acc-head [data-state-section-hint]')?.textContent?.trim() === '3 / 3 · Ready');
  await page.locator('[data-acc="scene.sceneStates"] .acc-head').click();
  await panel.locator('[data-state-edit-summary="1"]').waitFor();
  for (const width of [1400, 1000, 760]) {
    await page.setViewportSize({ width, height: 950 });
    const report = await page.evaluate(layoutAudit, '.scene-states-panel');
    assert.deepEqual(report.overlaps, [], `overlaps at ${width}px: ${JSON.stringify(report.overlaps)}`);
    assert.deepEqual(report.outside, [], `outside at ${width}px: ${JSON.stringify(report.outside)}`);
    assert.deepEqual(report.clipped, [], `clipped at ${width}px: ${JSON.stringify(report.clipped)}`);
  }

  assert.deepEqual(errors, [], `unexpected page errors: ${errors.join('; ')}`);
});
