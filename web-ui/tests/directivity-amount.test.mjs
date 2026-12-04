import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { readFixture, validator } from './helpers.mjs';
import { serve } from '../scripts/serve.mjs';
import { createMockBridge } from '../src/bridge/mock.js';
import { createStore } from '../src/state/store.js';
import {
  computeModulationTelemetry, createDefaultRoute, evaluateModTargetValue, targetMeta
} from '../src/components/modulation-model.js';

const fixture = 'directivity-amount';

test('A6 profile targets use pp and keep external routing for unavailable profiles', async t => {
  const bridge = await createMockBridge({ read: readFixture, validator, fixture, delayMs: 0 });
  const store = createStore(bridge);
  t.after(() => { store.dispose(); bridge.dispose(); });
  await store.start();
  const [route] = store.state.document.modulation.routes;
  assert.deepEqual(createDefaultRoute(32, route.target).curve.outputRange, [0, 0]);
  assert.equal(targetMeta(route.target).unit, 'pp');
  const curve = { ...route.curve, inputRange: [0, 1], outputRange: [0, -80], clamp: false };
  assert.equal(evaluateModTargetValue(curve, 2, route.target), -100);
  assert.equal(evaluateModTargetValue(curve, -1, route.target), 0);
  assert.ok(validator.errors({ ...route, targetObject: -1 }, 'command', 'ModRouteInput').length);
  assert.ok(validator.errors({ ...route, curve: { ...curve, outputRange: [0, 10] } }, 'command', 'ModRouteInput').length);
  assert.deepEqual(computeModulationTelemetry(store.state).routes.map(r => [r.active, r.value, r.audioTargetAvailable]),
    [[true, -50, undefined], [true, -50, false]]);
  const missing = structuredClone(store.state);
  missing.document.sources[0].directivityWarning = 'Profile unavailable';
  assert.equal(computeModulationTelemetry(missing).routes[0].audioTargetAvailable, false);
  assert.equal((await store.command({ op: 'source.setDirectivity', index: 0, instrument: 'none' })).kind, 'ack');
  assert.equal(computeModulationTelemetry(store.state).routes[0].audioTargetAvailable, false);
  assert.equal((await store.command({ op: 'history.undo' })).kind, 'ack');
  assert.equal(computeModulationTelemetry(store.state).routes[0].audioTargetAvailable, undefined);
});

test('A6 docked and floating editors show pp, the profile hint and unavailable status', { timeout: 60000 }, async () => {
  const require = createRequire(import.meta.url);
  const pw = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve({ port: 0 });
  let browser;
  try {
    browser = await pw.chromium.launch({
      headless: true, executablePath: process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe'
    });
    const page = await browser.newPage({ viewport: { width: 1280, height: 760 }, reducedMotion: 'reduce' });
    page.setDefaultTimeout(8000);
    await page.goto(`${url}/?fixture=${fixture}&dev=0`);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);
    await page.getByRole('tab', { name: 'Modulation' }).click();
    await page.evaluate(() => window.verbRoom.store.setView({ modFilter: 'all', modRoute: 1 }));
    const tab = page.locator('.bottom-modulation');
    await tab.locator('[data-route-index="1"]').getByText(/-50(\.0)? pp/).waitFor();
    await page.locator('.viewport-toolbar [data-focus-key="viewport-mod-toggle"]').click();
    const panel = page.locator('.mod-editor-panel');
    await panel.getByText('Audio target unavailable', { exact: true }).waitFor();
    const target = panel.getByRole('combobox', { name: 'Modulation target' });
    assert.match(await target.getAttribute('title'), /0% omni, 100% original profile Amount.*tail and Portal feed/i);
    await panel.getByRole('combobox', { name: 'Target object' }).click();
    assert.ok(!(await page.getByRole('option').allTextContents()).includes('Listener'));
    await page.keyboard.press('Escape');
    await target.click();
    await page.getByRole('option', { name: 'Out bus level Δ', exact: true }).click();
    await page.waitForFunction(() => window.verbRoom.store.state.document.modulation.routes[1].target === 'outBusLevel');
    await panel.getByRole('combobox', { name: 'Modulation target' }).click();
    await page.getByRole('option', { name: 'Directivity amount', exact: true }).click();
    await page.waitForFunction(() => window.verbRoom.store.state.document.modulation.routes[1].target === 'directivityAmount');
    const route = () => page.evaluate(() => window.verbRoom.store.state.document.modulation.routes[1]);
    assert.deepEqual((await route()).curve.outputRange, [0, 0]);
    assert.equal((await route()).targetObject, 0);
    await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
    assert.equal((await route()).target, 'outBusLevel');
  } finally {
    await browser?.close();
    server.close();
  }
});
