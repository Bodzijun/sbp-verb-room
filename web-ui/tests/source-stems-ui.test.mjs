import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { mkdir } from 'node:fs/promises';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { serve } from '../scripts/serve.mjs';

const require = createRequire(import.meta.url);
const shots = process.env.VERB_BROWSER_SHOTS_DIR || fileURLToPath(new URL('../../out/ST9/shots/', import.meta.url));

test('Sources mixer routing, peak telemetry, layout persistence and 32 strips in a narrow dock', async t => {
  const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve();
  t.after(() => server.close());
  const browser = await chromium.launch({
    headless: true,
    executablePath: process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe'
  });
  t.after(() => browser.close());
  await mkdir(shots, { recursive: true });

  for (const [width, height] of [[900, 600], [1160, 760], [1280, 800]]) {
    const page = await browser.newPage({ viewport: { width, height }, reducedMotion: 'reduce' });
    try {
      const errors = [];
      page.on('pageerror', error => errors.push(error.message));
      for (const fixtureName of ['small-room', 'large-hall']) {
        await page.route(`**/fixtures/snapshot.${fixtureName}.json`, async route => {
          const response = await route.fetch();
          const fixture = await response.json();
          const state = fixture.messages.find(msg => msg.kind === 'snapshot').payload;
          const { host, document } = state;
          host.stemBuses = [true, true, true, false];
          host.inputBuses = Array.from({ length: 32 }, (_, i) => i !== 1 && i < (fixtureName === 'small-room' ? 6 : 32));
          host.inputBusWidth = 2;
          host.inputChannels = (host.inputBuses.lastIndexOf(true) + 1) * host.inputBusWidth;
          host.outputChannels = 2;
          if (fixtureName === 'small-room') {
            document.sources = ['Violins I', 'Violins II', 'Brass', 'Timpani'].map((name, i) => ({
              ...document.sources[0], name, firstIn: i === 0 ? 11 : i * 2, format: i === 0 ? 0 : 1, channels: i === 0 ? 1 : 2, stem: i
            }));
          } else {
            document.sources = Array.from({ length: 32 }, (_, i) => ({
              ...document.sources[0], name: `Source ${i + 1}`, firstIn: i * 2, format: 1, channels: 2, stem: i % 4
            }));
          }
          await route.fulfill({ response, json: fixture });
        });
      }
      await page.goto(url + '/?dev=0&fixture=small-room#sources');
      await page.waitForSelector('.sources-rows');
      const panel = page.getByRole('tabpanel', { name: 'Sources', exact: true });
      const out = index => panel.getByRole('combobox', { name: `Source ${index} Out`, exact: true });
      const layout = panel.getByRole('group', { name: 'Source mixer layout', exact: true });
      const meters = panel.getByRole('group', { name: 'Output bus meters', exact: true });
      const waitPreference = layout => page.waitForFunction(value =>
        window.verbRoom.store.state.preferences?.sourcesLayout === value, layout);
      const monoRow = panel.locator('.mix-list .mix-row').first();
      const monoInput = monoRow.getByRole('textbox', { name: 'Source 1 first input', exact: true });
      assert.equal(await monoInput.inputValue(), '12');
      assert.equal(await monoRow.getByText('Mono', { exact: true }).count(), 1);
      const inputSize = await monoInput.evaluate(el => ({ width: el.clientWidth, needed: el.scrollWidth }));
      assert.ok(inputSize.width >= 28 && inputSize.needed <= inputSize.width, `${width}×${height}: ${JSON.stringify(inputSize)}`);
      const rowSizes = await panel.locator('.mix-row').evaluateAll(rows =>
        rows.map(row => ({ width: row.clientWidth, needed: row.scrollWidth })));
      assert.ok(rowSizes.every(row => row.needed <= row.width), `Rows overflow at ${width}×${height}: ${JSON.stringify(rowSizes)}`);

      if (width === 1280) {
        await page.locator('summary').filter({ hasText: 'Theme' }).click();
        const sourceColours = page.getByRole('switch', { name: 'Source colours instead of theme role', exact: true });
        const waitSourceColours = value => page.waitForFunction(expected =>
          window.verbRoom.store.state.preferences.sourceColours === expected, value);
        await sourceColours.click();
        await waitSourceColours(true);
        await page.getByRole('button', { name: 'Reset theme', exact: true }).click();
        await waitSourceColours(false);
        assert.equal(await sourceColours.getAttribute('aria-checked'), 'false');
        await page.getByRole('button', { name: 'Close theme', exact: true }).click();
      }

      await page.getByRole('button', { name: 'Select source 2', exact: true }).click();
      assert.equal(await out(1).textContent(), 'OUT 1');
      assert.equal(await out(4).textContent(), 'OUT 4 · off → OUT 1');
      assert.match(await out(4).getAttribute('class'), /warning/);
      assert.match(await out(4).getAttribute('title'), /OUT 4 is disabled in the host.*Pin Connector.*plays through OUT 1/);
      assert.doesNotMatch(await out(1).getAttribute('title'), /is disabled in the host/);
      assert.match(await meters.locator('.stem-off .stem-status').getAttribute('title'), /Pin Connector.*play through OUT 1/);
      assert.equal(await meters.locator('.stem-off').evaluate(el => getComputedStyle(el).outlineStyle), 'dashed');
      const disabledInput = panel.locator('.source-input-label.warning').first();
      assert.match(await disabledInput.getAttribute('title'), /In 3–4 \(Sources 2\).*source is silent/);
      const firstInput = panel.getByRole('textbox', { name: 'Source 2 first input', exact: true });
      await firstInput.dblclick();
      await firstInput.fill('2');
      await firstInput.press('Enter');
      await page.waitForFunction(() => document.querySelector('.source-input-label.warning')?.title.includes('In 2–3 (Sources / Sources 2)'));
      assert.match(await disabledInput.getAttribute('title'), /those channels are silent/);
      await firstInput.dblclick();
      await firstInput.fill('3');
      await firstInput.press('Enter');
      await page.waitForFunction(() => document.querySelector('.source-input-label.warning')?.title.includes('In 3–4 (Sources 2)'));

      await page.evaluate(() => {
        const { store } = window.verbRoom, command = store.command.bind(store);
        store.command = (payload, ...args) => {
          if (payload.op === 'source.setConfig') window.lastSourceConfig = payload;
          return command(payload, ...args);
        };
      });
      await out(1).focus();
      await out(1).press('Enter');
      await out(1).press('End');
      await out(1).press('Enter');
      await page.waitForFunction(() => window.verbRoom.store.state.document.sources[0].stem === 3);
      assert.deepEqual(await page.evaluate(() => window.lastSourceConfig), { op: 'source.setConfig', index: 0, stem: 3 });
      assert.equal(await out(1).textContent(), 'OUT 4 · off → OUT 1');
      assert.equal(await out(1).evaluate(el => el === document.activeElement), true, 'keyboard focus survives routing snapshot');
      await out(1).click();
      await page.getByRole('option', { name: 'OUT 1', exact: true }).click();
      await page.waitForFunction(() => window.verbRoom.store.state.document.sources[0].stem === 0);

      assert.equal(await meters.getByText('off in host', { exact: true }).count(), 1);
      assert.equal(await meters.getByText('on · 2 ch', { exact: true }).count(), 3);
      await page.waitForFunction(() => window.verbRoom.store.telemetry['meters.output']?.stemPeaks[2] > 0);
      assert.equal(await meters.locator('.stem-meter-channel').count(), 4);
      assert.equal(await out(4).evaluate(el => {
        const row = el.closest('.mix-row').getBoundingClientRect();
        const rect = el.getBoundingClientRect(), text = el.querySelector('.dd-text');
        return rect.left >= row.left && rect.right <= row.right && rect.right <= innerWidth && text.scrollWidth <= text.clientWidth;
      }), true, `Out control overflows at ${width} px`);
      const toolbar = await panel.locator('.source-actions').evaluate(el =>
        [...el.querySelectorAll('button')].map(button => {
          const { top, height } = button.getBoundingClientRect();
          return { name: button.textContent, top: Math.round(top), height };
        }));
      assert.ok(new Set(toolbar.map(button => button.top)).size <= 2, JSON.stringify(toolbar));
      const layoutSwitchCheck = await panel.evaluate(() => {
        const actions = document.querySelector('.source-actions');
        const addBtn = actions.querySelector('[data-focus-key="source-add"]');
        const switcher = actions.querySelector('.source-layout-switch');
        const rowsBtn = switcher.querySelector('[data-focus-key="sources-layout-rows"]');
        const budget = actions.querySelector('.source-budget');
        const dryActive = actions.querySelector('.dry-routing button[aria-pressed="true"]');
        const perspActive = document.querySelector('.persp-buttons button.active');
        return {
          rowsActive: rowsBtn.classList.contains('active'),
          dryHasActive: dryActive.classList.contains('active'),
          rowsBg: getComputedStyle(rowsBtn).backgroundColor,
          perspBg: getComputedStyle(perspActive).backgroundColor,
          dryBg: getComputedStyle(dryActive).backgroundColor,
          actionsRight: actions.getBoundingClientRect().right,
          addTop: addBtn.getBoundingClientRect().top,
          layoutRect: switcher.getBoundingClientRect().toJSON(),
          budgetRect: budget.getBoundingClientRect().toJSON()
        };
      });
      assert.equal(layoutSwitchCheck.rowsActive, true, `Rows should have .active at ${width}px`);
      assert.equal(layoutSwitchCheck.dryHasActive, false, `Dry active segment should not have .active at ${width}px`);
      assert.equal(layoutSwitchCheck.rowsBg, layoutSwitchCheck.perspBg, `Rows active fill should match viewport view button at ${width}px`);
      assert.notEqual(layoutSwitchCheck.rowsBg, layoutSwitchCheck.dryBg, `Rows active fill should differ from Dry control at ${width}px`);
      assert.ok(Math.abs(layoutSwitchCheck.layoutRect.top - layoutSwitchCheck.addTop) <= 1, `Rows/Strips should sit on top toolbar row at ${width}px: ${JSON.stringify(layoutSwitchCheck)}`);
      assert.ok(Math.abs(layoutSwitchCheck.actionsRight - layoutSwitchCheck.layoutRect.right) <= 2, `Rows/Strips should align flush right at ${width}px: ${JSON.stringify(layoutSwitchCheck)}`);
      assert.ok(layoutSwitchCheck.layoutRect.bottom <= layoutSwitchCheck.budgetRect.top + 1 && Math.abs(layoutSwitchCheck.layoutRect.right - layoutSwitchCheck.budgetRect.right) <= 2, `Rows/Strips should sit above budget at ${width}px: ${JSON.stringify(layoutSwitchCheck)}`);
      assert.equal(await panel.locator('.mix-head .mixer-scale [data-db="0"].unity').count(), 1);
      const assertStackedRows = async label => {
        const layout = await panel.evaluate(() => {
          const row = document.querySelector('.mix-list .mix-row');
          const scale = document.querySelector('.mix-head .mixer-scale.horizontal').getBoundingClientRect();
          const track = row.querySelector('.strip-gain .track').getBoundingClientRect();
          const readout = row.querySelector('.strip-gain .readout').getBoundingClientRect();
          const meterTracks = row.querySelector('.mixer-meter-tracks').getBoundingClientRect();
          const footer = row.querySelector('.mixer-meter-footer').getBoundingClientRect();
          return {
            scale: { left: scale.left, width: scale.width },
            track: { left: track.left, right: track.right, bottom: track.bottom, width: track.width },
            readout: { left: readout.left, bottom: readout.bottom },
            meterTracks: { left: meterTracks.left, right: meterTracks.right, top: meterTracks.top, width: meterTracks.width },
            footer: { left: footer.left, top: footer.top },
            rowScrollWidth: row.scrollWidth,
            rowClientWidth: row.clientWidth
          };
        });
        assert.ok(Math.abs(layout.track.left - layout.meterTracks.left) <= 1 && Math.abs(layout.track.width - layout.meterTracks.width) <= 1, `${label}: Gain & Peak bars share horizontal span: ${JSON.stringify(layout)}`);
        assert.ok(Math.abs(layout.scale.left - layout.track.left) <= 1 && Math.abs(layout.scale.width - layout.track.width) <= 1, `${label}: scale aligns with Gain track: ${JSON.stringify(layout)}`);
        assert.ok(layout.meterTracks.top >= layout.track.bottom - 1, `${label}: Peak meter sits below Gain track: ${JSON.stringify(layout)}`);
        assert.ok(layout.readout.left >= layout.track.right, `${label}: Gain readout sits to the right of track: ${JSON.stringify(layout)}`);
        assert.ok(layout.footer.left >= layout.meterTracks.right && layout.footer.top >= layout.readout.bottom - 1, `${label}: Peak footer sits right of meter & below Gain readout: ${JSON.stringify(layout)}`);
        assert.ok(layout.rowScrollWidth <= layout.rowClientWidth + 1, `${label}: no row horizontal overflow: ${JSON.stringify(layout)}`);
      };
      await assertStackedRows(`narrow ${width}px`);
      assert.equal(await panel.locator('.mixer-meter.horizontal .mixer-peak').count(), 8);
      assert.match(await panel.getByRole('button', { name: 'Source 1 mute', exact: true }).getAttribute('aria-description'), /host unchanged/);
      assert.equal(await panel.locator('.sources-output-hint').count(), 0);
      const before = await page.evaluate(() => window.verbRoom.store.state.history?.undoDepth);
      await panel.getByRole('button', { name: 'Select source 1', exact: true }).click({ modifiers: ['Control'] });
      await out(1).click();
      await page.getByRole('option', { name: 'OUT 3', exact: true }).click();
      await page.waitForFunction(() => window.verbRoom.store.state.document.sources.slice(0, 2).every(source => source.stem === 2));
      await page.evaluate(() => window.verbRoom.store.command({ op: 'history.undo' }));
      await page.waitForFunction(() => window.verbRoom.store.state.document.sources.slice(0, 2).every((source, i) => source.stem === i));
      if (before !== undefined) assert.equal(await page.evaluate(() => window.verbRoom.store.state.history.undoDepth), before);
      await panel.getByRole('button', { name: 'Source 1 solo', exact: true }).click();
      await page.waitForFunction(() => document.querySelectorAll('.mix-row.source-gated').length === 3);
      await panel.getByRole('button', { name: 'Source 1 solo', exact: true }).click();
      await page.waitForFunction(() => !document.querySelector('.mix-row.source-gated'));
      await page.evaluate(() => window.verbRoom.store.command({ op: 'preferences.set', patch: { mainSplit: 0.68 } }));
      await page.setViewportSize({ width, height: 900 });
      await assertStackedRows(`wide ${width}px`);
      await page.screenshot({ path: join(shots, `rows-${width}.png`) });

      await layout.getByRole('button', { name: 'Strips', exact: true }).click();
      await waitPreference('strips');
      await page.waitForSelector('.sources-strips');
      assert.equal(await layout.getByRole('button', { name: 'Strips', exact: true }).evaluate(el => el.classList.contains('active')), true);
      assert.equal(await layout.getByRole('button', { name: 'Rows', exact: true }).evaluate(el => el.classList.contains('active')), false);
      const strips = panel.locator('.source-strip');
      assert.equal(await strips.count(), 4);
      assert.equal(await out(4).textContent(), 'OUT 4 · off → OUT 1');
      const outLabel = await out(4).locator('.dd-text').evaluate(label => ({
        width: label.clientWidth, needed: label.scrollWidth, font: getComputedStyle(label).fontSize
      }));
      assert.ok(outLabel.needed <= outLabel.width, JSON.stringify(outLabel));
      assert.match(await disabledInput.getAttribute('title'), /Sources 2.*source is silent/);
      assert.equal(await strips.nth(0).locator('.hmeter').count(), 1);
      assert.equal(await strips.nth(1).locator('.hmeter').count(), 2);
      assert.equal(await strips.nth(2).locator('.hmeter').count(), 2);
      const gain = strips.first().getByRole('slider', { name: 'Gain' });
      const meterHeight = await strips.first().locator('.hmeter').evaluate(el => el.getBoundingClientRect().height);
      assert.ok(Math.abs(meterHeight - (await gain.boundingBox()).height) <= 2);
      assert.equal(await strips.first().locator('.mixer-scale [data-db]').count(), 11);
      assert.equal(await gain.getAttribute('aria-orientation'), 'vertical');
      await gain.press('Home');
      await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1g === -60);
      await gain.press('End');
      await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1g === 12);
      await gain.dblclick();
      await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1g === 0);
      const slider = await gain.boundingBox();
      await page.mouse.move(slider.x + slider.width / 2, slider.y + 8);
      await page.keyboard.down('Shift');
      await page.mouse.down();
      await page.mouse.move(slider.x + slider.width / 2, slider.y + 28, { steps: 5 });
      await page.mouse.up();
      await page.keyboard.up('Shift');
      const fineGain = await page.evaluate(() => window.verbRoom.store.state.parameters.values.s1g);
      assert.ok(fineGain < 0 && fineGain > -4, `fine drag changed gain to ${fineGain}`);
      await strips.first().getByRole('textbox', { name: 'Gain value' }).dblclick();
      await strips.first().getByRole('textbox', { name: 'Gain value' }).fill('0');
      await strips.first().getByRole('textbox', { name: 'Gain value' }).press('Enter');
      await page.waitForFunction(() => window.verbRoom.store.state.parameters.values.s1g === 0);
      await page.getByRole('button', { name: 'Select source 2', exact: true }).click({ modifiers: ['Shift'] });
      assert.equal(await strips.and(page.locator('.selected')).count(), 2);
      await page.getByRole('button', { name: 'Select source 1', exact: true }).click();
      await page.screenshot({ path: join(shots, `strips-${width}.png`) });
      await page.getByRole('tab', { name: 'Mix', exact: true }).click();
      assert.equal(await page.locator('.mix-output .dry-routing').count(), 1);
      await page.evaluate(() => window.verbRoom.store.setView({ inspectorSplit: 0.49 }));
      const outputLayout = await page.evaluate(() => {
        const body = document.querySelector('.mix-output .mix-block-body').getBoundingClientRect();
        const dryRect = document.querySelector('.mix-output .dry-routing').getBoundingClientRect();
        const knobs = document.querySelector('.mix-output .mix-output-knobs').getBoundingClientRect();
        return {
          gapAbove: knobs.top - dryRect.bottom,
          gapBelow: body.bottom - knobs.bottom,
          knobsBottom: knobs.bottom,
          bodyBottom: body.bottom
        };
      });
      assert.ok(outputLayout.gapAbove >= 24, `Output knobs should have breathing room at ${width}px: ${JSON.stringify(outputLayout)}`);
      assert.ok(Math.abs(outputLayout.gapAbove - outputLayout.gapBelow) <= 2, `Output knobs should center vertically at ${width}px: ${JSON.stringify(outputLayout)}`);
      assert.ok(outputLayout.knobsBottom <= outputLayout.bodyBottom + 1, `Output knobs should fit at ${width}px: ${JSON.stringify(outputLayout)}`);
      await page.screenshot({ path: join(shots, `mix-${width}.png`) });
      await page.getByRole('tab', { name: 'Sources', exact: true }).click();

      await page.setViewportSize({ width, height });
      await page.reload();
      await page.waitForFunction(() => window.verbRoom?.store.ready);
      await page.waitForSelector('.sources-strips');
      assert.equal(await layout.getByRole('button', { name: 'Strips', exact: true }).getAttribute('aria-pressed'), 'true');
      assert.equal(await page.evaluate(() => 'sourcesLayout' in window.verbRoom.store.state.document), false);
      if (width === 900) {
        await page.evaluate(() => window.verbRoom.store.fixture('large-hall'));
        await page.waitForFunction(() => document.querySelectorAll('.source-strip').length === 32);
        const rail = panel.getByRole('group', { name: 'Source channel strips' });
        await rail.press('Shift'); // An input event cancels deferred scroll restoration.
        const before = await meters.boundingBox();
        await rail.evaluate(el => { el.scrollLeft = el.scrollWidth; });
        const scrolled = await rail.evaluate(el => el.scrollLeft);
        assert.ok(scrolled > 2000);
        assert.equal((await meters.boundingBox()).x, before.x, 'buses stay fixed while sources scroll horizontally');
        const lastOut = out(32);
        await lastOut.click();
        await page.getByRole('option', { name: 'OUT 2', exact: true }).click();
        await page.waitForFunction(() => window.verbRoom.store.state.document.sources[31].stem === 1);
        assert.ok(await rail.evaluate(el => el.scrollLeft) > 2000, 'last strip stays visible after applying routing');
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth), width);
      }
      await layout.getByRole('button', { name: 'Rows', exact: true }).click();
      await waitPreference('rows');
      await page.waitForSelector('.sources-rows');
      assert.deepEqual(errors, []);
    } finally {
      await page.close();
    }
  }
});

