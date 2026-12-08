import test from 'node:test';
import assert from 'node:assert/strict';
import { validator, readFixture } from './helpers.mjs';
import { createMockBridge } from '../src/bridge/mock.js';
import { createStore } from '../src/state/store.js';
import {
  audioTargetLabel, audioTargetOptions, computeModulationTelemetry, createDefaultRoute,
  evaluateModTargetValue, normalizeRoute, supportsModRoute
} from '../src/components/modulation-model.js';

const fixture = 'portal-out-targets';
const snapshot = async () => structuredClone((await readFixture(`snapshot.${fixture}`)).messages.find(m => m.kind === 'snapshot').payload);

test('A4 addressed targets respect capability, ranges, address types and omission', async () => {
  const state = await snapshot();
  const [all, portal, missing, out, disabled, unassigned] = state.document.modulation.routes;
  assert.deepEqual(createDefaultRoute(32, 'portalLevel').curve.outputRange, [0, 0]);
  assert.deepEqual(createDefaultRoute(32, 'outBusLevel').curve.outputRange, [0, 0]);
  assert.ok(supportsModRoute(state, out));
  delete state.capabilities.features['modulation.spatialRouting'];
  assert.ok(!supportsModRoute(state, out));
  assert.equal(normalizeRoute({ ...portal, portalId: 0 }).portalId, undefined);
  assert.equal(normalizeRoute({ ...portal, target: 'outBusLevel' }).portalId, undefined);
  assert.equal(normalizeRoute(out).outBus, 4);
  const unclamped = { ...out.curve, inputRange: [0, 1], outputRange: [0, 12], clamp: false };
  assert.equal(evaluateModTargetValue(unclamped, 5, 'portalLevel'), 48);
  assert.equal(evaluateModTargetValue(unclamped, 5, 'outBusLevel'), 60);
  assert.equal(normalizeRoute({ ...out, target: 'mix' }).outBus, undefined);
  const errors = r => validator.errors(r, 'command', 'ModRouteInput');
  for (const route of [all, portal, missing, out, disabled, unassigned, { ...all, portalId: 0 }])
    assert.deepEqual(errors(route), []);
  for (const route of [{ ...portal, portalId: 1e9 }, { ...out, portalId: 1 }, { ...portal, outBus: 2 },
                       { ...out, outBus: 0 }, { ...out, outBus: 5 }, { ...all, targetObject: 0 }])
    assert.ok(errors(route).length, JSON.stringify(route));
  assert.match(audioTargetLabel(state, portal), /^1\. Stage echo/);
  assert.match(audioTargetOptions(state, portal)[2][1], /^2\. Stage echo/);
  assert.match(audioTargetLabel(state, disabled), /Disabled in host/);
  assert.deepEqual(computeModulationTelemetry(state).routes.map(r => [r.active, r.audioTargetAvailable]),
    [[true, undefined], [true, undefined], [true, false], [true, undefined], [true, false], [true, false]]);
});

test('A4 mock preserves a reserved portal ID and restores the original binding by Undo', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, fixture, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();
  const command = async p => (await store.command(p)).kind;
  assert.equal(await command({ op: 'portal.delete', id: 3 }), 'ack');
  assert.equal(computeModulationTelemetry(store.state).routes[1].audioTargetAvailable, false);
  assert.equal(await command({ op: 'portal.create' }), 'ack');
  assert.deepEqual(store.state.document.portals.map(p => p.id), [7, 2, 9]);
  assert.equal(await command({ op: 'history.undo' }), 'ack');
  assert.equal(await command({ op: 'history.undo' }), 'ack');
  assert.equal(audioTargetLabel(store.state, store.state.document.modulation.routes[1]), '1. Stage echo');
  assert.equal(computeModulationTelemetry(store.state).routes[1].audioTargetAvailable, undefined);
});

test('A4 Keep I/O in mock replaces Portal routing together with the room and keeps local Out', async t => {
  const read = async name => {
    if (name !== 'snapshot.default-physical') return readFixture(name);
    const f = structuredClone(await readFixture(`snapshot.${fixture}`));
    const doc = f.messages.find(m => m.kind === 'snapshot').payload.document;
    doc.portals = [{ ...doc.portals[0], id: 28 }];
    const [all, , , out] = doc.modulation.routes;
    doc.modulation.routes = [{ ...all, portalId: 28 }, { ...out, outBus: 1 }];
    return f;
  };
  const bridge = await createMockBridge({ read, validator, fixture, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();
  const doc = store.state.document;
  const localOut = doc.modulation.routes[3];
  assert.equal((await store.command({ op: 'modulation.setRoutes', routes: [doc.modulation.routes[1], localOut] })).kind, 'ack');
  assert.equal((await store.command({ op: 'editor.setFlags', flags: { keepRouting: true } })).kind, 'ack');
  assert.equal((await store.command({ op: 'preset.load', source: 'builtin', id: '0' })).kind, 'ack');
  assert.deepEqual(store.state.document.portals.map(p => p.id), [28]);
  assert.deepEqual(store.state.document.modulation.routes.map(r => [r.target, r.portalId ?? r.outBus]),
    [['outBusLevel', 4], ['portalLevel', 28]]);
});
