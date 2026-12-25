// R070-C3b: WebView contract 1.6 tests for scene.states capability, sceneStates.* commands,
// schema positive/negative checks, mock bridge Undo/Redo/limits/reasonCode, sceneState modulation, Keep I/O and pre-1.6 gating.
import test from 'node:test';
import assert from 'node:assert/strict';
import { validator, readFixture } from './helpers.mjs';
import { createMockBridge } from '../src/bridge/mock.js';
import { applyMutation } from '../src/bridge/mock-model.js';
import { createStore } from '../src/state/store.js';
import {
  MOD_TARGETS, targetMeta, isGlobalTarget, audioTargetAvailable,
  normalizeRoute, evaluateModTargetValue, supportsModRoute, computeModulationTelemetry
} from '../src/components/modulation-model.js';

const sceneStateRoute = (overrides = {}) => ({
  enabled: true,
  object: 0,
  driver: 'x',
  curve: {
    inputRange: [0, 6],
    outputRange: [0, 1],
    invert: false,
    clamp: true,
    nodes: [{ x: 0, y: 0, smooth: false }, { x: 1, y: 1, smooth: false }]
  },
  targetObject: -1,
  target: 'sceneState',
  stateAxis: 1,
  attackMs: 15,
  releaseMs: 80,
  ...overrides
});

