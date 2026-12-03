import assert from 'node:assert/strict';
import fs from 'node:fs';
import test from 'node:test';
import { generatePathShapeForRoom, roomPolygonsForScene, isCompiledPathInsideRoom } from '../src/viewport/path-shapes.js';

const snap = JSON.parse(fs.readFileSync(new URL('../fixtures/snapshot.large-hall.json', import.meta.url), 'utf8'));
const scene = snap.messages.find(m => m.payload?.document?.scene).payload.document.scene;
const polygons = roomPolygonsForScene(scene);
const xs = polygons[0].map(p => p[0]), ys = polygons[0].map(p => p[1]);
const cx = (Math.min(...xs) + Math.max(...xs)) / 2, cy = (Math.min(...ys) + Math.max(...ys)) / 2;
const spiral = extra => ({ kind: 'spiral', cx, cy, z: 2.35, zEnd: 2.35, radiusX: 2, radiusY: 2, nodes: 24, spiralTurns: 2, spiralOutIn: true, ...extra });

test('spiral Start Z far from End Z keeps the radii and compresses the height span instead of collapsing to a needle', () => {
  for (const params of [spiral({ z: 0.05 }), spiral({ z: 0.05, radiusX: 10, radiusY: 5 }), spiral({ z: 18.3, zEnd: 1.5 }), spiral({ z: 16.65, zEnd: 9.25 })]) {
    const fit = generatePathShapeForRoom(params, scene, true);
    assert.equal(fit.outsideRoom, true);
    assert.equal(fit.appliedScale, 1, `radii kept for ${JSON.stringify({ z: params.z, zEnd: params.zEnd })}`);
    assert.ok(fit.appliedZScale < 1 && fit.appliedZScale > 0, 'height span compressed');
    assert.equal(fit.fittedParams.radiusX, params.radiusX);
    assert.equal(fit.fittedParams.radiusY, params.radiusY);
    assert.ok(isCompiledPathInsideRoom(scene, polygons, fit.fittedPath), 'fitted spiral lies inside the room');
    assert.ok(Math.abs(fit.fittedParams.z - fit.fittedParams.zEnd) < Math.abs(params.z - params.zEnd), 'Start and End Z moved toward each other');
  }
});

test('spiral that fits is untouched; radii still shrink when the footprint itself leaves the room', () => {
  const ok = generatePathShapeForRoom(spiral({ z: 1.5, zEnd: 2.35 }), scene, true);
  assert.equal(ok.outsideRoom, false);
  assert.equal(ok.appliedScale, 1);
  assert.equal(ok.appliedZScale ?? 1, 1);
  const big = generatePathShapeForRoom(spiral({ radiusX: 120, radiusY: 60 }), scene, true);
  assert.equal(big.outsideRoom, true);
  assert.ok(big.appliedScale < 1 && big.appliedScale > 0.02);
  assert.ok(isCompiledPathInsideRoom(scene, polygons, big.fittedPath));
});
