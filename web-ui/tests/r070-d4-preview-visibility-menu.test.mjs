// R070-D4: preview visibility menus (Navigation / Helpers / Objects).
// Covers: groups, keyboard + mouse, one open list at a time, every item really hides / shows its layer, the "N hidden" counter,
// zero layout shift (toolbar and viewport rectangles are identical closed / open / after switching), the "selected or edited items
// stay visible" rule, old projects and presets (nothing hidden), schema and persistence rules.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { existsSync, readFileSync } from 'node:fs';
import { mkdir } from 'node:fs/promises';
import { join } from 'node:path';
import { serve } from '../scripts/serve.mjs';
import { WHATS_NEW } from '../src/about-data.js';
import { VIS_GROUPS, VIS_LAYERS, VIS_KEYS, VIS_PREF_KEYS, layerShown, hiddenCount, hiddenLayers, groupCaption } from '../src/viewport/visibility.js';

const readJson = rel => JSON.parse(readFileSync(new URL(rel, import.meta.url), 'utf8'));

test('R070-D4 unit: every layer defaults to visible, counts follow the preferences, schemas know the new keys', () => {
  assert.deepEqual(VIS_GROUPS.map(g => g.label), ['Navigation', 'Helpers', 'Objects']);
  // Old projects / presets / fresh installs: no key at all, or an empty preference object, means everything is shown.
  for (const prefs of [undefined, null, {}, { accent: '#15d5a5', viewportTheme: 'Amber' }, { showPaths: true, showZones: true, showClutter: true }]) {
    for (const key of VIS_KEYS) assert.equal(layerShown(prefs, key), true, `${key} must default to visible`);
    for (const group of VIS_GROUPS) assert.equal(hiddenCount(prefs, group.id), 0);
  }
  assert.equal(new Set(VIS_PREF_KEYS).size, VIS_KEYS.length, 'preference keys are unique');
  const prefs = { showPaths: false, showSources: false, showStateTint: false, showGrid: false, showZones: true };
  assert.equal(hiddenCount(prefs, 'objects'), 3);
  assert.equal(hiddenCount(prefs, 'helpers'), 1);
  assert.equal(hiddenCount(prefs, 'navigation'), 0);
  assert.deepEqual(hiddenLayers(prefs, 'objects').sort(), ['paths', 'sources', 'stateTint']);
  assert.equal(groupCaption('objects', 2), 'Objects · 2 hidden');
  assert.equal(groupCaption('objects', 0), 'Objects');
  assert.equal(groupCaption('helpers', 1), 'Helpers · 1 hidden');
  // Every preference key is a typed boolean in both contract schemas (the bridge accepts any boolean preference key).
  const commandPrefs = readJson('../schema/command.schema.json').$defs.PreferencesSet.properties.patch.properties;
  const statePrefs = readJson('../schema/state.schema.json').$defs.Snapshot?.properties?.preferences?.properties
    ?? Object.values(readJson('../schema/state.schema.json').$defs).map(d => d?.properties?.preferences?.properties).find(Boolean);
  for (const key of VIS_PREF_KEYS) {
    assert.deepEqual(commandPrefs[key], { type: 'boolean' }, `command schema: ${key}`);
    assert.deepEqual(statePrefs[key], { type: 'boolean' }, `state schema: ${key}`);
  }
  assert.ok(Array.isArray(WHATS_NEW) && WHATS_NEW.length > 0 && WHATS_NEW.every(line => typeof line === 'string' && line.length > 0), 'What\'s New lists the current release (the preview menus shipped in 0.7.0)');
});