test('Stem meters initialize from snapshot and update only the active buses from telemetry', async t => {
  const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve();
  t.after(() => server.close());
  const browser = await chromium.launch({
    headless: true,
    executablePath: process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe'
  });
  t.after(() => browser.close());
  const page = await browser.newPage();
  await page.goto(url + '/?dev=0');
  const values = await page.evaluate(async () => {
    const { stemMeters } = await import('/src/components/meters.js');
    let callback;
    const store = {
      state: { host: { stemBuses: [true, false, true, false], outputChannels: 2 }, stemPeaks: [0.5, 1, 0.25, 1] },
      telemetry: {}, subscribe: fn => { callback = fn; return () => {}; }
    };
    const node = stemMeters(store);
    const read = () => [...node.querySelectorAll('.mixer-peak')].map(peak => peak.textContent);
    const snapshot = read();
    const clip = node.querySelector('.mixer-clip');
    store.telemetry['meters.output'] = { stemPeaks: [1, 0, 0, 1], stemChannelPeaks: [[0.25, 1], [0, 0], [0, 0], [0, 0]] };
    callback({ reason: 'meters.output' });
    const live = read(), clipped = clip.getAttribute('aria-pressed');
    const lr = [...node.querySelectorAll('.stem-meter-channel:first-child .hmeter i')].map(el => parseFloat(el.style.left));
    clip.click();
    callback({ reason: 'meters.output' }); // repainting the same frame must not relatch clip
    return { snapshot, live, clipped, lr, reset: read()[0], resetClip: clip.getAttribute('aria-pressed') };
  });
  assert.deepEqual(values.snapshot, ['−6.0', '—', '−12.0', '—']);
  assert.deepEqual(values.live, ['0.0', '—', '−12.0', '—']);
  assert.equal(values.clipped, 'true');
  assert.ok(values.lr[0] < values.lr[1] && Math.abs(values.lr[1] - 83.333) < 0.01);
  assert.equal(values.reset, '−∞');
  assert.equal(values.resetClip, 'false');
});