test('C3b schemas validate snapshot.scene-states, contract 1.6 commands/events and reject invalid shapes', async () => {
  const fixture = await readFixture('snapshot.scene-states');
  validator.assert(fixture, 'fixture');
  const snapMsg = fixture.messages.find(m => m.kind === 'snapshot');
  const snap = snapMsg.payload;
  assert.equal(snap.capabilities.contractMinor, 6);
  assert.equal(snap.capabilities.pluginVersion, '0.8.0');
  assert.equal(snap.capabilities.features['scene.states'].available, true);
  assert.equal(snap.capabilities.features['scene.states'].status, 'preview');
  assert.deepEqual(snap.capabilities.features['scene.states'].limits, {
    axes: 1, keys: 3, overrides: 32, stateMemoryMB: 256
  });
  assert.equal(snap.document.scene.stateAxes.length, 1);
  assert.equal(snap.document.scene.stateAxes[0].keys.length, 3);
  assert.deepEqual(snap.sceneState.values, [0, 0, 0, 0]);
  assert.equal(snap.load.sceneStates.phase, 'ready');
  assert.equal(snap.load.sceneStates.selectedKey, 0);

  // Positive envelopes: hello with contractMinor, all 7 commands, error with reasonCode, status.load.sceneStates
  for (const minor of [0, 5, 6]) {
    validator.assert({
      schemaVersion: 1, sessionId: 'c3b', kind: 'hello',
      payload: { supportedVersions: [1], client: 'test', contractMinor: minor, ready: true }
    });
  }
  const cmds = [
    { op: 'sceneStates.setAxis', name: 'Door', interp: 'smooth', minMs: 80 },
    { op: 'sceneStates.setAxis' },
    { op: 'sceneStates.removeAxis' },
    { op: 'sceneStates.addKey', pos: 0.5, name: 'Half', from: 'current' },
    { op: 'sceneStates.setKey', key: 1, name: 'Open Door' },
    { op: 'sceneStates.setKey', axis: 1, key: 1, name: 'Open Door', pos: 0.75 },
    { op: 'sceneStates.setKey', key: 7, pos: 1 },
    { op: 'sceneStates.removeKey', key: 1 },
    { op: 'sceneStates.removeKey', key: 7 },
    { op: 'sceneStates.removeKey', key: 2147483647 },
    { op: 'sceneStates.setOverride', key: 1, target: { group: 'Studio_Door' }, material: 'Heavy_curtain' },
    { op: 'sceneStates.setOverride', key: 7, target: { group: 'Studio_Door' }, material: 'Open' },
    { op: 'sceneStates.setOverride', key: 2147483647, target: { material: 0 }, material: null },
    { op: 'sceneStates.setOverride', key: 1, target: { material: 0 }, material: 2 },
    { op: 'sceneStates.setOverride', key: 1, target: { group: 'Studio_Door' }, material: null },
  ];
  for (const payload of cmds) {
    validator.assert({
      schemaVersion: 1, sessionId: 'c3b', kind: 'command', requestId: 'r1', baseRevision: '1', payload
    });
  }
  // sceneStates.audition works without baseRevision (non-structural host gesture)
  validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'command', requestId: 'r-aud',
    payload: { op: 'sceneStates.audition', x: 0.42 }
  });
  validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'error', requestId: 'r-err',
    payload: { code: 'budgetExceeded', message: 'Key limit', currentRevision: '1', field: 'keys', reasonCode: 'state-key-limit' }
  });
  for (const phase of ['preparing', 'ready', 'stale', 'unavailable']) {
    validator.assert({
      schemaVersion: 1, sessionId: 'c3b', kind: 'event',
      payload: {
        event: 'status.load', state: 2, status: 'Ready', sceneSerial: '1', loadSerial: '1',
        sceneStates: {
          phase,
          keys: [
            { index: 0, state: 'ready', error: null },
            { index: 1, state: phase === 'unavailable' ? 'error' : phase, ...(phase === 'unavailable' ? { error: 'Out of budget' } : {}) }
          ],
          motionTailFixed: true,
          bakePaused: phase === 'preparing',
          extraMemoryMB: 42.5,
          ...(phase === 'unavailable' ? { reasonCode: 'engine-not-connected' } : {}),
          ...(phase === 'ready' ? { selectedKey: 1 } : phase === 'preparing' ? { selectedKey: null } : {}),
          values: [0.5, 0, 0, 0],
          effective: [0.75, 0, 0, 0]
        }
      }
    });
  }

  // Negative schema checks
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'hello',
    payload: { supportedVersions: [1], contractMinor: 8, ready: true }
  }), 'hello.contractMinor > 7 rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'command', requestId: 'no-rev',
    payload: { op: 'sceneStates.setAxis', name: 'Door' }
  }), 'sceneStates.setAxis requires baseRevision');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'command', requestId: 'bad-interp', baseRevision: '1',
    payload: { op: 'sceneStates.setAxis', interp: 'cubic' }
  }), 'invalid interp rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'command', requestId: 'bad-ms', baseRevision: '1',
    payload: { op: 'sceneStates.setAxis', minMs: 2500 }
  }), 'minMs > 2000 rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'command', requestId: 'bad-pos', baseRevision: '1',
    payload: { op: 'sceneStates.addKey', pos: 1.2, name: 'Bad' }
  }), 'pos > 1 rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c5b', kind: 'command', requestId: 'bad-rm-key-hi', baseRevision: '1',
    payload: { op: 'sceneStates.removeKey', key: 2147483648 }
  }), 'removeKey key > 2147483647 rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c5b', kind: 'command', requestId: 'bad-ov-key-neg', baseRevision: '1',
    payload: { op: 'sceneStates.setOverride', key: -1, target: { group: 'A' }, material: 1 }
  }), 'setOverride negative key rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'command', requestId: 'bad-tgt', baseRevision: '1',
    payload: { op: 'sceneStates.setOverride', key: 1, target: { group: 'A', material: 0 }, material: 1 }
  }), 'target with both group and material rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3b', kind: 'command', requestId: 'bad-aud',
    payload: { op: 'sceneStates.audition', x: -0.1 }
  }), 'audition x < 0 rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3c', kind: 'command', requestId: 'no-rev-sk',
    payload: { op: 'sceneStates.setKey', key: 1, name: 'Open' }
  }), 'sceneStates.setKey requires baseRevision');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3c', kind: 'command', requestId: 'bad-sk-pos0', baseRevision: '1',
    payload: { op: 'sceneStates.setKey', key: 1, pos: 0 }
  }), 'setKey pos == 0 rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3c', kind: 'command', requestId: 'bad-sk-poshi', baseRevision: '1',
    payload: { op: 'sceneStates.setKey', key: 1, pos: 1.2 }
  }), 'setKey pos > 1 rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3c', kind: 'command', requestId: 'bad-sk-empty', baseRevision: '1',
    payload: { op: 'sceneStates.setKey', key: 1, name: '' }
  }), 'setKey empty name rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3c', kind: 'command', requestId: 'bad-sk-axis', baseRevision: '1',
    payload: { op: 'sceneStates.setKey', axis: 2, key: 1, name: 'Bad' }
  }), 'setKey axis > 1 rejected');
  assert.throws(() => validator.assert({
    schemaVersion: 1, sessionId: 'c3c', kind: 'event',
    payload: {
      event: 'status.load', state: 2, status: 'Ready', sceneSerial: '1', loadSerial: '1',
      sceneStates: { phase: 'ready', keys: [], motionTailFixed: false, bakePaused: false, extraMemoryMB: 0, selectedKey: -1 }
    }
  }), 'negative selectedKey rejected');

  // Modulation route schema checks for sceneState
  const { stateAxis: _omit, ...routeNoAxis } = sceneStateRoute();
  assert.deepEqual(validator.errors(sceneStateRoute(), 'command', 'ModRouteInput'), []);
  assert.deepEqual(validator.errors(routeNoAxis, 'command', 'ModRouteInput'), []);
  assert.ok(validator.errors(sceneStateRoute({ targetObject: 0 }), 'command', 'ModRouteInput').length > 0);
  assert.ok(validator.errors(sceneStateRoute({ stateAxis: 2 }), 'command', 'ModRouteInput').length > 0);
  assert.ok(validator.errors(sceneStateRoute({ target: 'earlyLevel', stateAxis: 1 }), 'command', 'ModRouteInput').length > 0);
  assert.ok(validator.errors(sceneStateRoute({ curve: { ...sceneStateRoute().curve, outputRange: [-2, 2] } }), 'state', 'ModRoute').length > 0);
});

