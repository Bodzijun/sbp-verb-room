import test from 'node:test';
import assert from 'node:assert/strict';
import { readFixture } from './helpers.mjs';
import { sourcePoints, receivers, rotateOffset } from '../src/viewport/transducers.js';
const fixture = (await readFixture('snapshot.default-physical')).messages.find(m => m.kind === 'snapshot').payload;
test('ORTF 17cm, coincident XY, Human ears 17.5cm, Ring uses host count', () => {
  const state = JSON.parse(JSON.stringify(fixture)); state.parameters.values.laz = 0;
  state.document.output.layout = -1; // T11: an explicit document layout now wins over host.effectiveLayout; -1 follows the host
  let points = receivers(state); assert.ok(Math.abs(points[0].position[1] - points[1].position[1] - 0.17) < 1e-9);
  state.host.effectiveLayout = 2; points = receivers(state); assert.deepEqual(points[0].position, points[1].position);
  state.document.output.micPattern = 7; state.document.output.radiusM = 0.0875; points = receivers(state); assert.ok(Math.abs(points[0].position[1] - points[1].position[1] - 0.175) < 1e-9);
  state.host.effectiveLayout = 8; state.host.outputChannels = 12; assert.equal(receivers(state).length, 12);
});
test('source point offsets rotate locally, exclude LFE and collapse Sum', () => {
  const state = JSON.parse(JSON.stringify(fixture)), source = state.document.sources[0]; source.format = 5; source.channels = 6;
  let points = sourcePoints(state, 0); assert.equal(points.length, 5); assert.ok(!points.some(p => p.channel === 3));
  source.sum = true; assert.equal(sourcePoints(state, 0).length, 1);
  source.sum = false; source.freePoints = true; source.offsetsM = Array.from({ length: 6 }, () => [1, 0, 0]); state.parameters.values.s1az = 90;
  points = sourcePoints(state, 0); assert.ok(Math.abs(points[0].position[0] - state.parameters.values.s1x) < 1e-8); assert.ok(Math.abs(points[0].position[1] - state.parameters.values.s1y - 1) < 1e-8);
  assert.ok(Math.abs(rotateOffset(rotateOffset([1, 2, 3], 77), -77)[0] - 1) < 1e-8);
});
test('AmbiX 1st order is 4 coincident W,Y,Z,X capsules unaffected by radius or Human ears', () => {
  const state = JSON.parse(JSON.stringify(fixture));
  state.parameters.values.laz = 25;
  state.host.outputChannels = 4;
  state.host.renderedChannels = 4;
  state.document.output.layout = 9;
  state.document.output.micPattern = 7;
  state.document.output.radiusM = 0.25;
  const pts = receivers(state);
  assert.deepEqual(pts.map(p => p.name), ['W', 'Y', 'Z', 'X']);
  assert.deepEqual(pts.map(p => p.pattern), [0, 1, 1, 1]);
  for (const p of pts) assert.deepEqual(p.position, pts[0].position);
  assert.equal(pts[1].azimuth, 115);
  assert.equal(pts[3].azimuth, 25);
});
test('AmbiX 2nd/3rd order are 9/16 coincident ACN capsules fixed by the layout', () => {
  for (const [layout, count] of [[10, 9], [11, 16]]) {
    const state = JSON.parse(JSON.stringify(fixture));
    state.parameters.values.laz = 40;
    state.host.outputChannels = count;
    state.host.renderedChannels = count;
    state.document.output.layout = layout;
    state.document.output.micPattern = 7;
    state.document.output.radiusM = 0.3;
    const pts = receivers(state);
    assert.equal(pts.length, count);
    assert.deepEqual(pts.map(p => p.name), Array.from({ length: count }, (_, i) => `ACN${i}`));
    for (const p of pts) { assert.deepEqual(p.position, pts[0].position); assert.equal(p.azimuth, 40); assert.equal(p.pattern, 0); }
  }
});
test('Decca Tree (layout 12) places 3 omni capsules with default/custom spacing, forward offset, 90° yaw and keeps 3 capsules under Human ears', () => {
  const state = JSON.parse(JSON.stringify(fixture));
  state.parameters.values.lx = 2; state.parameters.values.ly = 3; state.parameters.values.lz = 1.5; state.parameters.values.laz = 0;
  state.host.outputChannels = 6; state.host.renderedChannels = 3;
  state.document.output.layout = 12;
  state.document.output.micPattern = 0;
  let pts = receivers(state);
  assert.deepEqual(pts.map(p => p.name), ['L', 'R', 'C']);
  assert.deepEqual(pts.map(p => p.pattern), [0, 0, 0]);
  assert.ok(Math.abs(pts[0].position[1] - 4.0) < 1e-9 && Math.abs(pts[1].position[1] - 2.0) < 1e-9);
  assert.ok(Math.abs(pts[2].position[0] - 3.5) < 1e-9 && Math.abs(pts[2].position[1] - 3.0) < 1e-9);
  assert.deepEqual(pts.map(p => p.azimuth), [30, -30, 0]);

  state.document.output.deccaSpacingM = 3.0;
  state.document.output.deccaCenterForwardM = 2.0;
  state.parameters.values.laz = 90;
  pts = receivers(state);
  assert.ok(Math.abs(pts[0].position[0] - (2 - 1.5)) < 1e-9 && Math.abs(pts[0].position[1] - 3.0) < 1e-9);
  assert.ok(Math.abs(pts[1].position[0] - (2 + 1.5)) < 1e-9 && Math.abs(pts[1].position[1] - 3.0) < 1e-9);
  assert.ok(Math.abs(pts[2].position[0] - 2.0) < 1e-9 && Math.abs(pts[2].position[1] - (3 + 2.0)) < 1e-9);
  assert.deepEqual(pts.map(p => p.azimuth), [120, 60, 90]);

  state.document.output.micPattern = 7; // Human ears preserves 3 Decca capsules
  pts = receivers(state);
  assert.equal(pts.length, 3);
  assert.ok(Math.abs(pts[2].position[1] - 5.0) < 1e-9);
});
test('Spaced AB (layout 13) places 2 omni capsules by abSpacingM and collapses to ±radiusM on Human ears', () => {
  const state = JSON.parse(JSON.stringify(fixture));
  state.parameters.values.lx = 1; state.parameters.values.ly = 2; state.parameters.values.lz = 1.5; state.parameters.values.laz = 0;
  state.host.outputChannels = 2; state.host.renderedChannels = 2;
  state.document.output.layout = 13;
  state.document.output.abSpacingM = 2.4;
  state.document.output.micPattern = 0;
  let pts = receivers(state);
  assert.deepEqual(pts.map(p => p.name), ['L', 'R']);
  assert.deepEqual(pts.map(p => p.pattern), [0, 0]);
  assert.ok(Math.abs(pts[0].position[1] - (2 + 1.2)) < 1e-9 && Math.abs(pts[1].position[1] - (2 - 1.2)) < 1e-9);
  assert.deepEqual(pts.map(p => p.azimuth), [0, 0]);

  state.document.output.micPattern = 7;
  state.document.output.radiusM = 0.0875;
  pts = receivers(state);
  assert.ok(Math.abs(pts[0].position[1] - (2 + 0.0875)) < 1e-9 && Math.abs(pts[1].position[1] - (2 - 0.0875)) < 1e-9);
  assert.deepEqual(pts.map(p => p.azimuth), [90, -90]);
});