test('R070-D4 unit: the old toolbar buttons are gone from the source, the menus own the switches', () => {
  const app = readFileSync(new URL('../src/app.js', import.meta.url), 'utf8');
  const menus = readFileSync(new URL('../src/components/viewport-menus.js', import.meta.url), 'utf8');
  assert.doesNotMatch(app, /function (pathsButton|zonesButton|clutterButton)\b/);
  assert.match(app, /viewportMenus\(\{ store, viewport \}\)/);
  assert.match(app, /button\('Energy'/); assert.match(app, /button\('Rays'/); assert.match(app, /function modButton\(\)/);
  for (const attr of ['data-paths-toggle', 'data-zones-toggle', 'data-clutter-toggle']) assert.ok(menus.includes(attr), `${attr} kept on the menu item`);
  assert.match(menus, /aria-expanded/); assert.match(menus, /aria-pressed/); assert.match(menus, /data-focus-key/);
});

async function launch(t) {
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
  const shots = process.env.VERB_R070_D4_SHOTS;
  if (shots) await mkdir(shots, { recursive: true });
  return { browser, url, shots };
}

async function openPage(browser, url, { width = 1360, height = 860, fixture = 'scene-states' } = {}) {
  const page = await browser.newPage({ viewport: { width, height } });
  const errors = [];
  page.on('pageerror', err => errors.push(err.message));
  await page.goto(`${url}/?dev=0&fixture=${fixture}`);
  await page.waitForFunction(() => window.verbRoom?.store.ready && document.querySelector('.viewport-toolbar') && document.querySelector('[data-vis-trigger=objects]'));
  return { page, errors };
}

const rects = page => page.evaluate(() => {
  const r = sel => { const e = document.querySelector(sel); if (!e) return null; const b = e.getBoundingClientRect(); return [b.x, b.y, b.width, b.height].map(v => Math.round(v * 10) / 10); };
  return {
    toolbar: r('.viewport-toolbar'), section: r('.viewport-section'), viewport: r('.viewport'), canvas: r('.viewport canvas'),
    persp: r('.persp-buttons'), overlay: r('.overlay-buttons'),
    navigation: r('[data-vis-trigger=navigation]'), helpers: r('[data-vis-trigger=helpers]'), objects: r('[data-vis-trigger=objects]'),
    energy: r('.overlay-buttons > button'), rack: r('.rack, .edit-inspector')
  };
});
const sameRects = (a, b, label) => assert.deepEqual(b, a, `${label}: layout moved`);
const layers = page => page.evaluate(() => JSON.parse(document.querySelector('.viewport').dataset.visLayers || '{}'));
const settle = page => page.evaluate(() => new Promise(r => requestAnimationFrame(() => requestAnimationFrame(() => setTimeout(r, 30)))));
const openMenu = async (page, id) => { if (await page.locator(`[data-vis-trigger=${id}]`).getAttribute('aria-expanded') !== 'true') await page.click(`[data-vis-trigger=${id}]`); await page.locator(`[data-vis-popup=${id}]`).waitFor(); };
const popupCount = page => page.locator('.vis-popup').count();
const prefs = page => page.evaluate(() => window.verbRoom.store.state.preferences || {});
const until = (page, fn, arg) => page.waitForFunction(fn, arg, { timeout: 8000 });

/** Scene with something in every layer: path on source 0, a zone, a portal, 12 clutter objects, Studio Door states. */
async function richScene(page) {
  await page.evaluate(async () => {
    const { store } = window.verbRoom;
    await store.command({ op: 'path.set', object: 0, points: [[2, 2, 1.5], [6, 4, 1.5], [9, 3, 1.5]], enabled: true });
    await store.command({ op: 'zone.create', kind: 'box', points: [[1, 4], [3, 6]], name: 'Door' });
    await store.command({ op: 'portal.create', name: 'Stage echo' });
    await store.command({ op: 'room.setClutter', count: 12, seed: 5 });
    store.setView({ page: 'main', projection: '3d', selection: [], zoneEdit: null, portalEdit: null, pathEditing: null, pathDrawing: null }, false);
  });
  await until(page, () => { const l = JSON.parse(document.querySelector('.viewport').dataset.visLayers || '{}'); return l.paths > 0 && l.zones > 0 && l.portals > 0 && l.clutter > 0 && l.stateTint > 0 && l.stateLabels > 0; });
}

test('R070-D4 browser: three groups, mouse and keyboard, one open list, closing rules', { timeout: 120000 }, async t => {
  const { browser, url } = await launch(t);
  const { page, errors } = await openPage(browser, url);
  await richScene(page);

  // (a) structure: Navigation / Helpers / Objects next to at most three pinned buttons
  const triggers = await page.locator('.overlay-buttons .vis-trigger').evaluateAll(els => els.map(e => ({ text: e.textContent.trim(), expanded: e.getAttribute('aria-expanded'), popup: e.getAttribute('aria-haspopup'), controls: e.getAttribute('aria-controls') })));
  assert.deepEqual(triggers.map(x => x.text), ['Navigation', 'Helpers', 'Objects']);
  assert.ok(triggers.every(x => x.expanded === 'false' && x.popup === 'true' && x.controls));
  const pinned = await page.locator('.overlay-buttons > button').allInnerTexts();
  assert.deepEqual(pinned.map(s => s.trim()), ['Energy', 'Rays', 'Mod'], 'only three pinned buttons remain');
  assert.equal(await popupCount(page), 0, 'lists are not in the DOM while closed');
  for (const gone of ['Clutter', 'Paths', 'Zones']) assert.equal(await page.locator('.overlay-buttons > button', { hasText: new RegExp(`^${gone}$`) }).count(), 0, `${gone} moved into a menu`);
  assert.equal(await page.locator('.persp-buttons button').count(), 4, 'Plan / Front / Side / 3D stay on the toolbar');

  // (a) mouse: open, one at a time, aria-expanded follows
  await page.click('[data-vis-trigger=objects]');
  assert.equal(await page.getAttribute('[data-vis-trigger=objects]', 'aria-expanded'), 'true');
  assert.equal(await popupCount(page), 1);
  await page.click('[data-vis-trigger=helpers]');
  assert.equal(await popupCount(page), 1, 'opening another list closes the first');
  assert.equal(await page.getAttribute('[data-vis-trigger=objects]', 'aria-expanded'), 'false');
  assert.equal(await page.getAttribute('[data-vis-trigger=helpers]', 'aria-expanded'), 'true');
  const ids = await page.evaluate(() => { const p = document.querySelector('.vis-popup'); return { id: p.id, controls: document.querySelector('[data-vis-trigger=helpers]').getAttribute('aria-controls'), role: p.getAttribute('role') }; });
  assert.equal(ids.id, ids.controls); assert.equal(ids.role, 'group');
  await page.click('[data-vis-trigger=helpers]');
  assert.equal(await popupCount(page), 0, 'a second click on the trigger closes it');

  // closes on a click outside: canvas, another toolbar control, another panel
  await openMenu(page, 'objects');
  await page.mouse.click(300, 400);
  await until(page, () => !document.querySelector('.vis-popup'));
  await openMenu(page, 'navigation');
  await page.click('.overlay-buttons > button >> text=Energy'); // pinned control: closes the list, then does its own job
  await until(page, () => !document.querySelector('.vis-popup'));
  await page.click('.overlay-buttons > button >> text=Energy');
  await openMenu(page, 'helpers');
  await page.click('.footer-status');
  await until(page, () => !document.querySelector('.vis-popup'));

  // closes when the projection or the page changes
  await openMenu(page, 'objects');
  await page.click('.persp-buttons button >> text=Front');
  await until(page, () => !document.querySelector('.vis-popup'));
  assert.equal(await page.evaluate(() => window.verbRoom.store.view.menuOpen), null);
  await openMenu(page, 'objects');
  await page.click('.header-actions .primary');
  await page.waitForFunction(() => window.verbRoom.store.view.page === 'edit');
  assert.equal(await popupCount(page), 0, 'page switch closes the list');
  await page.click('.header .primary');
  await page.waitForFunction(() => window.verbRoom.store.view.page === 'main');

  // keyboard: Enter opens, ArrowDown / Up / Home / End move, Space toggles without losing focus, Esc closes and returns to the trigger
  await page.focus('[data-vis-trigger=helpers]');
  await page.keyboard.press('Enter');
  await page.locator('[data-vis-popup=helpers]').waitFor();
  assert.equal(await page.getAttribute('[data-vis-trigger=helpers]', 'aria-expanded'), 'true');
  await page.keyboard.press('ArrowDown');
  const focusKey = () => page.evaluate(() => document.activeElement?.getAttribute('data-focus-key'));
  assert.equal(await focusKey(), 'vis-grid', 'first enabled item takes focus');
  await page.keyboard.press('ArrowDown'); assert.equal(await focusKey(), 'vis-scale');
  await page.keyboard.press('End'); assert.equal(await focusKey(), 'vis-ray-order-2');
  await page.keyboard.press('Home'); assert.equal(await focusKey(), 'vis-grid');
  await page.keyboard.press('Space');
  await until(page, () => window.verbRoom.store.state.preferences.showGrid === false);
  await page.locator('[data-vis-popup=helpers]').waitFor();
  assert.equal(await page.getAttribute('[data-vis-layer=grid]', 'aria-pressed'), 'false');
  await until(page, () => document.activeElement?.getAttribute('data-focus-key') === 'vis-grid');   // focus survives the re-render
  await page.keyboard.press('Enter');
  await until(page, () => window.verbRoom.store.state.preferences.showGrid === true);
  await page.keyboard.press('Escape');
  await until(page, () => !document.querySelector('.vis-popup'));
  await until(page, () => document.activeElement?.getAttribute('data-vis-trigger') === 'helpers');
  // ArrowDown on a closed trigger opens and enters; Tab leaves and closes
  await page.focus('[data-vis-trigger=objects]');
  await page.keyboard.press('ArrowDown');
  await page.locator('[data-vis-popup=objects]').waitFor();
  assert.equal(await focusKey(), 'vis-sources');
  await page.keyboard.press('Tab');
  await until(page, () => !document.querySelector('.vis-popup'));
  assert.deepEqual(errors, []);
  await page.close();
});

test('R070-D4 browser: no layout shift — toolbar and viewport keep their rectangles closed, open and after switching', { timeout: 120000 }, async t => {
  const { browser, url } = await launch(t);
  for (const size of [{ width: 1360, height: 860 }, { width: 900, height: 600 }]) {
    for (const hash of ['main', 'edit']) {
      const { page, errors } = await openPage(browser, url, size);
      await richScene(page);
      if (hash === 'edit') { await page.evaluate(() => window.verbRoom.store.setView({ page: 'edit', projection: '3d', selection: [] }, false)); await page.waitForSelector('.edit-layout'); await settle(page); }
      const tag = `${hash} ${size.width}x${size.height}`;
      const closed = await rects(page);
      // toolbar sits on exactly one controls row: perspectives and overlay buttons share a baseline, nothing overflows sideways
      assert.equal(closed.persp[1], closed.overlay[1], `${tag}: one controls row`);
      assert.ok(closed.overlay[0] + closed.overlay[2] <= closed.toolbar[0] + closed.toolbar[2] + 0.5, `${tag}: controls inside the toolbar`);
      assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), `${tag}: no sideways scroll`);
      for (const id of ['navigation', 'helpers', 'objects']) {
        await page.click(`[data-vis-trigger=${id}]`);
        await page.locator(`[data-vis-popup=${id}]`).waitFor();
        await settle(page);
        sameRects(closed, await rects(page), `${tag}: ${id} open`);
        const popup = await page.evaluate(() => { const b = document.querySelector('.vis-popup').getBoundingClientRect(); const s = document.querySelector('.viewport-section').getBoundingClientRect(); return { inside: b.left >= s.left - 1 && b.right <= s.right + 1 && b.bottom <= innerHeight, pos: getComputedStyle(document.querySelector('.vis-popup')).position }; });
        assert.equal(popup.pos, 'absolute', `${tag}: ${id} list is an overlay`);
        assert.ok(popup.inside, `${tag}: ${id} list stays inside the preview area`);
      }
      // switch several layers off (the counter changes) — still nothing moves, trigger widths stay constant
      await openMenu(page, 'objects');
      for (const key of ['sources', 'listener', 'paths', 'zones', 'clutter']) { await page.click(`[data-vis-layer=${key}]`); await until(page, p => window.verbRoom.store.state.preferences[p] === false, VIS_LAYERS[key].pref); }
      await page.locator('[data-vis-popup=objects]').waitFor();
      await settle(page);
      assert.equal(await page.getAttribute('[data-vis-trigger=objects]', 'data-vis-badge'), '5');
      sameRects(closed, await rects(page), `${tag}: 5 hidden`);
      await page.keyboard.press('Escape');
      await page.mouse.click(5, 5);
      await until(page, () => !document.querySelector('.vis-popup'));
      sameRects(closed, await rects(page), `${tag}: closed again with 5 hidden`);
      assert.deepEqual(errors, []);
      await page.close();
    }
  }
});

