// R075-L2: "Link to path…" with the Listener as target (contract 1.7). Pure helpers (frame yaw), the mock model (same rules as
// SceneCommands.cpp opFollow: target 32, frame, refusals, unlink / unlinkAll / clear, one Undo step, contractMinor gate),
// the target list and the Browser UI (picker, Forward switch, follower panel, viewport) with screenshots in out/R075/L2/shots.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import test from 'node:test';
import { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';
import { serve } from '../scripts/serve.mjs';
import { validator, readFixture } from './helpers.mjs';
import { createMockBridge } from '../src/bridge/mock.js';
import { createStore } from '../src/state/store.js';
import { linkTargets, listenerLinkAvailable } from '../src/components/path-link.js';
import {
  followerPose, followFrameYaw, followPreviewApproximate, followersOf, isFollower, resolveFollowPath, withPathPoses, followerToOwnPath
} from '../src/viewport/movement-path.js';

const require = createRequire(import.meta.url);
let playwright;
for (const name of [process.env.PLAYWRIGHT_MODULE, 'playwright', 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package'].filter(Boolean)) {
  try { playwright = require(name); break; } catch {}
}
const __dirname = path.dirname(fileURLToPath(import.meta.url));
const SHOTS_DIR = process.env.VERB_R075_L2_SHOTS_DIR || path.resolve(__dirname, '../../out/R075/L2/shots');
const CHROME = process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe';

const own = (points, extra = {}) => ({ points, enabled: true, closed: false, smooth: false, orient: false, laps: 1, ...extra });
const fol = (target, offset, frame) => ({ points: [], enabled: true, closed: false, smooth: false, orient: false, laps: 1, follow: { target, offset, followWander: true, ...(frame ? { frame } : {}) } });
const ok = async (store, cmd) => { const r = await store.command(cmd); assert.equal(r.kind, 'ack', JSON.stringify(r.payload ?? r)); return r; };
const bad = async (store, cmd, code, field, reasonCode) => {
  const r = await store.command(cmd);
  assert.equal(r.kind, 'error', JSON.stringify(cmd));
  assert.equal(r.payload.code, code, r.payload.message);
  if (field) assert.equal(r.payload.field, field, r.payload.message);
  if (reasonCode) assert.equal(r.payload.reasonCode, reasonCode);
  return r.payload;
};

test('R075-L2 frames: path direction vs Listener view (manual yaw, Along path, keys, Look at) and preview note', () => {
  // Listener walks along +X at 1.3 m; the follower is 1 m ahead (Forward) and 0.5 m to the left, 0.2 m up.
  const L = own([[0, 0, 1.3], [10, 0, 1.3]]);
  const mk = (frame, laz = 0) => ({ paths: [fol(32, [1, 0.5, 0.2], frame), ...Array(31).fill(own([])), L], values: { laz } });
  const { paths, values } = mk('path');
  const pPath = followerPose(paths, 0, 0.5, 0, 3, null, { values });
  assert.ok(Math.abs(pPath.pos[0] - 6) < 1e-9 && Math.abs(pPath.pos[1] - 0.5) < 1e-9 && Math.abs(pPath.pos[2] - 1.5) < 1e-9);
  assert.equal(pPath.approx, false);
  // Listener view with manual Yaw 90°: the Listener looks along +Y while it walks along +X.
  const m90 = mk('listener', 90);
  const p90 = followerPose(m90.paths, 0, 0.5, 0, 3, null, { values: m90.values });
  assert.ok(Math.abs(p90.pos[0] - (5 - 0.5)) < 1e-9 && Math.abs(p90.pos[1] - 1) < 1e-9, JSON.stringify(p90.pos));
  assert.equal(p90.approx, false);
  // Without the Listener frame the manual Yaw is ignored.
  const pIgnored = followerPose(paths, 0, 0.5, 0, 3, null, { values: { laz: 90 } });
  assert.ok(Math.abs(pIgnored.pos[0] - 6) < 1e-9);
  // Along path adds the heading to the manual Yaw and Orientation offset.
  const along = mk('listener', 90); along.paths[32] = own([[0, 0, 1.3], [10, 0, 1.3]], { orient: true, orientOffset: -90 });
  const pAlong = followerPose(along.paths, 0, 0.5, 0, 3, null, { values: along.values });
  assert.ok(Math.abs(pAlong.pos[0] - 6) < 1e-9, 'heading 0 + manual 90 + offset -90 = 0');
  // Keys: absolute azimuth from the keys (manual value replaced).
  const keys = mk('listener', 0); keys.paths[32] = own([[0, 0, 1.3], [10, 0, 1.3]], { azKeys: [{ t: 0, az: 0, easing: 'linear' }, { t: 100, az: 90, easing: 'linear' }] });
  const pKey = followerPose(keys.paths, 0, 1, 0, 3, null, { values: keys.values });
  assert.ok(Math.abs(pKey.yaw - 90) < 1e-9);
  // Look at a fixed point: preview is exact for a static target.
  const look = mk('listener', 0); look.paths[32] = own([[0, 0, 1.3], [10, 0, 1.3]], { lookAt: true, lookPos: [5, 10] });
  const yawLook = followFrameYaw(look.paths, resolveFollowPath(look.paths, 0), 0.5, 0.5, { values: look.values });
  assert.ok(Math.abs(yawLook.yaw - 90) < 1e-9 && yawLook.approx === false);
  // Look at a moving source: approximate -> note.
  const lookSrc = mk('listener', 0); lookSrc.paths[32] = own([[0, 0, 1.3], [10, 0, 1.3]], { lookAt: true, lookTarget: 1 });
  lookSrc.paths[1] = own([[0, 5, 1], [10, 5, 1]]);
  assert.equal(followPreviewApproximate(lookSrc.paths, 0, { values: { ...lookSrc.values, s2x: 5, s2y: 5 } }), true);
  assert.equal(followPreviewApproximate(m90.paths, 0, { values: m90.values }), false);
  // Vertical segments hold Forward (path frame); Left stays in XY, Up is Z.
  const climb = { paths: [fol(32, [1, 1, 0], 'path'), ...Array(31).fill(own([])), own([[0, 0, 0.5], [4, 0, 0.5], [4, 0, 2.5]])], values: {} };
  const pc = followerPose(climb.paths, 0, 0.99, 0, 3, null, { values: climb.values });
  assert.ok(Math.abs(pc.pos[0] - 5) < 1e-9 && Math.abs(pc.pos[1] - 1) < 1e-9, JSON.stringify(pc.pos));
  // withPathPoses applies the Listener frame to the stored source parameters.
  const state = { document: { paths: m90.paths, sources: [{ name: 'Steps' }], scene: { heightM: 3 } }, parameters: { values: { lpath: 0.5, laz: 90, s1x: 0, s1y: 0, s1z: 0, s1az: 0 } } };
  const v = withPathPoses(state).parameters.values;
  assert.ok(Math.abs(v.s1x - 4.5) < 1e-9 && Math.abs(v.s1y - 1) < 1e-9);
  // Unlink keeps the Listener-view curve.
  const own64 = followerToOwnPath(m90.paths, 0, 3, 64, { values: m90.values });
  assert.equal(own64.points.length, 64);
  assert.ok(own64.points.every(q => Math.abs(q[1] - 1) < 1e-6), 'all samples 1 m to +Y of the walking line');
});

test('R075-L2 mock: Listener target, frame, refusals, unlink / unlinkAll / clear, Undo, schema', async () => {
  const bridge = await createMockBridge({ read: readFixture, validator, fixture: 'listener-follow', delayMs: 0 });
  const store = createStore(bridge);
  try {
    await store.start();
    assert.equal(store.state.capabilities.contractMinor, 7, 'the client announces contractMinor 7');
    assert.equal(listenerLinkAvailable(store.state), true);
    const doc = () => store.state.document;
    const hist = () => store.telemetry['history.changed'] || { undoDepth: 0, undoLabel: '' };
    const undo = () => ok(store, { op: 'history.undo' });
    const redo = () => ok(store, { op: 'history.redo' });
    assert.deepEqual(followersOf(doc().paths, 32), [1, 2, 3]);
    assert.equal(doc().paths[2].follow.frame, 'listener');
    assert.equal(doc().paths[1].follow.frame, undefined, 'default frame omitted for the Listener');
    assert.deepEqual(linkTargets(store.state, 0), [32], 'a source without a path is offered the Listener');
    assert.deepEqual(linkTargets(store.state, 32), [], 'the Listener never follows');

    // Refusals: code + field from UI_CONTRACT.
    await bad(store, { op: 'path.link', object: 0, target: 1 }, 'invalid', 'target');            // follower as target (no chains)
    await bad(store, { op: 'path.link', objects: [0, 2], target: 3 }, 'invalid', 'target');
    await bad(store, { op: 'path.link', object: 0, target: 0 }, 'invalid', 'target');            // self link
    await bad(store, { op: 'path.link', objects: [0, 2], target: 0 }, 'invalid', 'objects');      // self link inside a group
    await bad(store, { op: 'path.link', object: 0, target: 9 }, 'invalid', 'target');
    await bad(store, { op: 'path.link', object: 0, target: 2 }, 'invalid', 'target');
    await assert.rejects(store.command({ op: 'path.link', object: 32, target: 0 }), /Contract validation/, 'the Listener cannot be a follower (schema)');
    await assert.rejects(store.command({ op: 'path.link', object: 0, target: 0, frame: 'listener' }), /Contract validation/, 'frame listener needs target 32 (schema)');
    await assert.rejects(store.command({ op: 'path.link', object: 0, target: 32, frame: 'bogus' }), /Contract validation/);

    // Link one source to the Listener with the Listener frame: one Undo step, frame stored.
    const d0 = hist().undoDepth;
    await ok(store, { op: 'path.link', object: 0, target: 32, offset: [0.3, 0.1, -1.2], frame: 'listener' });
    assert.deepEqual(doc().paths[0].follow, { target: 32, offset: [0.3, 0.1, -1.2], followWander: true, frame: 'listener' });
    assert.equal(hist().undoDepth, d0 + 1); assert.equal(hist().undoLabel, 'Link to path');
    await undo();
    assert.equal(isFollower(doc().paths[0]), false);
    await redo();
    assert.equal(doc().paths[0].follow.frame, 'listener');
    // Default frame ("path") is not stored.
    await ok(store, { op: 'path.unlink', object: 0 });
    await ok(store, { op: 'path.link', object: 0, target: 32, frame: 'path' });
    assert.equal(doc().paths[0].follow.frame, undefined);
    assert.deepEqual(doc().paths[0].follow.offset, [0, 0, 0]);

    // Frame switch: path.setFollow, one Undo step each.
    const d1 = hist().undoDepth;
    await ok(store, { op: 'path.setFollow', object: 0, frame: 'listener' });
    assert.equal(doc().paths[0].follow.frame, 'listener'); assert.equal(hist().undoDepth, d1 + 1); assert.equal(hist().undoLabel, 'Change link frame');
    await ok(store, { op: 'path.setFollow', object: 0, frame: 'path' });
    assert.equal(doc().paths[0].follow.frame, undefined); assert.equal(hist().undoDepth, d1 + 2);
    await undo();
    assert.equal(doc().paths[0].follow.frame, 'listener', 'Undo restores the frame');
    // The frame survives an offset edit and a Follow wander edit while the target stays the Listener.
    await ok(store, { op: 'path.setFollow', object: 0, offset: [1, 0, 0] });
    await ok(store, { op: 'path.setFollow', object: 0, followWander: false });
    assert.equal(doc().paths[0].follow.frame, 'listener');

    // Changing the target to a source returns the frame to "path" (UI_CONTRACT).
    await ok(store, { op: 'path.set', object: 1, points: [[1, 1, 1], [3, 1, 1]] });
    assert.equal(isFollower(doc().paths[1]), false, 'path.set replaces a link with an own path');
    await ok(store, { op: 'path.setFollow', object: 0, target: 1 });
    assert.equal(doc().paths[0].follow.target, 1); assert.equal(doc().paths[0].follow.frame, undefined);
    await bad(store, { op: 'path.setFollow', object: 0, frame: 'listener' }, 'invalid', 'frame');   // the listener frame needs the Listener target
    await bad(store, { op: 'path.link', object: 1, target: 32 }, 'invalid', 'objects');   // source 1 is followed by source 0 now
    await undo();
    assert.equal(doc().paths[0].follow.target, 32); assert.equal(doc().paths[0].follow.frame, 'listener');
    // Listener target again: the frame is not auto-enabled.
    await ok(store, { op: 'path.setFollow', object: 0, target: 1 });
    await ok(store, { op: 'path.setFollow', object: 0, target: 32 });
    assert.equal(doc().paths[0].follow.frame, undefined);
    await undo(); await undo();

    // Several sources in one step with the Listener frame (offset 0 by default).
    await ok(store, { op: 'path.unlink', object: 0 });
    await ok(store, { op: 'path.unlink', object: 1 }).catch(() => {});
    const d2 = hist().undoDepth;
    await ok(store, { op: 'path.link', objects: [0, 1], target: 32, frame: 'listener' });
    assert.equal(hist().undoDepth, d2 + 1); assert.equal(hist().undoLabel, 'Link 2 sources to path');
    assert.deepEqual([0, 1].map(o => doc().paths[o].follow.frame), ['listener', 'listener']);

    // unlinkAll: every follower of the Listener becomes an own 64-point path in one step, the Listener path stays.
    const d3 = hist().undoDepth;
    const listenerPath = JSON.stringify(doc().paths[32]);
    await ok(store, { op: 'path.unlinkAll', target: 32 });
    assert.equal(hist().undoDepth, d3 + 1); assert.equal(hist().undoLabel, 'Unlink all');
    assert.deepEqual(followersOf(doc().paths, 32), []);
    assert.ok([0, 1, 2, 3].every(o => doc().paths[o].points.length === 64 && !isFollower(doc().paths[o])));
    assert.equal(JSON.stringify(doc().paths[32]), listenerPath);
    await bad(store, { op: 'path.unlinkAll', target: 9 }, 'invalid', 'target');
    await undo();
    assert.deepEqual(followersOf(doc().paths, 32), [0, 1, 2, 3]);
    await redo(); await undo();

    // Unlink of a Listener-view follower keeps the Listener-view curve (64 samples).
    await ok(store, { op: 'path.unlink', object: 2 });
    assert.equal(doc().paths[2].points.length, 64);
    await undo();

    // Clearing the Listener path: followers keep their motion as own paths in the same step; Undo restores the rig.
    const d4 = hist().undoDepth;
    await ok(store, { op: 'path.clear', object: 32 });
    assert.equal(hist().undoDepth, d4 + 1);
    assert.deepEqual(followersOf(doc().paths, 32), []);
    assert.ok([0, 1, 2, 3].every(o => doc().paths[o].points.length === 64));
    assert.equal(doc().paths[32].points.length, 0);
    assert.ok(!linkTargets(store.state, 0).includes(32), 'a cleared Listener path is not a target');
    await bad(store, { op: 'path.link', object: 0, target: 32 }, 'invalid', 'target');
    await undo();
    assert.deepEqual(followersOf(doc().paths, 32), [0, 1, 2, 3]);

    // Disabling the Listener path keeps the links (restorable) but they are not offered again.
    await ok(store, { op: 'path.setFlags', object: 32, enabled: false });
    assert.deepEqual(followersOf(doc().paths, 32), [0, 1, 2, 3]);
    assert.equal(resolveFollowPath(doc().paths, 0).enabled, false);
    await ok(store, { op: 'path.setFlags', object: 32, enabled: true });

    // Removing sources never shifts target 32.
    await ok(store, { op: 'source.remove', index: 3 });
    assert.ok([0, 1, 2].every(o => doc().paths[o].follow?.target === 32));
    await undo();
  } finally { store.dispose(); bridge.dispose(); }
});

test('R075-L2 contractMinor gate: the 1.6 profile hides Listener links and refuses the 1.7 commands', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, fixture: 'listener-follow', delayMs: 0 });
  t.after(() => bridge.dispose());
  const hello = minor => bridge.send({ schemaVersion: 1, sessionId: `s${minor}`, kind: 'hello', payload: { supportedVersions: [1], client: 'test', ready: true, ...(minor ? { contractMinor: minor } : {}) } });
  const cmd = (id, payload) => bridge.send({ schemaVersion: 1, sessionId: 'gate', kind: 'command', requestId: id, payload });
  // No contractMinor in hello = the 1.6 profile.
  const old = await hello(0);
  assert.equal(old.payload.capabilities.contractMinor, 6);
  assert.equal(old.payload.capabilities.features['path.followListener'], undefined);
  assert.deepEqual(followersOf(old.payload.document.paths, 32), [], 'Listener links are hidden');
  assert.equal(listenerLinkAvailable(old.payload), false);
  assert.deepEqual(linkTargets(old.payload, 0), [], 'without the feature the Listener is not a target');
  for (const [id, payload] of [['g1', { op: 'path.link', object: 0, target: 32 }], ['g2', { op: 'path.unlinkAll', target: 32 }], ['g3', { op: 'path.link', object: 0, target: 32, frame: 'listener' }]]) {
    const e = await cmd(id, payload);
    assert.equal(e.kind, 'error'); assert.equal(e.payload.code, 'unsupported'); assert.equal(e.payload.reasonCode, 'contract-minor-required');
  }
  assert.equal((await cmd('g4', { op: 'path.link', object: 0, target: 1 })).payload.code, 'invalid', 'source targets keep working');
  // 1.7 profile with the feature switched off.
  const now = await hello(7);
  assert.equal(now.payload.capabilities.features['path.followListener'].available, true);
  assert.deepEqual(followersOf(now.payload.document.paths, 32), [1, 2, 3]);
  bridge.setFeature('path.followListener', { available: false, status: 'unavailable', reasonCode: 'test-off' });
  const off = await cmd('g5', { op: 'path.link', object: 0, target: 32 });
  assert.equal(off.payload.code, 'unsupported'); assert.equal(off.payload.reasonCode, 'feature-unavailable');
  bridge.setFeature('path.followListener', null);
});

