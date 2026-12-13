// R070-D2: Scene States UX polish tests — zero "axis" in visible UI/aria/tooltips,
// Group/Material override target clarity, fixed-height non-jumping status across all phases,
// Main-window Scene State 1 slider copy (bidirectional sync & reserved slot), and 3D/Plan preview feedback.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { existsSync } from 'node:fs';
import { mkdir } from 'node:fs/promises';
import { join } from 'node:path';
import { serve } from '../scripts/serve.mjs';
import { WHATS_NEW } from '../src/about-data.js';
import { MOD_TARGETS } from '../src/components/modulation-model.js';
import {
  OVERRIDE_TARGET_HINT,
  effectiveSurfaceDisplay,
  evaluateStateAxis,
  humanizeSceneStatesReason,
  humanizeSceneStatesReasonTitle,
  mapSceneStatesStatus
} from '../src/state/scene-states.js';
import { viewportPalette } from '../src/viewport/palette.js';

const AXIS_WORD = /\baxes?\b/i;

test('R070-D2 unit: no "axis" in visible Scene States copy, non-jargon phases, Group/Material hint & surface visual model', () => {
  assert.match(OVERRIDE_TARGET_HINT, /Group/i);
  assert.match(OVERRIDE_TARGET_HINT, /Material/i);
  assert.ok(!AXIS_WORD.test(OVERRIDE_TARGET_HINT), 'OVERRIDE_TARGET_HINT must not mention axis');

  for (const line of WHATS_NEW) {
    assert.ok(!AXIS_WORD.test(line), `WHATS_NEW must not mention axis: ${line}`);
  }
  const modSceneState = MOD_TARGETS.find(t => t.id === 'sceneState');
  assert.ok(modSceneState && !AXIS_WORD.test(modSceneState.desc), `MOD_TARGETS sceneState desc must not mention axis: ${modSceneState?.desc}`);

  const allCodes = [
    'engine-not-connected', 'state-rebuilding', 'state-memory-budget', 'state-build-failed',
    'state-motion-fixed', 'state-no-axis', 'contract-minor-required', 'feature-unavailable',
    'state-axis-limit', 'state-key-limit', 'state-override-limit', 'state-base-key-immutable',
    'state-base-key-readonly', 'state-base-key-override', 'state-key-not-found', 'state-too-few-keys',
    'state-key-pos-duplicate', 'state-key-pos-out-of-range', 'state-unknown-group', 'state-unknown-material',
    'state-invalid-interp', 'state-minms-out-of-range', 'state-invalid-name'
  ];
  for (const code of allCodes) {
    const shortMsg = humanizeSceneStatesReason(code);
    const titleMsg = humanizeSceneStatesReasonTitle(code);
    assert.ok(!AXIS_WORD.test(shortMsg), `reason message for ${code} must not contain "axis": ${shortMsg}`);
    assert.ok(!AXIS_WORD.test(titleMsg), `reason title for ${code} must not contain "axis": ${titleMsg}`);
  }
  assert.equal(humanizeSceneStatesReason('state-rebuilding'), 'Updating state tails…');

  const baseState = {
    capabilities: { features: { 'scene.states': { available: true, status: 'preview', limits: { axes: 1, keys: 3, overrides: 32, stateMemoryMB: 256 } } } },
    document: {
      scene: {
        stateAxes: [{
          id: 1, name: 'Studio Door', interp: 'linear', minMs: 50,
          keys: [
            { index: 0, pos: 0, name: 'Closed', overrides: [] },
            { index: 1, pos: 1, name: 'Open', overrides: [] }
          ]
        }]
      }
    },
    load: {}
  };
  for (const [phase, reasonCode, expectedLabel] of [
    ['ready', '', 'Ready'],
    ['preparing', 'state-rebuilding', 'Preparing (1/2)'],
    ['stale', 'state-rebuilding', 'Updating'],
    ['unavailable', 'state-memory-budget', 'Unavailable']
  ]) {
    const mapped = mapSceneStatesStatus(baseState, {
      'status.load': {
        sceneStates: {
          phase,
          keys: [{ index: 0, state: 'ready' }, { index: 1, state: phase === 'ready' ? 'ready' : phase }],
          motionTailFixed: false,
          bakePaused: false,
          extraMemoryMB: 12,
          ...(reasonCode ? { reasonCode } : {})
        }
      }
    });
    assert.equal(mapped.phaseLabel, expectedLabel);
    assert.ok(mapped.statusNote.length > 0, `phase ${phase} always has a statusNote`);
    assert.ok(mapped.statusTitle.length > 0, `phase ${phase} always has a statusTitle`);
    assert.ok(!AXIS_WORD.test(mapped.phaseLabel) && !AXIS_WORD.test(mapped.statusNote) && !AXIS_WORD.test(mapped.statusTitle));
  }

  // Surface visual interpolation & badge model across x = 0, 0.5, 1
  const scene = {
    materials: [
      { name: 'Wooden_door', classId: 2, alpha: [0.1,0.1,0.1,0.1,0.1,0.1,0.1], tau: [0,0,0,0,0,0,0], scatterLF: 0.1, scatterHF: 0.2 },
      { name: 'Open', classId: 7, alpha: [0,0,0,0,0,0,0], tau: [1,1,1,1,1,1,1], scatterLF: 0, scatterHF: 0 },
      { name: 'Curtain_heavy_wall', classId: 4, alpha: [0.35,0.55,0.72,0.8,0.82,0.8,0.75], tau: [0,0,0,0,0,0,0], scatterLF: 0.2, scatterHF: 0.6 }
    ],
    walls: [
      { a: [0, 0], b: [2, 0], zBottomM: 0, zTopM: 2.2, material: 0, editor: { name: 'Studio Door', group: 'Studio_Door', hidden: false, locked: false } },
      { a: [2, 0], b: [6, 0], zBottomM: 0, zTopM: 3.2, material: 0, editor: { name: 'Curtain Wall', group: 'Curtain_Wall', hidden: false, locked: false } }
    ]
  };
  const axis = {
    id: 1, name: 'Studio Door', interp: 'linear', minMs: 50,
    keys: [
      { index: 0, pos: 0, name: 'Closed', overrides: [] },
      {
        index: 1, pos: 1, name: 'Open',
        overrides: [
          { target: { group: 'Studio_Door' }, material: 1 },
          { target: { group: 'Curtain_Wall' }, material: 2 }
        ]
      }
    ]
  };
  const roles = viewportPalette({});
  const doorAt = x => effectiveSurfaceDisplay(scene, { kind: 'wall', index: 0 }, { axis, evalState: evaluateStateAxis(axis, x), x, editKeyIndex: null, preferences: {}, roles, role: 'wall' });
  const curtainAt = x => effectiveSurfaceDisplay(scene, { kind: 'wall', index: 1 }, { axis, evalState: evaluateStateAxis(axis, x), x, editKeyIndex: null, preferences: {}, roles, role: 'wall' });

  const d0 = doorAt(0), d5 = doorAt(0.5), d1 = doorAt(1);
  assert.equal(d0.canOpen, true);
  assert.equal(d0.openFactor, 0);
  assert.equal(d0.badgeText, 'Studio Door · Closed');
  assert.ok(Math.abs(d5.openFactor - 0.5) < 1e-6);
  assert.match(d5.badgeText, /Studio Door · 50% open/);
  assert.equal(d1.openFactor, 1);
  assert.equal(d1.badgeText, 'Studio Door · Open');

  const c0 = curtainAt(0), c5 = curtainAt(0.5), c1 = curtainAt(1);
  assert.equal(c0.canOpen, false);
  assert.equal(c0.overrideMix, 0);
  assert.ok(Math.abs(c5.overrideMix - 0.5) < 1e-6);
  assert.equal(c1.overrideMix, 1);
  assert.notEqual(c0.colour, c1.colour);
  assert.notEqual(c0.colour, c5.colour);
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

test('R070-D2 browser: no "axis", fixed status height, Main slider sync, 3D/Plan preview feedback & D2 screenshots', { timeout: 120000 }, async t => {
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
  const page = await browser.newPage({ viewport: { width: 1360, height: 860 } });
  const errors = [];
  page.on('pageerror', err => errors.push(err.message));

  const shots = process.env.VERB_R070_D2_SHOTS;
  if (shots) await mkdir(shots, { recursive: true });
  const snap = async name => { if (shots) await page.screenshot({ path: join(shots, name) }); };
  const until = (fn, arg) => page.waitForFunction(fn, arg);

  const scanForAxis = scopeSel => page.evaluate(sel => {
    const root = document.querySelector(sel);
    if (!root) return [];
    const hits = [];
    const rx = /\baxes?\b/i;
    const visible = el => {
      if (!el.getClientRects().length || el.closest('[hidden]')) return false;
      return getComputedStyle(el).visibility === 'visible';
    };
    const checkVal = (el, kind, val) => {
      if (val && rx.test(val)) hits.push(`${kind}: ${val.trim().slice(0, 80)}`);
    };
    for (const el of [root, ...root.querySelectorAll('*')]) {
      if (!visible(el)) continue;
      checkVal(el, 'aria-label', el.getAttribute('aria-label'));
      checkVal(el, 'title', el.getAttribute('title'));
      checkVal(el, 'placeholder', el.getAttribute('placeholder'));
      checkVal(el, 'aria-description', el.getAttribute('aria-description'));
      for (const n of el.childNodes) {
        if (n.nodeType === Node.TEXT_NODE && rx.test(n.textContent || '')) {
          hits.push(`text: ${(n.textContent || '').trim().slice(0, 80)}`);
        }
      }
    }
    return [...new Set(hits)];
  }, scopeSel);

  // 1. Default scene (no states) on Main: reserved bar has fixed height, slider is absent
  await page.goto(`${url}/?dev=0`);
  await page.waitForFunction(() => window.verbRoom?.store.ready && document.querySelector('.main-scene-state-bar'));
  const inactiveBar = await page.evaluate(() => ({
    state: document.querySelector('.main-scene-state-bar')?.dataset.mainSceneState,
    barH: document.querySelector('.main-scene-state-bar')?.getBoundingClientRect().height,
    vpH: document.querySelector('.viewport')?.getBoundingClientRect().height,
    hasSlider: !!document.querySelector('[data-main-state-track]')
  }));
  assert.equal(inactiveBar.state, 'inactive');
  assert.equal(inactiveBar.hasSlider, false, 'slider must not be shown when no states exist');
  assert.deepEqual(await scanForAxis('.main-scene-state-bar'), []);

  // Load scene-states fixture (Studio Door, 3 keys: Closed / Damped / Open)
  await page.evaluate(async () => {
    await window.verbRoom.store.fixture('scene-states');
    window.verbRoom.store.setView({ page: 'main', projection: '3d', selection: [{ kind: 'source', index: 0 }] }, false);
  });
  await page.locator('[data-main-state-track]').waitFor();

  // Verify reserved slot kept exact same bar height and viewport height (zero layout jump!)
  const activeBar = await page.evaluate(() => ({
    state: document.querySelector('.main-scene-state-bar')?.dataset.mainSceneState,
    barH: document.querySelector('.main-scene-state-bar')?.getBoundingClientRect().height,
    vpH: document.querySelector('.viewport')?.getBoundingClientRect().height,
    tickTexts: [...document.querySelectorAll('.main-scene-state-bar [data-state-tick-key]')].map(el => el.textContent.trim())
  }));
  assert.equal(activeBar.state, 'active');
  assert.ok(Math.abs(activeBar.barH - inactiveBar.barH) < 0.5, `Main state bar height must stay constant: ${inactiveBar.barH} vs ${activeBar.barH}`);
  assert.ok(Math.abs(activeBar.vpH - inactiveBar.vpH) < 0.5, `Viewport height must not shift when states appear: ${inactiveBar.vpH} vs ${activeBar.vpH}`);
  assert.deepEqual(activeBar.tickTexts, ['Closed', 'Damped', 'Open']);
  assert.deepEqual(await scanForAxis('.main-scene-state-bar'), []);

  // Main bar height stays constant across all phases
  for (const st of [
    { phase: 'ready', keys: [{ index: 0, state: 'ready' }, { index: 2, state: 'ready' }, { index: 1, state: 'ready' }], motionTailFixed: false, bakePaused: true, extraMemoryMB: 24, selectedKey: 0, values: [0, 0, 0, 0], effective: [0, 0, 0, 0] },
    { phase: 'preparing', keys: [{ index: 0, state: 'ready' }, { index: 2, state: 'preparing' }, { index: 1, state: 'preparing' }], motionTailFixed: false, bakePaused: true, extraMemoryMB: 12, selectedKey: null, reasonCode: 'state-rebuilding', values: [0, 0, 0, 0], effective: [0, 0, 0, 0] },
    { phase: 'stale', keys: [{ index: 0, state: 'stale' }, { index: 2, state: 'stale' }, { index: 1, state: 'stale' }], motionTailFixed: false, bakePaused: true, extraMemoryMB: 24, selectedKey: 0, reasonCode: 'state-rebuilding', values: [0, 0, 0, 0], effective: [0, 0, 0, 0] },
    { phase: 'unavailable', keys: [{ index: 0, state: 'ready' }, { index: 2, state: 'error' }, { index: 1, state: 'error' }], motionTailFixed: false, bakePaused: true, extraMemoryMB: 256, selectedKey: 0, reasonCode: 'state-memory-budget', values: [0, 0, 0, 0], effective: [0, 0, 0, 0] }
  ]) {
    await page.evaluate(s => window.verbRoom.bridge.setSceneStatesStatus(s), st);
    await until(p => document.querySelector('[data-main-state-phase]')?.dataset.mainStatePhase === p, st.phase);
    const h = await page.evaluate(() => document.querySelector('.main-scene-state-bar').getBoundingClientRect().height);
    assert.ok(Math.abs(h - activeBar.barH) < 0.5, `Main state bar height shifted on phase=${st.phase}: ${activeBar.barH} -> ${h}`);
  }
  await page.evaluate(() => window.verbRoom.bridge.setSceneStatesStatus(null));
  await until(() => document.querySelector('[data-main-state-phase]')?.dataset.mainStatePhase === 'ready');

  // 2. 3D Preview visual feedback at x = 0, x = 0.5, x = 1 (and Main window shot)
  const setMainX = async x => {
    await page.evaluate(v => {
      window.verbRoom.bridge.setSceneStateValue(v, v);
    }, x);
    await until(v => Math.abs(Number(document.querySelector('.viewport')?.dataset.stateX) - v) < 0.02, x);
    await page.evaluate(() => new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r))));
  };
  const canvasHash = () => page.evaluate(() => {
    const c = document.querySelector('.viewport canvas');
    const data = c.toDataURL('image/png');
    const vp = document.querySelector('.viewport');
    return {
      data,
      stateX: vp.dataset.stateX,
      overrides: Number(vp.dataset.stateOverridesDrawn || 0),
      open: Number(vp.dataset.stateOpenDrawn || 0),
      badges: Number(vp.dataset.stateBadgesDrawn || 0),
      summary: vp.dataset.stateVisualSummary || ''
    };
  });

  await setMainX(0);
  const frame0 = await canvasHash();
  assert.ok(frame0.overrides >= 1 && frame0.badges >= 1);
  assert.match(frame0.summary, /Studio Door · Closed/);
  await snap('01-main-slider-x0.png');
  await snap('03-preview-3d-x0.png');

  await setMainX(0.5);
  const frame5 = await canvasHash();
  assert.match(frame5.summary, /Studio Door · Damped/);
  assert.notEqual(frame5.data, frame0.data, '3D canvas pixels must change between x=0 and x=0.5');
  await snap('04-preview-3d-x05.png');

  await setMainX(0.75);
  const frame75 = await canvasHash();
  assert.match(frame75.summary, /Studio Door · 50% open/);
  assert.notEqual(frame75.data, frame5.data, '3D canvas pixels must change between x=0.5 and x=0.75');
  await snap('04b-preview-3d-x075-halfopen.png');

  await setMainX(1);
  const frame1 = await canvasHash();
  assert.ok(frame1.open >= 1, 'Open aperture count must be >=1 in 3D at x=1');
  assert.match(frame1.summary, /Studio Door · Open/);
  assert.notEqual(frame1.data, frame5.data, '3D canvas pixels must change between x=0.5 and x=1');
  assert.notEqual(frame1.data, frame0.data, '3D canvas pixels must change between x=0 and x=1');
  await snap('05-preview-3d-x1.png');

  // Also check Plan view visual difference between x=0 and x=1
  await page.evaluate(() => window.verbRoom.store.setView({ projection: 'plan' }, false));
  await setMainX(0);
  const plan0 = await canvasHash();
  await setMainX(1);
  const plan1 = await canvasHash();
  assert.notEqual(plan0.data, plan1.data, 'Plan canvas pixels must change between x=0 and x=1');

  // 3. Bidirectional sync between Main slider, Edit room Audition, and host st1 automation
  const depthBefore = await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0);
  // Click key tick "Damped" (k=0.50) in Main bar
  await page.locator('.main-scene-state-bar [data-state-tick-key="2"]').click();
  await until(() => Math.abs((window.verbRoom.store.state.sceneState?.values?.[0] ?? 0) - 0.5) < 0.02);
  assert.equal(await page.locator('[data-main-state-num]').inputValue(), '0.50');
  assert.equal(await page.evaluate(() => window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0), depthBefore, 'Main slider writes st1 without Undo');

  // Switch to Edit room -> Scene -> Scene States: Audition reflects 0.50
  await page.evaluate(() => window.verbRoom.store.setView({ page: 'edit', inspectorTab: 'scene', selection: [] }, false));
  await page.getByRole('button', { name: /Scene States \(Preview\)/ }).click();
  const panel = page.locator('.scene-states-panel');
  await panel.locator('[data-state-audition-track]').waitFor();
  assert.equal(await panel.locator('.state-audition-readout').inputValue(), '0.50');
  assert.deepEqual(await scanForAxis('.scene-states-panel'), []);
  await snap('02-edit-room-scene-states.png');

  // Change in Edit room to 0.85 -> switch back to Main -> Main shows 0.85
  const editNum = panel.locator('.state-audition-readout');
  await editNum.fill('0.85');
  await editNum.press('Enter');
  await until(() => Math.abs((window.verbRoom.store.state.sceneState?.values?.[0] ?? 0) - 0.85) < 0.02);
  await page.evaluate(() => window.verbRoom.store.setView({ page: 'main' }, false));
  await page.locator('[data-main-state-num]').waitFor();
  assert.equal(await page.locator('[data-main-state-num]').inputValue(), '0.85');

  // Host automation updates Main slider & eff readout
  await page.evaluate(() => window.verbRoom.bridge.setSceneStateValue(0.20, 0.44));
  await until(() => document.querySelector('[data-main-state-num]')?.value === '0.20');
  assert.equal((await page.locator('[data-main-state-eff]').textContent()).trim(), 'eff 0.44');

  // 4. Fixed status container height in Edit room across ALL phases & reasonCodes (zero jump!)
  await page.evaluate(() => window.verbRoom.store.setView({ page: 'edit', inspectorTab: 'scene', selection: [] }, false));
  await panel.locator('[data-state-status-slot]').waitFor();

  const measureStatusLayout = () => page.evaluate(() => {
    const slot = document.querySelector('[data-state-status-slot]');
    const nameInput = document.querySelector('[data-focus-key="scene-state-axis-name"]');
    const track = document.querySelector('[data-state-audition-track]');
    return {
      slotH: slot.getBoundingClientRect().height,
      nameTop: nameInput.getBoundingClientRect().top,
      trackTop: track.getBoundingClientRect().top,
      phaseText: document.querySelector('[data-state-phase]')?.textContent?.trim(),
      reasonText: document.querySelector('[data-state-reason-note]')?.textContent?.trim()
    };
  });

  const phaseCases = [
    {
      shot: '06-status-ready.png',
      status: { phase: 'ready', keys: [{ index: 0, state: 'ready' }, { index: 2, state: 'ready' }, { index: 1, state: 'ready' }], motionTailFixed: false, bakePaused: true, extraMemoryMB: 24, selectedKey: 0, values: [0.2, 0, 0, 0], effective: [0.2, 0, 0, 0] },
      expectPhase: 'Ready'
    },
    {
      shot: null,
      status: { phase: 'preparing', keys: [{ index: 0, state: 'ready' }, { index: 2, state: 'preparing' }, { index: 1, state: 'preparing' }], motionTailFixed: false, bakePaused: true, extraMemoryMB: 12, selectedKey: null, reasonCode: 'state-rebuilding', values: [0.2, 0, 0, 0], effective: [0.2, 0, 0, 0] },
      expectPhase: 'Preparing (1/3)'
    },
    {
      shot: '07-status-updating.png',
      status: { phase: 'stale', keys: [{ index: 0, state: 'stale' }, { index: 2, state: 'stale' }, { index: 1, state: 'stale' }], motionTailFixed: false, bakePaused: true, extraMemoryMB: 24, selectedKey: 0, reasonCode: 'state-rebuilding', values: [0.2, 0, 0, 0], effective: [0.2, 0, 0, 0] },
      expectPhase: 'Updating'
    },
    {
      shot: '08-status-unavailable.png',
      status: { phase: 'unavailable', keys: [{ index: 0, state: 'ready' }, { index: 2, state: 'error' }, { index: 1, state: 'error' }], motionTailFixed: false, bakePaused: true, extraMemoryMB: 256, selectedKey: 0, reasonCode: 'state-memory-budget', values: [0.2, 0, 0, 0], effective: [0.2, 0, 0, 0] },
      expectPhase: 'Unavailable'
    },
    {
      shot: null,
      status: { phase: 'unavailable', keys: [{ index: 0, state: 'unavailable' }, { index: 2, state: 'unavailable' }, { index: 1, state: 'unavailable' }], motionTailFixed: false, bakePaused: false, extraMemoryMB: 0, selectedKey: null, reasonCode: 'engine-not-connected', values: [0.2, 0, 0, 0], effective: [0.2, 0, 0, 0] },
      expectPhase: 'Unavailable'
    }
  ];

  let baseline = null;
  for (const c of phaseCases) {
    await page.evaluate(s => window.verbRoom.bridge.setSceneStatesStatus(s), c.status);
    await until(exp => document.querySelector('[data-state-phase]')?.textContent?.trim() === exp, c.expectPhase);
    const m = await measureStatusLayout();
    if (!baseline) baseline = m;
    assert.ok(Math.abs(m.slotH - baseline.slotH) < 0.5, `status slot height jumped on ${c.expectPhase}: ${baseline.slotH} -> ${m.slotH}`);
    assert.ok(Math.abs(m.nameTop - baseline.nameTop) < 0.5, `State control name shifted on ${c.expectPhase}: ${baseline.nameTop} -> ${m.nameTop}`);
    assert.ok(Math.abs(m.trackTop - baseline.trackTop) < 0.5, `Audition track shifted on ${c.expectPhase}: ${baseline.trackTop} -> ${m.trackTop}`);
    assert.deepEqual(await scanForAxis('.scene-states-panel'), []);
    if (c.shot) await snap(c.shot);
  }
  await page.evaluate(() => window.verbRoom.bridge.setSceneStatesStatus(null));

  // 5. Key Edit Mode Material inspector banner: Group label, tooltip & fixed height with/without override
  await page.evaluate(() => window.verbRoom.store.setView({ stateKeyEdit: 1, inspectorTab: 'selected', selection: [{ kind: 'wall', index: 0 }] }, false));
  await page.locator('[data-state-override-banner="1"]').waitFor();
  const scopeEl = page.locator('[data-state-override-scope]');
  assert.match(await scopeEl.textContent(), /Target: Group "Studio_Door"/);
  assert.equal(await scopeEl.getAttribute('title'), OVERRIDE_TARGET_HINT);
  assert.deepEqual(await scanForAxis('.edit-inspector'), []);
  const bannerHWithOv = await page.evaluate(() => document.querySelector('[data-state-override-banner="1"]').getBoundingClientRect().height);
  await page.locator('[data-clear-state-override="true"]').click();
  await until(() => document.querySelector('[data-clear-state-override]')?.dataset.clearStateOverride === 'false');
  const bannerHWithoutOv = await page.evaluate(() => document.querySelector('[data-state-override-banner="1"]').getBoundingClientRect().height);
  assert.ok(Math.abs(bannerHWithOv - bannerHWithoutOv) < 0.5, `Override banner height shifted when clearing override: ${bannerHWithOv} -> ${bannerHWithoutOv}`);

  // Restore override via Undo
  await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));

  // 6. Check About dialog What's New has zero "axis"
  await page.locator('[data-about-btn]').click();
  await page.locator('.about-dialog').waitFor();
  assert.deepEqual(await scanForAxis('.about-dialog'), []);
  await page.keyboard.press('Escape');

  // 7. Layout audit at 3 widths (1400, 1000, 760) for both Edit room panel and Main bar
  await page.evaluate(() => window.verbRoom.store.setView({ page: 'edit', inspectorTab: 'scene', selection: [], stateKeyEdit: 1 }, false));
  await panel.locator('[data-state-edit-summary="1"]').waitFor();
  for (const width of [1400, 1000, 760]) {
    await page.setViewportSize({ width, height: 860 });
    const editRep = await page.evaluate(layoutAudit, '.scene-states-panel');
    assert.deepEqual(editRep.overlaps, [], `Edit overlaps at ${width}px: ${JSON.stringify(editRep.overlaps)}`);
    assert.deepEqual(editRep.outside, [], `Edit outside at ${width}px: ${JSON.stringify(editRep.outside)}`);
    assert.deepEqual(editRep.clipped, [], `Edit clipped at ${width}px: ${JSON.stringify(editRep.clipped)}`);
  }
  await page.evaluate(() => window.verbRoom.store.setView({ page: 'main' }, false));
  await page.locator('.main-scene-state-bar').waitFor();
  for (const width of [1400, 1000, 760]) {
    await page.setViewportSize({ width, height: 860 });
    const mainRep = await page.evaluate(layoutAudit, '.main-scene-state-bar');
    assert.deepEqual(mainRep.overlaps, [], `Main bar overlaps at ${width}px: ${JSON.stringify(mainRep.overlaps)}`);
    assert.deepEqual(mainRep.outside, [], `Main bar outside at ${width}px: ${JSON.stringify(mainRep.outside)}`);
    assert.deepEqual(mainRep.clipped, [], `Main bar clipped at ${width}px: ${JSON.stringify(mainRep.clipped)}`);
  }

  assert.deepEqual(errors, [], `unexpected page errors: ${errors.join('; ')}`);
});