test('R070-D4 browser: every item hides / shows its layer, "N hidden" is right, selected and edited items stay visible', { timeout: 180000 }, async t => {
  const { browser, url } = await launch(t);
  const { page, errors } = await openPage(browser, url);
  await richScene(page);
  const docBefore = await page.evaluate(() => JSON.stringify(window.verbRoom.store.state.document));
  const stateBefore = await page.evaluate(() => JSON.stringify([window.verbRoom.store.telemetry['sceneState.live'] ?? null, window.verbRoom.store.state.sceneState ?? null]));
  const base = await layers(page);
  for (const key of VIS_KEYS) assert.ok(base[key] > 0, `fixture draws ${key} (${base[key]})`);

  const hiddenText = async id => (await page.locator(`[data-vis-caption=${id}]`).textContent()).trim();

  for (const key of VIS_KEYS) {
    const def = VIS_LAYERS[key];
    await openMenu(page, def.group);
    const before = await layers(page);
    await page.click(`[data-vis-layer=${key}]`);
    await until(page, ([p, v]) => window.verbRoom.store.state.preferences[p] === v, [def.pref, false]);
    await until(page, ([k]) => JSON.parse(document.querySelector('.viewport').dataset.visLayers)[k] === 0, [key]);
    const after = await layers(page);
    assert.equal(after[key], 0, `${key}: hidden → nothing drawn`);
    assert.equal(await page.getAttribute(`[data-vis-layer=${key}]`, 'aria-pressed'), 'false');
    assert.equal(await page.getAttribute(`[data-vis-trigger=${def.group}]`, 'data-vis-badge'), '1', `${key}: the group counts one hidden layer`);
    // the layer-specific DOM effect
    if (key === 'scale') assert.equal(await page.evaluate(() => getComputedStyle(document.querySelector('.viewport-scale')).display), 'none');
    if (key === 'info') assert.equal(await page.evaluate(() => [getComputedStyle(document.querySelector('.viewport-badge')).display, getComputedStyle(document.querySelector('.viewport-hint')).display].join()), 'none,none');
    // untouched layers are untouched
    for (const other of VIS_KEYS) if (other !== key && layerShown(await prefs(page), other)) assert.equal(after[other] > 0, true, `${key} off must not hide ${other}`);
    // back on
    await page.click(`[data-vis-layer=${key}]`);
    await until(page, ([p]) => window.verbRoom.store.state.preferences[p] === true, [def.pref]);
    await until(page, ([k]) => JSON.parse(document.querySelector('.viewport').dataset.visLayers)[k] > 0, [key]);
    assert.equal((await layers(page))[key], before[key], `${key}: shown again → same drawing as before`);
    if (key === 'scale') assert.notEqual(await page.evaluate(() => getComputedStyle(document.querySelector('.viewport-scale')).display), 'none');
    if (key === 'info') assert.notEqual(await page.evaluate(() => getComputedStyle(document.querySelector('.viewport-badge')).display), 'none');
  }

  // counter: three objects + two helpers off
  await openMenu(page, 'objects');
  for (const key of ['sources', 'stateTint', 'portals']) { await page.click(`[data-vis-layer=${key}]`); await until(page, p => window.verbRoom.store.state.preferences[p] === false, VIS_LAYERS[key].pref); }
  assert.equal(await hiddenText('objects'), 'Objects · 3 hidden');
  assert.equal(await page.getAttribute('[data-vis-trigger=objects]', 'aria-label'), 'Objects · 3 hidden');
  assert.equal((await page.locator('[data-vis-trigger=objects] .vis-badge').textContent()).trim(), '3');
  assert.equal(await page.locator('.vis-showall').isDisabled(), false);
  await openMenu(page, 'helpers');
  for (const key of ['grid', 'names']) { await page.click(`[data-vis-layer=${key}]`); await until(page, p => window.verbRoom.store.state.preferences[p] === false, VIS_LAYERS[key].pref); }
  assert.equal(await hiddenText('helpers'), 'Helpers · 2 hidden');
  assert.equal(await page.getAttribute('[data-vis-trigger=objects]', 'data-vis-badge'), '3', 'the other group keeps its own count');
  assert.equal(await page.getAttribute('[data-vis-trigger=navigation]', 'data-vis-badge'), '0');
  // Show all resets just this group
  await page.click('[data-vis-popup=helpers] .vis-showall');
  await until(page, () => window.verbRoom.store.state.preferences.showGrid === true && window.verbRoom.store.state.preferences.showNames === true);
  assert.equal(await hiddenText('helpers'), 'Helpers');
  assert.equal(await page.getAttribute('[data-vis-trigger=objects]', 'data-vis-badge'), '3');
  await openMenu(page, 'objects');
  await page.click('[data-vis-popup=objects] .vis-showall');
  await until(page, () => ['showSources', 'showStateTint', 'showPortals'].every(k => window.verbRoom.store.state.preferences[k] === true));
  assert.equal(await hiddenText('objects'), 'Objects');
  assert.equal(await page.locator('.vis-showall').isDisabled(), true);

  // Scene State preview layers are independent and do not touch the state or the sound
  await openMenu(page, 'objects');
  await page.click('[data-vis-layer=stateLabels]');
  await until(page, () => JSON.parse(document.querySelector('.viewport').dataset.visLayers).stateLabels === 0);
  let l = await layers(page);
  assert.ok(l.stateTint > 0, 'tint stays while only the labels are hidden');
  await page.click('[data-vis-layer=stateLabels]');
  await page.click('[data-vis-layer=stateTint]');
  await until(page, () => JSON.parse(document.querySelector('.viewport').dataset.visLayers).stateTint === 0);
  l = await layers(page);
  assert.ok(l.stateLabels > 0, 'labels stay while only the tint is hidden');
  await page.click('[data-vis-layer=stateTint]');
  await until(page, () => window.verbRoom.store.state.preferences.showStateTint === true);
  assert.equal(await page.evaluate(() => JSON.stringify(window.verbRoom.store.state.document)), docBefore, 'hiding / showing never edits the scene');
  assert.equal(await page.evaluate(() => JSON.stringify([window.verbRoom.store.telemetry['sceneState.live'] ?? null, window.verbRoom.store.state.sceneState ?? null])), stateBefore, 'Scene State 1 is untouched');
  assert.deepEqual(Object.keys(await page.evaluate(() => window.verbRoom.store.state.document)).filter(k => /^show/.test(k)), [], 'no show* key in the document');

  // (d) selected / edited items stay visible although their group is off
  const hideAll = async () => {
    await page.evaluate(keys => window.verbRoom.store.command({ op: 'preferences.set', patch: Object.fromEntries(keys.map(k => [k, false])) }), VIS_PREF_KEYS);
    await until(page, () => window.verbRoom.store.state.preferences.showStateTint === false && window.verbRoom.store.state.preferences.showSources === false);
    await settle(page);
  };
  await hideAll();
  l = await layers(page);
  for (const key of VIS_KEYS) assert.equal(l[key], 0, `everything hidden: ${key}`);
  const view = patch => page.evaluate(p => window.verbRoom.store.setView(p, false), patch).then(() => settle(page));
  await view({ selection: [{ kind: 'source', index: 0 }] });
  l = await layers(page);
  assert.equal(l.sources, 1, 'selected source stays'); assert.ok(l.names >= 1 && l.orientation >= 1, 'selected source keeps its name and heading'); assert.equal(l.listener, 0);
  await view({ selection: [{ kind: 'listener', index: 0 }] });
  l = await layers(page); assert.equal(l.listener, 1); assert.equal(l.sources, 0);
  await view({ selection: [], pathEditing: 0 });
  l = await layers(page); assert.equal(l.paths, 1, 'a path being edited stays'); assert.equal(l.sources, 1, 'its source stays too');
  await view({ pathEditing: null, pathDrawing: 0, pathDraft: null });
  l = await layers(page); assert.equal(l.sources, 1, 'a source whose path is being drawn stays');
  const display = sel => page.evaluate(q => getComputedStyle(document.querySelector(q)).display, sel);
  assert.notEqual(await display('.viewport-hint'), 'none', 'the path drawing hint stays while Info text is off');
  assert.equal(await display('.viewport-badge'), 'none', 'caption hidden with Info text off');
  await view({ pathDrawing: null, pathDraft: null });
  assert.equal(await display('.viewport-hint'), 'none', 'hint hidden again once nothing is being drawn');
  await view({ energy: true });
  assert.notEqual(await display('.viewport-badge'), 'none', 'the caption carries the Energy notes and stays while Energy is on');
  await view({ energy: false, projection: '3d' });
  assert.equal(await display('.viewport-badge'), 'none');
  const zoneId = await page.evaluate(() => window.verbRoom.store.state.document.zones[0].id);
  await view({ zoneEdit: zoneId });
  l = await layers(page); assert.equal(l.zones, 1, 'a selected zone stays');
  await view({ zoneEdit: null, page: 'edit', tool: 'zoneBox', projection: 'plan' });
  l = await layers(page); assert.equal(l.zones, await page.evaluate(() => window.verbRoom.store.state.document.zones.length), 'a zone tool shows every zone');
  await view({ tool: 'move', projection: '3d' });
  const portalId = await page.evaluate(() => window.verbRoom.store.state.document.portals[0].id);
  await view({ portalEdit: portalId });
  l = await layers(page); assert.equal(l.portals, 1, 'a portal being edited stays');
  await view({ portalEdit: null });
  l = await layers(page); assert.equal(l.portals, 0);
  const keyIndex = await page.evaluate(() => window.verbRoom.store.state.document.scene.stateAxes[0].keys.find(k => k.index !== 0).index);
  await view({ page: 'edit', stateKeyEdit: keyIndex });
  l = await layers(page); assert.ok(l.stateTint > 0 && l.stateLabels > 0, 'a state key being edited shows tint and labels');
  await view({ stateKeyEdit: null });
  l = await layers(page); assert.equal(l.stateTint, 0); assert.equal(l.stateLabels, 0);
  assert.deepEqual(errors, []);
  await page.close();
});

