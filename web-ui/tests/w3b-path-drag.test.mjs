import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { join } from 'node:path';
import { serve } from '../scripts/serve.mjs';
import { createCamera, project } from '../src/viewport/camera.js';
import { generateRawPathShape } from '../src/viewport/path-shapes.js';
import { evaluateTimeMap, pathArcPoint, positionForTimeMap } from '../src/viewport/movement-path.js';
import { nearestDragArc, projectDragPath } from '../src/viewport/viewport.js';

const close = (a, b, tolerance = 1e-6) => assert.ok(Math.abs(a - b) < tolerance, a + ' vs ' + b);
const points = [[1.2, 2.8, 1.2], [3.3, 4.1, 2.1], [5.6, 5.7, 2.7]];
const timed = { points, start: 20, end: 85, times: [null, 35, null], easings: ['easeIn', 'easeOut', 'linear'] };
const roomCircle = { ...generateRawPathShape({ kind: 'circle', cx: 3, cy: 4.5, radiusX: 2 }), closed: true };

test('W3b projects Circle, Figure-8, Spiral and an open path, including perspective and height', () => {
  const shapes = ['circle', 'figure8', 'spiral'].map(kind => generateRawPathShape({ kind }));
  for (const path of [...shapes, { points }]) {
    for (const view of ['plan', 'front', 'side', '3d']) {
      const camera = createCamera(view);
      const segments = projectDragPath(path, camera, 800, 540);
      const cursor = project(pathArcPoint(path, 0.31), camera, 800, 540);
      close(nearestDragArc(segments, cursor, 0.31, path.closed), 0.31, 0.002);
    }
  }
  const camera = { ...createCamera('3d'), yaw: 0, pitch: 0, distance: 4 };
  const clipped = { points: [[0, 0, 1], [5, 3, 2]] };
  const segments = projectDragPath(clipped, camera, 800, 540);
  const cursor = project(pathArcPoint(clipped, 0.42), camera, 800, 540);
  close(nearestDragArc(segments, cursor, 0.2, false), 0.42);
  assert.ok(segments[0].to < 0.8, 'clips the segment in front of the lens');

  const eight = shapes[1];
  const plan = createCamera('plan'), crossing = project([0, 0, 1.5], plan, 800, 540);
  const figure = projectDragPath(eight, plan, 800, 540);
  close(nearestDragArc(figure, crossing, 0.47, true), 0.5);
  close(nearestDragArc(figure, crossing, 0.99, true), 1);
});

test('W3b inverts window, timed knots, easing and holds and unwraps the shortest arc', () => {
  for (const u of [0.201, 0.33, 0.4275, 0.59, 0.849]) {
    close(positionForTimeMap(timed, evaluateTimeMap(timed, u), 0.45), u);
  }
  close(positionForTimeMap(timed, 0, 0.12), 0.12);
  close(positionForTimeMap(timed, 0, 0.5), 0.2);
  close(positionForTimeMap(timed, 1, 0.5), 0.85);
  const hold = { points: [[0, 0, 1], [2, 0, 1], [2, 0, 1], [4, 0, 1]], times: [null, 20, 55] };
  close(positionForTimeMap(hold, 0.5, 0.4), 0.4);
  close(positionForTimeMap(hold, 0.5, 0.1), 0.2);
  close(positionForTimeMap(hold, 0.5, 0.7), 0.55);

  const camera = createCamera('plan');
  const segments = projectDragPath(roomCircle, camera, 800, 540);
  const arc = (f, previous) => nearestDragArc(segments, project(pathArcPoint(roomCircle, f), camera, 800, 540), previous, true);
  close(arc(0.03, 0.97), 1.03);
  close(arc(0.97, 0.03), -0.03);
  close(positionForTimeMap(roomCircle, arc(0.03, 0.97), 0.97), 1);
  close(positionForTimeMap(roomCircle, arc(0.03, 0.97) / 2, 0.485), 0.515);
});