test('C3b mock bridge: sceneStates commands, Undo/Redo, audition, limits, reasonCodes and status telemetry', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();

  // Default 1.6 snapshot: 283 APVTS descriptors (no st1..st4 in APVTS), separate sceneState, ready status with empty keys
  const descIds = store.state.parameters.descriptors.parameters.map(p => p.id);
  assert.equal(descIds.length, 283);
  for (const id of ['st1', 'st2', 'st3', 'st4']) {
    assert.ok(!descIds.includes(id), `${id} must not appear in APVTS descriptors`);
    assert.equal(store.state.parameters.values[id], undefined, `${id} must not appear in APVTS values`);
  }
  assert.equal(store.state.capabilities.contractMinor, 7);
  assert.equal(store.state.capabilities.features['scene.states'].status, 'preview');
  assert.equal(store.state.document.scene.stateAxes, undefined);
  assert.deepEqual(store.state.sceneState, { values: [0, 0, 0, 0], effective: [0, 0, 0, 0] });
  assert.equal(store.state.load.sceneStates.phase, 'ready');
  assert.deepEqual(store.state.load.sceneStates.keys, []);

  // Create surface group "Door"
  let res = await store.command({ op: 'surface.link', refs: [{ kind: 'wall', index: 0 }, { kind: 'wall', index: 1 }], groupName: 'Door' });
  assert.equal(res.kind, 'ack');

  // Errors before axis exists
  res = await store.command({ op: 'sceneStates.addKey', pos: 0.5, name: 'Half' });
  assert.equal(res.kind, 'error');
  assert.equal(res.payload.reasonCode, 'state-axis-not-found');
  assert.equal(store.state.document.scene.stateAxes, undefined);

  // setAxis creates axis 1 with 2 keys (Base @ 0, State 2 @ 1) in 1 Undo step
  const depth0 = store.telemetry['history.changed']?.undoDepth ?? 0;
  res = await store.command({ op: 'sceneStates.setAxis', name: 'Studio Door', interp: 'smooth', minMs: 80 });
  assert.equal(res.kind, 'ack');
  assert.equal(store.telemetry['history.changed'].undoDepth, depth0 + 1);
  assert.equal(store.state.document.scene.stateAxes.length, 1);
  assert.equal(store.state.document.scene.stateAxes[0].name, 'Studio Door');
  assert.equal(store.state.document.scene.stateAxes[0].interp, 'smooth');
  assert.equal(store.state.document.scene.stateAxes[0].minMs, 80);
  assert.equal(store.state.document.scene.stateAxes[0].keys.length, 2);

  // setOverride: group override by material index + material target by material name
  res = await store.command({ op: 'sceneStates.setOverride', key: 1, target: { group: 'Door' }, material: 1 });
  assert.equal(res.kind, 'ack');
  assert.equal(store.telemetry['history.changed'].undoDepth, depth0 + 2);
  res = await store.command({ op: 'sceneStates.setOverride', key: 1, target: { material: 0 }, material: 'tiles' });
  assert.equal(res.kind, 'ack');
  assert.equal(store.state.document.scene.stateAxes[0].keys[1].overrides.length, 2);

  // Audition x = 1.0: writes st1 without creating an Undo step or changing revision
  const revBeforeAud = store.state.revision;
  const depthBeforeAud = store.telemetry['history.changed'].undoDepth;
  res = await store.command({ op: 'sceneStates.audition', x: 1.0 });
  assert.equal(res.kind, 'ack');
  assert.equal(store.state.revision, revBeforeAud);
  assert.equal(store.telemetry['history.changed'].undoDepth, depthBeforeAud);
  assert.equal(store.state.sceneState.values[0], 1.0);
  assert.equal(store.state.sceneState.effective[0], 1.0);

  // addKey with from:'current' copies nearest key (key 1 at pos 1.0) overrides and returns details.key
  res = await store.command({ op: 'sceneStates.addKey', pos: 0.5, name: 'Half', from: 'current' });
  assert.equal(res.kind, 'ack');
  assert.equal(res.payload.details.key, 2);
  assert.equal(store.state.document.scene.stateAxes[0].keys.length, 3);
  const key2 = store.state.document.scene.stateAxes[0].keys.find(k => k.index === 2);
  assert.equal(key2.pos, 0.5);
  assert.equal(key2.overrides.length, 2, 'from:current copied active key 1 overrides');

  // 4th key rejected with budgetExceeded + state-key-limit, scene unchanged
  const revLimit = store.state.revision;
  res = await store.command({ op: 'sceneStates.addKey', pos: 0.25, name: 'Fourth', from: 'base' });
  assert.equal(res.kind, 'error');
  assert.equal(res.payload.code, 'budgetExceeded');
  assert.equal(res.payload.reasonCode, 'state-key-limit');
  assert.equal(store.state.revision, revLimit);
  assert.equal(store.state.document.scene.stateAxes[0].keys.length, 3);

  // Base key 0 immutable & non-overridable, unknown group/material rejected with C0 reasonCodes
  res = await store.command({ op: 'sceneStates.removeKey', key: 0 });
  assert.equal(res.kind, 'error');
  assert.equal(res.payload.reasonCode, 'state-base-key-immutable');

  res = await store.command({ op: 'sceneStates.setOverride', key: 0, target: { group: 'Door' }, material: 1 });
  assert.equal(res.kind, 'error');
  assert.equal(res.payload.reasonCode, 'state-base-key-override');

  res = await store.command({ op: 'sceneStates.setOverride', key: 1, target: { group: 'NoSuchGroup' }, material: 1 });
  assert.equal(res.kind, 'error');
  assert.equal(res.payload.reasonCode, 'state-unknown-group');

  res = await store.command({ op: 'sceneStates.setOverride', key: 1, target: { group: 'Door' }, material: 'NoSuchMaterial' });
  assert.equal(res.kind, 'error');
  assert.equal(res.payload.reasonCode, 'state-unknown-material');

  // Clear one override with null, then removeKey 2 -> 2 keys left; removing key 1 rejected with state-too-few-keys
  res = await store.command({ op: 'sceneStates.setOverride', key: 2, target: { material: 0 }, material: null });
  assert.equal(res.kind, 'ack');
  assert.equal(store.state.document.scene.stateAxes[0].keys.find(k => k.index === 2).overrides.length, 1);

  res = await store.command({ op: 'sceneStates.removeKey', key: 2 });
  assert.equal(res.kind, 'ack');
  assert.equal(store.state.document.scene.stateAxes[0].keys.length, 2);

  res = await store.command({ op: 'sceneStates.removeKey', key: 1 });
  assert.equal(res.kind, 'error');
  assert.equal(res.payload.reasonCode, 'state-too-few-keys');

  // Duplicate pos check
  res = await store.command({ op: 'sceneStates.addKey', pos: 1.0, name: 'Dup' });
  assert.equal(res.kind, 'error');
  assert.equal(res.payload.reasonCode, 'state-key-pos-duplicate');

  // Override limit: 32 distinct overrides accepted; 33rd rejected with budgetExceeded + state-override-limit
  const extraMats = Array.from({ length: 33 }, (_, i) => ({
    name: `ExtraMat_${i}`, classId: 0, alpha: [0.2, 0.2, 0.2, 0.2, 0.2, 0.2, 0.2], tau: [0, 0, 0, 0, 0, 0, 0], scatterLF: 0.1, scatterHF: 0.2
  }));
  // Seed 33 materials via a separate custom fixture-backed bridge to test exact 32/33 boundary cleanly
  {
    const readMany = async name => {
      const f = structuredClone(await readFixture(name));
      if (name === 'snapshot.default-physical') {
        const sc = f.messages.find(m => m.kind === 'snapshot').payload.document.scene;
        sc.materials.push(...extraMats);
      }
      return f;
    };
    const bLim = await createMockBridge({ read: readMany, validator, delayMs: 0 });
    const sLim = createStore(bLim);
    t.after(() => { sLim.dispose(); bLim.dispose(); });
    await sLim.start();
    assert.equal((await sLim.command({ op: 'sceneStates.setAxis', name: 'LimitAxis' })).kind, 'ack');
    for (let i = 0; i < 32; i++) {
      const r = await sLim.command({ op: 'sceneStates.setOverride', key: 1, target: { material: 3 + i }, material: 0 });
      assert.equal(r.kind, 'ack', `override ${i + 1}/32 should succeed`);
    }
    assert.equal(sLim.state.document.scene.stateAxes[0].keys[1].overrides.length, 32);
    // Updating existing target at 32/32 succeeds in-place
    assert.equal((await sLim.command({ op: 'sceneStates.setOverride', key: 1, target: { material: 3 }, material: 1 })).kind, 'ack');
    // 33rd distinct override rejected with budgetExceeded + state-override-limit
    const r33 = await sLim.command({ op: 'sceneStates.setOverride', key: 1, target: { material: 35 }, material: 0 });
    assert.equal(r33.kind, 'error');
    assert.equal(r33.payload.code, 'budgetExceeded');
    assert.equal(r33.payload.reasonCode, 'state-override-limit');
    assert.equal(sLim.state.document.scene.stateAxes[0].keys[1].overrides.length, 32);
  }

  // removeAxis = 1 Undo step; Undo restores axis + overrides; Redo removes again
  res = await store.command({ op: 'sceneStates.removeAxis' });
  assert.equal(res.kind, 'ack');
  assert.equal(store.state.document.scene.stateAxes, undefined);

  res = await store.command({ op: 'history.undo' });
  assert.equal(res.kind, 'ack');
  assert.equal(store.state.document.scene.stateAxes.length, 1);
  assert.equal(store.state.document.scene.stateAxes[0].keys[1].overrides.length, 2);

  res = await store.command({ op: 'history.redo' });
  assert.equal(res.kind, 'ack');
  assert.equal(store.state.document.scene.stateAxes, undefined);

  // Status telemetry hook validates all phases
  bridge.setSceneStatesStatus({
    phase: 'preparing',
    keys: [{ index: 0, state: 'ready' }, { index: 1, state: 'preparing' }],
    motionTailFixed: true,
    bakePaused: true,
    extraMemoryMB: 18.5
  });
  assert.equal(store.telemetry['status.load']?.sceneStates?.phase, 'preparing');
  assert.equal(store.telemetry['status.load']?.sceneStates?.motionTailFixed, true);
  assert.equal(store.telemetry['status.load']?.sceneStates?.bakePaused, true);
});

