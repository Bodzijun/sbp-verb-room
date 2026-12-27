// R081-F3: the footer status line says how far the Motion pose graph is, instead of "Motion: ready", while the
// Scene States status of the same status.load event reports the graph build (R081-F2 fields). Display only.
import test from 'node:test';
import assert from 'node:assert/strict';
import { motionGraphBuild, motionStatusText } from '../src/state/selectors.js';
import { mapSceneStatesStatus } from '../src/state/scene-states.js';

const state = { document: { motionTail: true, scene: { stateAxes: [{ id: 1, name: 'Doors', interp: 'linear', minMs: 50, keys: [
  { index: 0, pos: 0, name: 'Closed', overrides: [] }, { index: 1, pos: 1, name: 'Open', overrides: [] }] }] } },
  capabilities: { features: { 'scene.states': { available: true, status: 'preview', limits: { axes: 1, keys: 3, overrides: 32, stateMemoryMB: 256 } } } },
  load: {} };
const building = (ready, nodes = 7) => ({ phase: 'preparing', reasonCode: 'motion-graph-building', keys: [{ index: 0, state: 'ready' }, { index: 1, state: 'ready' }],
  motionTailFixed: false, bakePaused: true, extraMemoryMB: 20, motionGraphNodes: nodes, motionGraphNodesReady: ready });
const load = (motionTail, sceneStates) => Object.fromEntries(Object.entries({ state: 2, motionTail, sceneStates }).filter(([, v]) => v !== undefined));

test('R081-F3: the status line shows the graph build with its progress, not "Motion: ready"', () => {
  const event = load('ready', building(3));
  assert.equal(motionStatusText(state, event), 'Motion: building graph (3/7)…');
  // The same event drives the Scene States panel: both say the graph is not ready yet.
  assert.equal(mapSceneStatesStatus(state, { 'status.load': event }).phaseLabel, 'Building graph (3/7)');
  assert.equal(motionStatusText(state, load('ready', building(7))), 'Motion: building graph (7/7)…');
  assert.equal(motionStatusText(state, load('ready', building(9))), 'Motion: building graph (7/7)…', 'progress is clamped');
  assert.equal(motionStatusText(state, load('ready', { ...building(0), motionGraphNodes: undefined, motionGraphNodesReady: undefined })),
               'Motion: building graph…', 'reason code without counts');
  // Progress increases with the events.
  const seen = [1, 2, 4, 6].map(n => motionStatusText(state, load('ready', building(n))));
  assert.deepEqual(seen, ['Motion: building graph (1/7)…', 'Motion: building graph (2/7)…', 'Motion: building graph (4/7)…', 'Motion: building graph (6/7)…']);
});

test('R081-F3: everything else is unchanged', () => {
  // Graph built (Ready without the graph fields), no Scene States status (older bridge), other preparing reasons.
  assert.equal(motionStatusText(state, load('ready', { phase: 'ready', keys: [], motionTailFixed: false, bakePaused: false, extraMemoryMB: 0 })), 'Motion: ready');
  assert.equal(motionStatusText(state, load('ready')), 'Motion: ready');
  assert.equal(motionStatusText(state, load('ready', { ...building(2), reasonCode: 'state-rebuilding', motionGraphNodes: undefined, motionGraphNodesReady: undefined })), 'Motion: ready');
  assert.equal(motionStatusText(state, load('ready', { ...building(2), motionGraphNodes: 1 , reasonCode: 'state-rebuilding' })), 'Motion: ready', 'one node is not a graph');
  // The tail itself is not ready yet: the old text wins over the graph.
  assert.equal(motionStatusText(state, load('preparing', building(2))), 'Motion: preparing tail…');
  // Motion off: no status text at all.
  assert.equal(motionStatusText({ ...state, document: { ...state.document, motionTail: false } }, load('ready', building(2))), '');
  // Without a load event the stored load state is used, as before.
  assert.equal(motionStatusText({ ...state, load: { motionTail: 'ready', sceneStates: building(5) } }), 'Motion: building graph (5/7)…');
  assert.equal(motionStatusText({ ...state, load: { motionTail: 'ready' } }), 'Motion: ready');
  assert.equal(motionGraphBuild(undefined), null);
  assert.deepEqual(motionGraphBuild(building(4)), { ready: 4, nodes: 7 });
});