test('R075-L2 Browser UI: Listener target, Forward switch, follower panel, viewport, screenshots', { timeout: 120000 }, async t => {
  if (!playwright) { t.skip('Playwright not available'); return; }
  await fs.mkdir(SHOTS_DIR, { recursive: true });
  const { server, url } = await serve();
  let browser;
  try {
    browser = await playwright.chromium.launch({ executablePath: CHROME, headless: true });
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    page.setDefaultTimeout(5000);
    const errors = [];
    page.on('pageerror', e => errors.push(e.message));
    await page.goto(`${url}/?fixture=listener-follow&dev=0`);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    const shot = async name => { await page.waitForTimeout(150); await page.screenshot({ path: path.join(SHOTS_DIR, name) }); };
    const vp = 'section.viewport';
    const paths = () => page.evaluate(() => window.verbRoom.store.state.document.paths);
    const undoInfo = () => page.evaluate(() => ({ depth: window.verbRoom.store.telemetry['history.changed']?.undoDepth ?? 0, label: window.verbRoom.store.telemetry['history.changed']?.undoLabel ?? '' }));
    const rig = () => page.evaluate(sel => JSON.parse(document.querySelector(sel)?.dataset.rigLinks || '[]'), vp);
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.capabilities.contractMinor), 7);

    // Viewport: three Listener followers (offset ghost + dashed link), Plan and 3D.
    await page.evaluate(() => window.verbRoom.store.setView({ projection: 'plan', selection: [{ kind: 'listener', index: 0 }] }, false));
    await page.waitForFunction(sel => JSON.parse(document.querySelector(sel)?.dataset.rigLinks || '[]').length === 3, vp);
    const r0 = await rig();
    assert.deepEqual(r0.map(x => [x.follower, x.target]), [[1, 32], [2, 32], [3, 32]]);
    assert.ok(r0.every(x => x.curve >= 12 && Array.isArray(x.link)));
    await shot('listener-link-plan-1280x720.png');
    await page.evaluate(() => window.verbRoom.store.setView({ projection: '3d' }, false));
    await page.waitForFunction(sel => JSON.parse(document.querySelector(sel)?.dataset.rigLinks || '[]').length === 3, vp);
    await shot('listener-link-3d-1280x720.png');
    await page.evaluate(() => window.verbRoom.store.setView({ projection: 'plan' }, false));
    // The Listener inspector: followed note and a disabled / absent Link button.
    await page.waitForSelector('[data-link-followed="32"]');
    assert.match(await page.textContent('[data-link-followed="32"]'), /followed by/);
    assert.equal(await page.$('[data-path-link="32"]:not([disabled])'), null, 'the Listener cannot follow a path');

    // Follower panel (source 3, Listener view): "Following: Listener", Forward switch selected on Listener view.
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 2 }] }, false));
    await page.waitForSelector('[data-link-follower="2"]');
    await page.waitForFunction(() => document.body.innerText.includes('Following: Listener'));
    const frameOpt = (o, f) => page.locator(`[data-link-frame="${o}"] [data-link-frame-opt="${f}"]`);
    assert.equal(await frameOpt(2, 'listener').getAttribute('aria-checked'), 'true');
    assert.equal(await frameOpt(2, 'path').getAttribute('aria-checked'), 'false');
    assert.match(await frameOpt(2, 'path').getAttribute('title'), /direction of movement/);
    assert.match(await frameOpt(2, 'listener').getAttribute('title'), /where the listener looks \(Yaw\)/);
    await page.locator('[data-link-follower="2"]').evaluate(el => el.scrollIntoView({ block: 'start' }));
    await shot('listener-follower-panel-listener-view-1280x720.png');
    const d0 = (await undoInfo()).depth;
    await frameOpt(2, 'path').click();
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths[2].follow.frame === undefined || window.verbRoom.store.state.document.paths[2].follow.frame === 'path');
    assert.equal((await undoInfo()).depth, d0 + 1); assert.equal((await undoInfo()).label, 'Change link frame');
    await page.waitForFunction(() => document.querySelector('[data-link-frame="2"] [data-link-frame-opt="path"]')?.getAttribute('aria-checked') === 'true');
    await shot('listener-follower-panel-path-direction-1280x720.png');
    await frameOpt(2, 'listener').click();
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths[2].follow.frame === 'listener');
    await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
    await page.waitForFunction(() => (window.verbRoom.store.state.document.paths[2].follow.frame ?? 'path') === 'path');
    await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths[2].follow.frame === 'listener');
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 2 }] }, false));  // Undo resyncs and clears the selection
    // Keyboard: the radio buttons are reachable and Space/Enter activates.
    await frameOpt(2, 'path').focus();
    await page.keyboard.press('Enter');
    await page.waitForFunction(() => (window.verbRoom.store.state.document.paths[2].follow.frame ?? 'path') === 'path');
    await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 2 }] }, false));
    await page.waitForSelector('[data-link-target-select="2"]');
    // The target select lists the Listener; picking a source resets the frame.
    assert.ok(await page.$('[data-link-target-select="2"]'));

    // Picker for a free source (source 0): Listener offered with Forward switch; sources without a path are not offered.
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 0 }] }, false));
    await page.waitForSelector('[data-path-link="0"]');
    assert.equal(await page.isDisabled('[data-path-link="0"]'), false);
    await page.click('[data-path-link="0"]');
    await page.waitForSelector('[data-link-picker="0"]');
    assert.ok(await page.$('[data-link-target="32"]'), 'Listener is offered as target');
    assert.match(await page.textContent('[data-link-target="32"]'), /Listener/);
    assert.equal(await page.$('[data-link-target="1"]'), null, 'followers are not targets');
    assert.equal(await frameOpt('picker', 'path').getAttribute('aria-checked'), 'true', 'default Forward = Path direction');
    await shot('listener-picker-1280x720.png');
    await frameOpt('picker', 'listener').click();
    await page.waitForFunction(() => document.querySelector('[data-link-frame="picker"] [data-link-frame-opt="listener"]')?.getAttribute('aria-checked') === 'true');
    await shot('listener-picker-listener-view-1280x720.png');
    const d1 = (await undoInfo()).depth;
    await page.click('[data-link-apply="0"]');
    await page.waitForFunction(() => window.verbRoom.store.state.document.paths[0].follow?.target === 32);
    assert.equal((await paths())[0].follow.frame, 'listener');
    assert.equal((await undoInfo()).depth, d1 + 1);
    await page.waitForSelector('[data-link-follower="0"]');
    await page.waitForFunction(() => document.body.innerText.includes('Following: Listener'));
    await shot('listener-linked-1280x720.png');

    // Clearing the Listener path turns the followers into own paths: UI follows the snapshot.
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'listener', index: 0 }] }, false));
    await page.getByRole('button', { name: 'Clear path', exact: true }).click();
    await page.waitForFunction(() => [0, 1, 2, 3].every(o => (window.verbRoom.store.state.document.paths[o].points?.length ?? 0) === 64));
    await page.waitForFunction(sel => !document.querySelector(sel)?.dataset.rigLinks, vp);
    await page.evaluate(() => window.verbRoom.store.setView({ selection: [{ kind: 'source', index: 1 }] }, false));
    await page.waitForSelector('[data-path-link="1"]');
    await page.evaluate(async () => { for (const o of [0, 2, 3]) await window.verbRoom.store.command({ op: 'path.clear', object: o }); });
    await page.waitForFunction(() => document.querySelector('[data-path-link="1"]')?.disabled === true);
    assert.match(await page.getAttribute('[data-path-link="1"]', 'title'), /No other source or the Listener has a path/);
    await shot('listener-cleared-1280x720.png');
    await page.evaluate(async () => { for (let k = 0; k < 4; k++) await window.verbRoom.store.command({ op: 'history.undo' }); });  // 3 clears + the Listener clear
    await page.waitForFunction(() => [1, 2, 3].every(o => window.verbRoom.store.state.document.paths[o].follow?.target === 32));
    assert.deepEqual(errors, []);
  } finally {
    await browser?.close();
    server.close();
  }
});

