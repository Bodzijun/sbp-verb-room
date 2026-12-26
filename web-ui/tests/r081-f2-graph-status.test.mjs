// R081-F2: while the Motion pose graph is still being built the Scene States status reads "Building graph (N/M)",
// not Ready; the two optional status fields are valid in the 1.6 contract; without them nothing changes.
import test from 'node:test';
import assert from 'node:assert/strict';
import { validator } from './helpers.mjs';
import { humanizeSceneStatesReason, mapSceneStatesStatus } from '../src/state/scene-states.js';

const baseState = {
  capabilities: { features: { 'scene.states': { available: true, status: 'preview', limits: { axes: 1, keys: 3, overrides: 32, stateMemoryMB: 256 } } } },
  document: { scene: { stateAxes: [{ id: 1, name: 'Corridor doors', interp: 'linear', minMs: 50, keys: [
    { index: 0, pos: 0, name: 'Closed', overrides: [] },
    { index: 1, pos: 1, name: 'Open', overrides: [] }
  ] }] } },
  load: {}
};

// A status as the bridge sends it; an extra field set to undefined is left out.
const status = extra => Object.fromEntries(Object.entries({
  phase: 'preparing',
  keys: [{ index: 0, state: 'ready' }, { index: 1, state: 'ready' }],
  motionTailFixed: false,
  bakePaused: true,
  extraMemoryMB: 23.1,
  reasonCode: 'motion-graph-building',
  selectedKey: 0,
  ...extra
}).filter(([, v]) => v !== undefined));

test('R081-F2: graph build shows its progress instead of Ready', () => {
  const st = mapSceneStatesStatus(baseState, { 'status.load': { sceneStates: status({ motionGraphNodes: 7, motionGraphNodesReady: 3 }) } });
  assert.equal(st.phase, 'preparing');
  assert.equal(st.phaseLabel, 'Building graph (3/7)');
  assert.equal(st.phaseTone, 'warn');
  assert.equal(st.reasonText, 'Building the Motion pose graph…');
  assert.match(st.statusTitle, /3 of 7 poses ready/);
  assert.match(st.statusTitle, /room pose only/);
  assert.equal(st.readyKeys, 2);

  // Out-of-range progress is clamped; without the counts the label has no numbers.
  assert.equal(mapSceneStatesStatus(baseState, { 'status.load': { sceneStates: status({ motionGraphNodes: 7, motionGraphNodesReady: 9 }) } }).phaseLabel, 'Building graph (7/7)');
  assert.equal(mapSceneStatesStatus(baseState, { 'status.load': { sceneStates: status() } }).phaseLabel, 'Building graph');
  assert.ok(humanizeSceneStatesReason('motion-graph-building').length > 5);
});

test('R081-F2: Ready and ordinary preparing are unchanged', () => {
  const ready = mapSceneStatesStatus(baseState, { 'status.load': { sceneStates: status({ phase: 'ready', reasonCode: undefined }) } });
  assert.equal(ready.phaseLabel, 'Ready');
  assert.equal(ready.phaseTone, 'ok');
  const prep = mapSceneStatesStatus(baseState, { 'status.load': { sceneStates: status({ reasonCode: 'state-rebuilding', keys: [{ index: 0, state: 'ready' }, { index: 1, state: 'preparing' }] }) } });
  assert.equal(prep.phaseLabel, 'Preparing (1/2)');
  assert.equal(prep.reasonText, 'Updating state tails…');
});

test('R081-F2: the optional graph fields are valid SceneStatesStatus, out-of-range values are not', () => {
  const ok = status({ motionGraphNodes: 7, motionGraphNodesReady: 1 });
  assert.deepEqual(validator.errors(ok, 'event', 'SceneStatesStatus'), []);
  assert.deepEqual(validator.errors(status({ phase: 'ready', reasonCode: undefined }), 'event', 'SceneStatesStatus').length, 0);
  assert.ok(validator.errors(status({ motionGraphNodes: 1, motionGraphNodesReady: 1 }), 'event', 'SceneStatesStatus').length > 0);
  assert.ok(validator.errors(status({ motionGraphNodes: 7, motionGraphNodesReady: 9 }), 'event', 'SceneStatesStatus').length > 0);
  assert.ok(validator.errors(status({ motionGraphNodes: 2.5 }), 'event', 'SceneStatesStatus').length > 0);
});