test('C3b modulation target sceneState: model clamping, Creative-only behavior and Keep I/O', async t => {
  assert.ok(MOD_TARGETS.some(tgt => tgt.id === 'sceneState'));
  assert.equal(targetMeta('sceneState').global, true);
  assert.equal(isGlobalTarget('sceneState'), true);

  const norm = normalizeRoute({ target: 'sceneState', targetObject: 0, curve: { inputRange: [0, 1], outputRange: [-3, 2] } }, 2);
  assert.equal(norm.targetObject, -1);
  assert.equal(norm.stateAxis, 1);
  assert.deepEqual(norm.curve.outputRange, [-1, 1]);
  assert.equal(normalizeRoute({ ...norm, target: 'mix' }).stateAxis, undefined);
  assert.equal(evaluateModTargetValue({ ...norm.curve, clamp: false, outputRange: [0, 1] }, 5, 'sceneState'), 1);

  const bridge = await createMockBridge({ read: readFixture, validator, fixture: 'scene-states', delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();

  assert.equal(supportsModRoute(store.state, store.state.document.modulation.routes[0]), true);
  assert.equal(audioTargetAvailable(store.state, store.state.document.modulation.routes[0]), true);

  // Creative mode active vs Physical mode inactive
  const telCr = computeModulationTelemetry(store.state);
  assert.equal(telCr.routes[0].active, true);
  bridge.parameters.begin('mode');
  bridge.parameters.change('mode', 0);
  bridge.parameters.end('mode');
  const telPh = computeModulationTelemetry(store.state);
  assert.equal(telPh.routes[0].active, false);

  // Keep I/O drops local room-global sceneState route when loading another room, preserving local sourceGain
  const srcRoute = {
    enabled: true, object: 0, driver: 'x',
    curve: { inputRange: [0, 6], outputRange: [0, -12], invert: false, clamp: true, nodes: [{ x: 0, y: 0, smooth: false }, { x: 1, y: 1, smooth: false }] },
    targetObject: -1, target: 'sourceGain', attackMs: 15, releaseMs: 80
  };
  assert.equal((await store.command({ op: 'modulation.setRoutes', routes: [srcRoute, sceneStateRoute()] })).kind, 'ack');
  assert.equal((await store.command({ op: 'editor.setFlags', flags: { keepRouting: true } })).kind, 'ack');
  assert.equal((await store.command({ op: 'preset.load', source: 'builtin', id: '0' })).kind, 'ack');
  assert.deepEqual(store.state.document.modulation.routes.map(r => r.target), ['sourceGain']);
});

test('C3b pre-1.6 client (contractMinor: 5) and disabled feature reject sceneStates.* cleanly', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, fixture: 'scene-states', delayMs: 0 });
  t.after(() => bridge.dispose());

  // Negotiate as pre-1.6 client
  const snapMsg = await bridge.send({
    schemaVersion: 1, sessionId: 'legacy-15', kind: 'hello',
    payload: { supportedVersions: [1], client: 'legacy-ui', contractMinor: 5, ready: true }
  });
  assert.equal(snapMsg.kind, 'snapshot');
  assert.equal(snapMsg.payload.capabilities.contractMinor, 5);
  assert.equal(snapMsg.payload.capabilities.features['scene.states'], undefined);
  assert.equal(snapMsg.payload.document.scene.stateAxes, undefined);
  assert.equal(snapMsg.payload.sceneState, undefined);
  assert.equal(snapMsg.payload.load.sceneStates, undefined);

  const errAxis = await bridge.send({
    schemaVersion: 1, sessionId: 'legacy-15', kind: 'command', requestId: 'c1', baseRevision: snapMsg.payload.revision,
    payload: { op: 'sceneStates.setAxis', name: 'Blocked' }
  });
  assert.equal(errAxis.kind, 'error');
  assert.equal(errAxis.payload.code, 'unsupported');
  assert.equal(errAxis.payload.reasonCode, 'contract-minor-required');

  const errAud = await bridge.send({
    schemaVersion: 1, sessionId: 'legacy-15', kind: 'command', requestId: 'c2',
    payload: { op: 'sceneStates.audition', x: 0.5 }
  });
  assert.equal(errAud.kind, 'error');
  assert.equal(errAud.payload.code, 'unsupported');
  assert.equal(errAud.payload.reasonCode, 'contract-minor-required');

  const errMod = await bridge.send({
    schemaVersion: 1, sessionId: 'legacy-15', kind: 'command', requestId: 'c3', baseRevision: snapMsg.payload.revision,
    payload: { op: 'modulation.addRoute', route: sceneStateRoute() }
  });
  assert.equal(errMod.kind, 'error');
  assert.equal(errMod.payload.code, 'unsupported');
  assert.equal(errMod.payload.reasonCode, 'contract-minor-required');

  // Re-negotiate as 1.6, then disable feature via setFeature
  const snap16 = await bridge.send({
    schemaVersion: 1, sessionId: 'modern-16', kind: 'hello',
    payload: { supportedVersions: [1], client: 'modern-ui', contractMinor: 6, ready: true }
  });
  assert.equal(snap16.payload.capabilities.contractMinor, 6);
  assert.equal(snap16.payload.capabilities.features['scene.states'].available, true);

  bridge.setFeature('scene.states', { available: false, status: 'unavailable', reasonCode: 'test-off' });
  const errOff = await bridge.send({
    schemaVersion: 1, sessionId: 'modern-16', kind: 'command', requestId: 'c4', baseRevision: snap16.payload.revision,
    payload: { op: 'sceneStates.removeAxis' }
  });
  assert.equal(errOff.kind, 'error');
  assert.equal(errOff.payload.code, 'unsupported');
  assert.equal(errOff.payload.reasonCode, 'feature-unavailable');
});