test('R075-L2 Browser UI: without the capability the Listener is not a target (0.7.0 behaviour)', { timeout: 60000 }, async t => {
  if (!playwright) { t.skip('Playwright not available'); return; }
  const { server, url } = await serve();
  let browser;
  try {
    browser = await playwright.chromium.launch({ executablePath: CHROME, headless: true });
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    page.setDefaultTimeout(5000);
    const errors = [];
    page.on('pageerror', e => errors.push(e.message));
    await page.goto(`${url}/?fixture=listener-follow&dev=0`);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    await page.evaluate(async () => {
      const { bridge, store } = window.verbRoom;
      await store.command({ op: 'path.unlinkAll', target: 32 });
      bridge.setFeature('path.followListener', { available: false, status: 'unavailable', reasonCode: 'test-off' });
      store.setView({ selection: [{ kind: 'source', index: 0 }] }, false);
    });
    await page.waitForSelector('[data-path-link="0"]');
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.paths[32].points.length >= 2), true, 'the Listener has a path');
    assert.equal(await page.isDisabled('[data-path-link="0"]'), false);
    await page.click('[data-path-link="0"]');
    await page.waitForSelector('[data-link-picker="0"]');
    assert.equal(await page.$('[data-link-target="32"]'), null, 'feature off: no Listener target');
    assert.equal(await page.$('[data-link-frame="picker"]'), null, 'no Forward switch for source targets');
    assert.deepEqual(errors, []);
  } finally {
    await browser?.close();
    server.close();
  }
});
