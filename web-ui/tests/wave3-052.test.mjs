import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { existsSync } from 'node:fs';
import { serve } from '../scripts/serve.mjs';
import { pickOption } from './browser-helpers.mjs';

const require = createRequire(import.meta.url);
const candidates = [
  process.env.PLAYWRIGHT_MODULE,
  'playwright',
  'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package'
].filter(Boolean);
let playwright;
for (const c of candidates) { try { playwright = require(c); break; } catch {} }
if (!playwright) throw new Error('Playwright module not found for wave3-052.test.mjs');
const executablePath = process.env.CHROME_PATH || [
  'C:/Program Files/Google/Chrome/Application/chrome.exe',
  'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe'
].find(existsSync);

test('0.5.2 UI: Decca Tree, Spaced AB, Forest Clutter, A/B compare, Per-Stem IR export & responsive fit', async t => {
  const { server, url } = await serve();
  t.after(() => new Promise(r => server.close(r)));
  const browser = await playwright.chromium.launch({
    headless: true,
    ...(executablePath ? { executablePath } : {})
  });
  t.after(() => browser.close());

  const page = await browser.newPage({ viewport: { width: 1280, height: 800 }, reducedMotion: 'reduce' });
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  page.on('console', m => { if (m.type() === 'error') errors.push(m.text()); });

  const open = async (hash = 'output', w = 1280, h = 800) => {
    await page.setViewportSize({ width: w, height: h });
    await page.goto(`${url}/?dev=0#${hash}`);
    await page.reload();
    await page.waitForFunction(() => window.verbRoom?.store.ready && document.querySelector('canvas'));
  };

  const checkLayout = async label => {
    const okWidth = await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth);
    assert.equal(okWidth, true, `${label}: horizontal overflow`);
    const tiny = await page.evaluate(() => [...document.querySelectorAll('#app *')].filter(e => {
      if (!e.getClientRects().length) return false;
      const cs = getComputedStyle(e);
      return cs.visibility !== 'hidden' && parseFloat(cs.fontSize) < 11;
    }).map(e => ({ tag: e.tagName, cl: e.className, size: getComputedStyle(e).fontSize })));
    assert.deepEqual(tiny, [], `${label}: elements smaller than 11px`);
  };

  // 1. Check both 900x600 and 1280x800 header/layout fit & minimum type
  for (const [w, h] of [[900, 600], [1280, 800]]) {
    await open('output', w, h);
    await checkLayout(`main/settings ${w}x${h}`);
  }

  // 2. Decca Tree & Spaced AB controls + Radius visibility + showMic canvas draw
  await open('output', 1280, 800);
  await pickOption(page, 'Output layout', 'Decca Tree (LRC)');
  await page.waitForFunction(() => window.verbRoom.store.state.document.output.layout === 12);
  assert.equal(await page.getByRole('slider', { name: 'Radius', exact: true }).count(), 0);
  for (const label of ['L–R spacing', 'Center forward', 'Center trim']) {
    assert.equal(await page.getByRole('slider', { name: label, exact: true }).isVisible(), true, `${label} visible`);
  }
  const fillSlider = async (label, val) => {
    const field = page.getByRole('textbox', { name: `${label} value`, exact: true });
    await field.dblclick();
    await field.fill(String(val));
    await field.press('Enter');
  };
  await fillSlider('L–R spacing', '2.6');
  await page.waitForFunction(() => Math.abs((window.verbRoom.store.state.document.output.deccaSpacingM ?? 0) - 2.6) < 1e-6);
  await fillSlider('Center forward', '1.8');
  await page.waitForFunction(() => Math.abs((window.verbRoom.store.state.document.output.deccaCenterForwardM ?? 0) - 1.8) < 1e-6);
  await fillSlider('Center trim', '-6');
  await page.waitForFunction(() => Math.abs((window.verbRoom.store.state.document.output.deccaCenterTrimDb ?? 0) - (-6)) < 1e-6);

  // Toggle "Show microphone array to scale" to exercise Decca wireframe drawing in viewport.js
  await page.getByRole('switch', { name: 'Show microphone array to scale', exact: true }).click();
  await page.waitForFunction(() => window.verbRoom.store.view.showMic === true);

  // Spaced AB: Radius hidden on default mic, visible on Human ears
  await pickOption(page, 'Output layout', 'Stereo (Spaced AB)');
  await page.waitForFunction(() => window.verbRoom.store.state.document.output.layout === 13);
  assert.equal(await page.getByRole('slider', { name: 'Radius', exact: true }).count(), 0);
  await fillSlider('L–R spacing', '2.2');
  await page.waitForFunction(() => Math.abs((window.verbRoom.store.state.document.output.abSpacingM ?? 0) - 2.2) < 1e-6);
  await pickOption(page, 'Microphone pattern', 'Human ears');
  await page.waitForFunction(() => window.verbRoom.store.state.document.output.micPattern === 7);
  assert.equal(await page.getByRole('slider', { name: 'Radius', exact: true }).isVisible(), true);

  // 3. Edit room -> Scene -> Clutter: material Tree_bark, count 100, maxHeightM 25
  await page.getByRole('button', { name: 'Edit room ↗', exact: true }).click();
  await page.waitForFunction(() => window.verbRoom.store.view.page === 'edit');
  await page.getByRole('tab', { name: 'Scene', exact: true }).click();
  const clutterHead = page.locator('[data-acc-id="scene.clutter"]');
  if (await clutterHead.getAttribute('aria-expanded') !== 'true') await clutterHead.click();
  await pickOption(page, 'Clutter material', 'Tree bark');
  await page.waitForFunction(() => window.verbRoom.store.state.document.scene.clutter.material === 'Tree_bark');
  await fillSlider('Count', '100');
  await page.waitForFunction(() => window.verbRoom.store.state.document.scene.clutter.count === 100);
  await fillSlider('Max height', '25');
  await page.waitForFunction(() => Math.abs(window.verbRoom.store.state.document.scene.clutter.maxHeightM - 25) < 1e-6);
  await page.getByRole('button', { name: '✓ Done', exact: true }).click();
  await page.waitForFunction(() => window.verbRoom.store.view.page === 'main');

  // 4. Header A/B compare: switch A <-> B, preserve local Keep processing, copy B->A
  await open('output', 1280, 800);
  await pickOption(page, 'Output layout', 'Stereo (ORTF)');
  await page.waitForFunction(() => window.verbRoom.store.state.document.output.layout === 1);
  assert.equal(await page.locator('[data-ab-slot="A"]').getAttribute('aria-pressed'), 'true');
  await page.locator('[data-ab-slot="B"]').click();
  await page.waitForFunction(() => window.verbRoom.store.state.comparison?.active === 'B');
  await pickOption(page, 'Output layout', 'Mono');
  await page.waitForFunction(() => window.verbRoom.store.state.document.output.layout === 0);
  await page.getByRole('switch', { name: 'Keep processing during silence', exact: true }).click();
  await page.waitForFunction(() => window.verbRoom.store.state.document.editorFlags.keepProcessing === true);
  await page.locator('[data-ab-slot="A"]').click();
  await page.waitForFunction(() => window.verbRoom.store.state.comparison?.active === 'A'
    && window.verbRoom.store.state.document.output.layout === 1
    && window.verbRoom.store.state.document.editorFlags.keepProcessing === true);
  await page.locator('[data-ab-slot="B"]').click();
  await page.waitForFunction(() => window.verbRoom.store.state.comparison?.active === 'B'
    && window.verbRoom.store.state.document.output.layout === 0);
  await page.locator('[data-ab-copy="A"]').click();
  await page.waitForTimeout(80);
  assert.equal(await page.locator('[data-ab-slot="B"]').getAttribute('aria-pressed'), 'true');
  await page.locator('[data-ab-slot="A"]').click();
  await page.waitForFunction(() => window.verbRoom.store.state.comparison?.active === 'A'
    && window.verbRoom.store.state.document.output.layout === 0);

  // 5. Header Export IR split menu + preferences persistence + schema-validated ir.export payload
  await page.locator('.ir-export-menu > summary').click();
  await checkLayout('export ir menu open 1280x800');
  await pickOption(page, 'IR export mode', 'Per stem mix WAV (Out 1–4)');
  await page.waitForFunction(() => window.verbRoom.store.state.preferences?.irExportMode === 'stemMix');
  await pickOption(page, 'IR export stem', 'Out 2 only');
  await page.waitForFunction(() => window.verbRoom.store.state.preferences?.irExportStem === 1);
  await page.getByRole('button', { name: 'Close IR export options', exact: true }).click();
  await page.evaluate(() => { window.verbRoom.bridge.audit.length = 0; });
  await page.getByRole('button', { name: 'Export IR', exact: true }).click();
  await page.waitForFunction(() => window.verbRoom.bridge.audit.some(e => e.direction === 'out' && e.message?.payload?.op === 'ir.export'));
  const sentExport = await page.evaluate(() => window.verbRoom.bridge.audit.find(e => e.direction === 'out' && e.message?.payload?.op === 'ir.export')?.message?.payload);
  assert.deepEqual(sentExport, { op: 'ir.export', mode: 'stemMix', stem: 1 });

  assert.deepEqual(errors, [], `Unexpected console/page errors: ${errors.join('; ')}`);
});