test('W3b marker gesture writes only Position in all views and honors group, link, modifiers and Follow DAW', { timeout: 60000 }, async () => {
  const require = createRequire(import.meta.url);
  const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve({ port: 0 });
  let browser;
  try {
    browser = await chromium.launch({ executablePath: 'C:/Program Files/Google/Chrome/Application/chrome.exe' });
    const page = await browser.newPage({ viewport: { width: 1280, height: 820 } });
    await page.goto(url);
    await page.waitForFunction(() => window.verbRoom?.store.ready);
    const command = async payload => {
      const response = await page.evaluate(p => window.verbRoom.store.command(p), payload);
      assert.equal(response.kind, 'ack', JSON.stringify(response.payload));
    };
    const view = patch => page.evaluate(async p => {
      window.verbRoom.store.setView(p, false);
      await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)));
    }, patch);
    const position = (id, u) => page.evaluate(async ([id, u]) => {
      const p = window.verbRoom.bridge.parameters;
      p.begin(id); p.change(id, u); p.end(id);
      await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)));
    }, [id, u]);
    const world = point => page.evaluate(async point => {
      const canvas = document.querySelector('.workspace .viewport canvas');
      const { project } = await import('/src/viewport/camera.js');
      const r = canvas.getBoundingClientRect(), camera = canvas.parentElement.liveCamera;
      const [x, y] = project(point, camera, r.width, r.height);
      return [x + r.left, y + r.top];
    }, point);
    const reset = () => page.evaluate(() => { window.verbRoom.bridge.audit.length = 0; });
    const actions = () => page.evaluate(() => window.verbRoom.bridge.audit.filter(e => e.direction === 'relay-out').map(e => e.message));
    const drag = async (a, b, { shot, modifier, via = [] } = {}) => {
      await reset();
      await page.mouse.move(...await world(a));
      if (modifier) await page.keyboard.down(modifier);
      await page.mouse.down();
      if (modifier) await page.keyboard.up(modifier);
      for (const q of [...via, b]) await page.mouse.move(...await world(q), { steps: 8 });
      if (shot && process.env.W3B_SHOT_DIR) {
        await page.evaluate(() => new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r))));
        await page.screenshot({ path: join(process.env.W3B_SHOT_DIR, shot + '.png') });
      }
      await page.mouse.up();
      assert.deepEqual(await page.evaluate(() => window.verbRoom.bridge.openGestures), []);
      return actions();
    };
    const assertGesture = (events, id) => {
      assert.ok(events.length >= 3, JSON.stringify(events));
      assert.ok(events.every(e => e.id === id), JSON.stringify(events));
      assert.deepEqual(events.map(e => e.type), ['begin', ...Array(events.length - 2).fill('change'), 'end']);
      return events.at(-2).value;
    };

    await command({ op: 'path.set', object: 0, enabled: true, ...timed });
    const selection = [{ kind: 'source', index: 0 }];
    for (const projection of ['plan', 'front', 'side', '3d']) {
      await view({ projection, selection, timelineFollowDaw: true });
      await position('s1path', 0.24);
      const from = pathArcPoint(timed, evaluateTimeMap(timed, 0.24));
      const to = pathArcPoint(timed, evaluateTimeMap(timed, 0.68));
      if (projection === 'plan') {
        await page.mouse.move(...await world(from));
        await page.waitForFunction(() => document.querySelector('.workspace .viewport canvas').title.includes('Position automation'));
        await reset();
        await page.mouse.click(...await world(from));
        assert.deepEqual(await actions(), []);
      }
      const events = await drag(from, to, { shot: ['plan', '3d'].includes(projection) ? 'drag-' + projection : null });
      close(assertGesture(events, 's1path'), 0.68, 0.025);
    }

    await view({ projection: 'plan', selection });
    const from = pathArcPoint(timed, evaluateTimeMap(timed, 0.68)), to = [5.7, 4, 2.5];
    for (const modifier of ['Shift', 'Alt']) {
      const free = await drag(from, to, { modifier });
      assert.deepEqual([...new Set(free.map(e => e.id))], ['s1x', 's1y'], JSON.stringify(free));
      assert.ok(free.some(e => e.type === 'change'));
    }
    await view({ timelineOpen: true, timelineFollowDaw: false });
    assert.deepEqual(await drag(from, to), []);
    assert.deepEqual(await drag(from, to, { modifier: 'Shift' }), []);
    await view({ timelineOpen: false, timelineFollowDaw: true });

    const circle = { points: roomCircle.points, smooth: true, closed: true };
    await command({ op: 'path.set', object: 0, enabled: true, ...circle });
    const arc = f => pathArcPoint(circle, f);
    await position('s1path', 0.94);
    const seam = await drag(arc(0.94), arc(0.05), { via: [arc(0.98), arc(0.01)] });
    close(assertGesture(seam, 's1path'), 1);
    assert.ok(seam.filter(e => e.type === 'change').every(e => e.value >= 0.93));

    await command({ op: 'path.setFlags', object: 0, endless: true });
    await page.evaluate(() => {
      window.verbRoom.store.telemetry['status.load'] = { transport: { samplePos: 48000, sampleRate: 48000, playing: true } };
    });
    await position('s1path', 0.82);
    const endless = await drag(arc(0.945), arc(0.075), { via: [arc(0.985), arc(0.025)] });
    close(assertGesture(endless, 's1path'), 0.95, 0.015);
    assert.ok(endless.filter(e => e.type === 'change').every(e => e.value >= 0.81));

    await command({ op: 'path.setFlags', object: 0, endless: false, group: 0 });
    await command({ op: 'source.add' });
    await command({ op: 'source.add' });
    const member = [[1.8, 7, 1.5], [5.8, 7, 1.5]];
    await command({ op: 'path.set', object: 1, enabled: true, points: member });
    await command({ op: 'path.setFlags', object: 1, group: 0 });
    await view({ selection: [{ kind: 'source', index: 1 }] });
    await position('s1path', 0.1);
    close(assertGesture(await drag([2.2, 7, 1.5], [4.6, 7, 1.5]), 's1path'), 0.7, 0.025);

    await command({ op: 'path.link', object: 2, target: 1, offset: [0, -1.5, 0] });
    await view({ selection: [{ kind: 'source', index: 2 }] });
    await position('s1path', 0.1);
    close(assertGesture(await drag([2.2, 5.5, 1.5], [4.6, 5.5, 1.5]), 's1path'), 0.7, 0.025);

    await command({ op: 'path.set', object: 32, enabled: true, points: [[1.8, 7.5, 1.4], [5.8, 7.5, 1.4]] });
    await view({ selection: [{ kind: 'listener', index: 0 }] });
    await position('lpath', 0.1);
    close(assertGesture(await drag([2.2, 7.5, 1.4], [4.6, 7.5, 1.4]), 'lpath'), 0.7, 0.025);
  } finally {
    await browser?.close();
    server.closeAllConnections();
    await new Promise(resolve => server.close(resolve));
  }
});