test('C3c mock bridge: sceneStates.setKey rules, Undo/Redo, override preservation and selectedKey telemetry', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();

  // Without axis: selectedKey is null
  assert.equal(store.state.load.sceneStates.selectedKey, null);

  assert.equal((await store.command({ op: 'surface.link', refs: [{ kind: 'wall', index: 0 }, { kind: 'wall', index: 1 }], groupName: 'Door' })).kind, 'ack');
  assert.equal((await store.command({ op: 'sceneStates.setAxis', name: 'Door' })).kind, 'ack');
  assert.equal(store.state.load.sceneStates.selectedKey, 0);
  assert.equal((await store.command({ op: 'sceneStates.setOverride', key: 1, target: { group: 'Door' }, material: 1 })).kind, 'ack');
  assert.equal((await store.command({ op: 'sceneStates.addKey', pos: 0.5, name: 'Half', from: 'base' })).kind, 'ack');

  // Key 0 is read-only
  const errKey0 = await store.command({ op: 'sceneStates.setKey', key: 0, name: 'Nope' });
  assert.equal(errKey0.kind, 'error');
  assert.equal(errKey0.payload.reasonCode, 'state-base-key-readonly');

  // Duplicate pos, missing key, missing name/pos
  const errDup = await store.command({ op: 'sceneStates.setKey', key: 1, pos: 0.5 });
  assert.equal(errDup.kind, 'error');
  assert.equal(errDup.payload.reasonCode, 'state-key-pos-duplicate');

  const errMissing = await store.command({ op: 'sceneStates.setKey', key: 9, name: 'Ghost' });
  assert.equal(errMissing.kind, 'error');
  assert.equal(errMissing.payload.reasonCode, 'state-key-not-found');

  const errEmptyOp = await store.command({ op: 'sceneStates.setKey', key: 1 });
  assert.equal(errEmptyOp.kind, 'error');

  // Direct model checks for schema-guarded invalid pos/name/axis
  const snapClone = () => structuredClone(store.state);
  assert.throws(() => applyMutation(snapClone(), { op: 'sceneStates.setKey', key: 1, pos: 0 }, snapClone(), []),
    e => e.reasonCode === 'state-key-pos-out-of-range');
  assert.throws(() => applyMutation(snapClone(), { op: 'sceneStates.setKey', key: 1, pos: 1.5 }, snapClone(), []),
    e => e.reasonCode === 'state-key-pos-out-of-range');
  assert.throws(() => applyMutation(snapClone(), { op: 'sceneStates.setKey', key: 1, name: '   ' }, snapClone(), []),
    e => e.reasonCode === 'state-invalid-name');
  assert.throws(() => applyMutation(snapClone(), { op: 'sceneStates.setKey', axis: 2, key: 1, name: 'X' }, snapClone(), []),
    e => e.reasonCode === 'state-axis-limit');

  // Rename + reposition key 1 past key 2 (1.0 -> 0.25): 1 Undo step, re-sorted, overrides preserved
  const depthBefore = store.telemetry['history.changed'].undoDepth;
  const rSet = await store.command({ op: 'sceneStates.setKey', axis: 1, key: 1, name: 'Open Door', pos: 0.25 });
  assert.equal(rSet.kind, 'ack');
  assert.equal(store.telemetry['history.changed'].undoDepth, depthBefore + 1);
  assert.equal(store.telemetry['history.changed'].undoLabel, 'Edit scene state key');
  const keys = store.state.document.scene.stateAxes[0].keys;
  assert.deepEqual(keys.map(k => [k.index, k.pos, k.name]), [[0, 0, 'Base'], [1, 0.25, 'Open Door'], [2, 0.5, 'Half']]);
  assert.equal(keys[1].overrides.length, 1);

  // Undo & Redo
  assert.equal((await store.command({ op: 'history.undo' })).kind, 'ack');
  assert.deepEqual(store.state.document.scene.stateAxes[0].keys.map(k => [k.index, k.pos, k.name]),
    [[0, 0, 'Base'], [2, 0.5, 'Half'], [1, 1, 'State 2']]);
  assert.equal((await store.command({ op: 'history.redo' })).kind, 'ack');
  assert.deepEqual(store.state.document.scene.stateAxes[0].keys.map(k => [k.index, k.pos, k.name]),
    [[0, 0, 'Base'], [1, 0.25, 'Open Door'], [2, 0.5, 'Half']]);

  // Audition updates selectedKey; Motion pins selectedKey to 0
  assert.equal((await store.command({ op: 'sceneStates.audition', x: 0.9 })).kind, 'ack');
  assert.equal(store.telemetry['status.load']?.sceneStates?.selectedKey, 2);
  assert.equal((await store.command({ op: 'tail.setMotion', enabled: true })).kind, 'ack');
  assert.equal(store.telemetry['status.load']?.sceneStates?.selectedKey, 0);
});