test('R070-D4 browser: old projects and presets show everything; Navigation and Edit room items', { timeout: 120000 }, async t => {
  const { browser, url } = await launch(t);
  // (e) a fresh session / an old project: no show* key anywhere
  for (const fixture of ['default-physical', 'scene-states', 'portal-out-targets']) {
    const { page, errors } = await openPage(browser, url, { fixture });
    const p = await prefs(page);
    assert.deepEqual(Object.keys(p).filter(k => VIS_PREF_KEYS.includes(k)), [], `${fixture}: no visibility key stored`);
    for (const id of ['navigation', 'helpers', 'objects']) assert.equal(await page.getAttribute(`[data-vis-trigger=${id}]`, 'data-vis-badge'), '0', `${fixture}: ${id} nothing hidden`);
    const l = await layers(page);
    assert.ok(l.grid > 0 && l.scale === 1 && l.info === 1 && l.listener === 1 && l.sources >= 1 && l.names >= 1, `${fixture}: everything drawn ${JSON.stringify(l)}`);
    assert.equal(await page.locator('.vis-badge:not(.empty)').count(), 0, 'no badge on any trigger');
    assert.deepEqual(errors, []);
    await page.close();
  }
  // a previous release only knew showPaths / showZones / showClutter: they keep working and are counted
  {
    const { page } = await openPage(browser, url);
    await richScene(page);
    await page.evaluate(() => window.verbRoom.store.command({ op: 'preferences.set', patch: { showPaths: false, showZones: false } }));
    await until(page, () => window.verbRoom.store.state.preferences.showZones === false);
    assert.equal(await page.getAttribute('[data-vis-trigger=objects]', 'data-vis-badge'), '2');
    assert.equal(await page.getAttribute('[data-vis-trigger=helpers]', 'data-vis-badge'), '0');
    await openMenu(page, 'objects');
    assert.equal(await page.getAttribute('[data-paths-toggle]', 'data-paths-toggle'), 'off');
    assert.equal(await page.getAttribute('[data-zones-toggle]', 'data-zones-toggle'), 'off');
    assert.equal(await page.getAttribute('[data-clutter-toggle]', 'data-clutter-toggle'), 'on');
    await page.click('[data-zones-toggle]');
    await until(page, () => window.verbRoom.store.state.preferences.showZones === true);
    assert.equal(await page.getAttribute('[data-vis-trigger=objects]', 'data-vis-badge'), '1');
    await page.close();
  }
  // Navigation and the Main / Edit room differences
  {
    const { page } = await openPage(browser, url);
    await openMenu(page, 'navigation');
    const nav = await page.locator('[data-vis-popup=navigation] .vis-item').allInnerTexts();
    assert.deepEqual(nav.map(s => s.replace(/\s+/g, ' ').trim().replace(/ (F|⇧F)$/, '')), ['Frame all', 'Frame selection', 'Lock pan', 'Lock Main viewport']);
    await page.click('[data-vis-nav=lock-pan]');
    await until(page, () => window.verbRoom.store.state.document.editorFlags.navLocked === true);
    assert.equal(await page.getAttribute('[data-vis-trigger=navigation]', 'data-vis-badge'), '1', 'navigation shows how many locks are on');
    await page.click('[data-vis-nav=lock-pan]');
    await until(page, () => window.verbRoom.store.state.document.editorFlags.navLocked === false);
    await page.click('[data-vis-nav=lock-main]');
    await until(page, () => window.verbRoom.store.state.preferences.mainViewportLocked === true);
    assert.equal(await page.getAttribute('[data-vis-nav=lock-main]', 'aria-label'), 'Lock Main viewport');
    await page.click('[data-vis-nav=lock-main]');
    await until(page, () => window.verbRoom.store.state.preferences.mainViewportLocked === false);
    await page.click('.vis-item >> text=Frame all');
    await until(page, () => !document.querySelector('.vis-popup'));
    await openMenu(page, 'helpers');
    assert.equal(await page.locator('[data-vis-nav=inset]').count(), 0, 'perspective inset exists only in Edit room');
    await page.click('[data-ray-order="0"]');
    await until(page, () => window.verbRoom.store.view.rayOrder === 0);
    assert.equal(await page.getAttribute('[data-ray-order="0"]', 'aria-pressed'), 'true');
    assert.equal(await page.getAttribute('[data-ray-order="2"]', 'aria-pressed'), 'false');
    await page.click('[data-ray-order="2"]');
    await page.keyboard.press('Escape');
    // Edit room
    await page.evaluate(() => window.verbRoom.store.setView({ page: 'edit', projection: 'plan', selection: [] }, false));
    await page.waitForSelector('.edit-layout');
    await openMenu(page, 'navigation');
    const editNav = await page.locator('[data-vis-popup=navigation] .vis-item').allInnerTexts();
    assert.equal(editNav.some(s => /Lock Main viewport/.test(s)), false, 'Main-only lock is not offered in Edit room');
    await openMenu(page, 'helpers');
    assert.equal(await page.getAttribute('[data-vis-nav=inset]', 'aria-label'), 'Perspective preview');
    const insetBefore = await page.getAttribute('[data-vis-nav=inset]', 'aria-pressed');
    await page.click('[data-vis-nav=inset]');
    await until(page, v => window.verbRoom.store.view.perspectivePreview === (v === 'false'), insetBefore);
    assert.notEqual(await page.getAttribute('[data-vis-nav=inset]', 'aria-pressed'), insetBefore);
    await page.close();
  }
});

