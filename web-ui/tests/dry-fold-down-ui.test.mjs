import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { serve } from '../scripts/serve.mjs';

const require = createRequire(import.meta.url);

test('Dry segments send the existing parameter gesture and output command, mirror between tabs and follow automation', async t => {
  const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve();
  t.after(() => server.close());
  const browser = await chromium.launch({
    headless: true,
    executablePath: process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe'
  });
  t.after(() => browser.close());

  for (const width of [900, 1160]) {
    const page = await browser.newPage({ viewport: { width, height: width === 900 ? 600 : 760 }, reducedMotion: 'reduce' });
    try {
      await page.goto(url + '/?dev=0&fixture=default-physical#sources');
      await page.waitForFunction(() => window.verbRoom?.store.ready);
      const dry = page.getByRole('group', { name: 'Dry', exact: true });
      const segment = name => dry.getByRole('button', { name, exact: true });
      await segment('Positioned').waitFor();
      assert.equal(await segment('Positioned').getAttribute('aria-pressed'), 'true');
      await page.evaluate(() => {
        const { bridge, store } = window.verbRoom;
        window.dryCalls = [];
        const command = store.command.bind(store);
        store.command = payload => {
          if (payload.op === 'output.set') window.dryCalls.push(payload);
          return command(payload);
        };
        for (const method of ['begin', 'change', 'end']) {
          const original = bridge.parameters[method].bind(bridge.parameters);
          bridge.parameters[method] = (id, ...args) => {
            if (id === 'spatialDry') window.dryCalls.push([method, id, ...args]);
            return original(id, ...args);
          };
        }
      });
      const expectDry = (spatialDry, dryFoldDown) => page.waitForFunction(({ spatialDry, dryFoldDown }) => {
        const { state } = window.verbRoom.store;
        return state.parameters.values.spatialDry === spatialDry && state.document.output.dryFoldDown === dryFoldDown;
      }, { spatialDry, dryFoldDown });
      await segment('Pass-through').click();
      await expectDry(0, false);
      assert.deepEqual(await page.evaluate(() => window.dryCalls), [
        { op: 'output.set', dryFoldDown: false },
        ['begin', 'spatialDry'], ['change', 'spatialDry', 0], ['end', 'spatialDry']
      ]);
      await page.getByRole('tab', { name: 'Mix', exact: true }).click();
      assert.equal(await segment('Pass-through').getAttribute('aria-pressed'), 'true');
      assert.equal(await dry.locator('xpath=ancestor::*[contains(@class,"mix-output")]').count(), 1);
      assert.equal(await segment('Positioned').getAttribute('aria-description'), 'Direct sound follows source and listener positions.');
      assert.equal(await dry.evaluate(el => {
        const { right, bottom } = el.getBoundingClientRect();
        return right <= innerWidth && bottom <= innerHeight;
      }), true);
      const outputLayout = await page.evaluate(() => {
        const body = document.querySelector('.mix-output .mix-block-body').getBoundingClientRect();
        const dryRect = document.querySelector('.mix-output .mixer-segments').getBoundingClientRect();
        const dry = document.querySelector('.mix-output .dry-routing').getBoundingClientRect();
        const knobs = document.querySelector('.mix-output .mix-output-knobs').getBoundingClientRect();
        const warning = document.querySelector('.mix-output .mix-dry-warning:not([hidden])')?.getBoundingClientRect();
        return {
          gapAbove: dry.top - knobs.bottom,
          gapBelow: warning ? warning.top - dry.bottom : null,
          centerOffset: (dryRect.left + dryRect.right - body.left - body.right) / 2,
          fits: dryRect.left >= body.left && dryRect.right <= body.right && (warning ?? dry).bottom <= body.bottom
        };
      });
      assert.ok(outputLayout.gapAbove >= 8, `Output knobs should clear Dry at ${width}px: ${JSON.stringify(outputLayout)}`);
      assert.ok(outputLayout.gapBelow === null || Math.abs(outputLayout.gapAbove - outputLayout.gapBelow) <= 1, 'Output rows should have equal gaps');
      assert.ok(Math.abs(outputLayout.centerOffset) <= 1, 'Dry should be centered in Output');
      assert.ok(outputLayout.fits, `Output rows should fit their column at ${width}px`);

      await segment('Fold down').click();
      await expectDry(0, true);
      assert.deepEqual(await page.evaluate(() => window.dryCalls.slice(4)), [{ op: 'output.set', dryFoldDown: true }]);
      const command = op => page.evaluate(op => window.verbRoom.store.command({ op }), op);
      await command('history.undo');
      await expectDry(0, false);
      assert.equal(await segment('Pass-through').getAttribute('aria-pressed'), 'true');
      await command('history.redo');
      await expectDry(0, true);
      assert.equal(await segment('Fold down').getAttribute('aria-pressed'), 'true');

      await segment('Positioned').click();
      await expectDry(1, true);
      assert.deepEqual(await page.evaluate(() => window.dryCalls.slice(5)), [
        ['begin', 'spatialDry'], ['change', 'spatialDry', 1], ['end', 'spatialDry']
      ]);
      await page.getByRole('tab', { name: 'Sources', exact: true }).click();
      assert.equal(await segment('Positioned').getAttribute('aria-pressed'), 'true');
      await page.evaluate(() => window.verbRoom.bridge.automate('spatialDry', 0));
      assert.equal(await segment('Fold down').getAttribute('aria-pressed'), 'true');
      assert.equal(await page.evaluate(() => window.dryCalls.length), 8, 'automation does not echo a UI gesture');
    } finally {
      await page.close();
    }
  }
});