test('R070-D4 browser: screenshots (closed, each group open, Objects · N hidden, labels off / on, narrow window)', { timeout: 180000 }, async t => {
  const { browser, url, shots } = await launch(t);
  const snap = async (page, name) => { if (shots) await page.screenshot({ path: join(shots, name) }); };
  for (const [tag, size] of [['wide', { width: 1360, height: 860 }], ['narrow', { width: 900, height: 600 }]]) {
    const { page, errors } = await openPage(browser, url, size);
    await richScene(page);
    await page.evaluate(() => { window.verbRoom.bridge.setSceneStateValue(0.75, 0.75); });
    await until(page, () => Math.abs(Number(document.querySelector('.viewport').dataset.stateX) - 0.75) < 0.02);
    await settle(page);
    await snap(page, `main-closed-${tag}.png`);
    for (const id of ['navigation', 'helpers', 'objects']) { await openMenu(page, id); await settle(page); await snap(page, `main-${id}-open-${tag}.png`); }
    await openMenu(page, 'objects');
    for (const key of ['paths', 'zones']) await page.click(`[data-vis-layer=${key}]`);
    await until(page, () => window.verbRoom.store.state.preferences.showZones === false);
    await settle(page);
    assert.equal(await page.locator('[data-vis-caption=objects]').textContent(), 'Objects · 2 hidden');
    await snap(page, `main-objects-hidden-${tag}.png`);
    await page.click('[data-vis-layer=stateLabels]');
    await until(page, () => window.verbRoom.store.state.preferences.showStateLabels === false);
    await page.click('[data-vis-layer=stateTint]');
    await until(page, () => window.verbRoom.store.state.preferences.showStateTint === false);
    await page.keyboard.press('Escape');
    await page.mouse.click(5, 5);
    await settle(page);
    await snap(page, `preview-state-labels-off-${tag}.png`);
    await page.evaluate(() => window.verbRoom.store.command({ op: 'preferences.set', patch: { showStateLabels: true, showStateTint: true } }));
    await until(page, () => window.verbRoom.store.state.preferences.showStateTint === true);
    await settle(page);
    await snap(page, `preview-state-labels-on-${tag}.png`);
    // Edit room
    await page.evaluate(() => window.verbRoom.store.setView({ page: 'edit', projection: 'plan', selection: [] }, false));
    await page.waitForSelector('.edit-layout');
    await settle(page);
    await snap(page, `edit-closed-${tag}.png`);
    await openMenu(page, 'helpers'); await settle(page); await snap(page, `edit-helpers-open-${tag}.png`);
    await openMenu(page, 'objects'); await settle(page); await snap(page, `edit-objects-open-${tag}.png`);
    assert.deepEqual(errors, []);
    await page.close();
  }
});
