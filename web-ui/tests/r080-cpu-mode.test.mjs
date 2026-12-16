import test from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { serve } from '../scripts/serve.mjs';

const require = createRequire(import.meta.url);
const EXPECTED_HINT = 'Eco lowers CPU use by dropping the weakest early reflections (Eco 1: ≈15–20 % less CPU, Eco 2: slightly more); sound change is very small. Use on slower computers.';

test('R080-C2 CPU Mode dropdown in Settings changes editorFlags.ecoMode, preserves across presets/AB, and validates contract', async () => {
  const pw = require(process.env.PLAYWRIGHT_MODULE || 'C:/Users/User/AppData/Local/ms-playwright-go/1.57.0/package');
  const { server, url } = await serve({ port: 0 });
  const browser = await pw.chromium.launch({ headless: true, executablePath: 'C:/Program Files/Google/Chrome/Application/chrome.exe' });
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    await page.goto(`${url}#output`);
    await page.waitForFunction(() => window.verbRoom?.store?.ready);

    const text = await page.evaluate(() => document.body.innerText);
    assert.match(text, /CPU Mode/);
    assert.ok(!/weakest early reflections/.test(text), 'long hint should stay in tooltip, not inline page text');

    const combo = page.locator('#cpu-mode');
    assert.equal(await combo.count(), 1, 'CPU Mode combobox rendered in Settings');
    const title = await combo.getAttribute('title');
    assert.equal(title, EXPECTED_HINT);
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.editorFlags.ecoMode), 'full');

    await combo.click();
    await page.getByRole('option', { name: 'Eco 1' }).click();
    await page.waitForFunction(() => window.verbRoom.store.state.document.editorFlags.ecoMode === 'eco1', null, { timeout: 3000 });
    assert.equal(await combo.innerText(), 'Eco 1');

    // Loading a preset keeps local CPU Mode.
    const preset = await page.evaluate(() => window.verbRoom.store.command({ op: 'preset.load', source: 'builtin', id: '2' }));
    assert.equal(preset.kind, 'ack');
    await page.waitForFunction(() => window.verbRoom.store.ready && window.verbRoom.store.state.document.editorFlags.ecoMode === 'eco1', null, { timeout: 3000 });

    // Capture slot A with Eco 1, then recall it after selecting Eco 2 in B.
    const activate = slot => page.evaluate(slot => window.verbRoom.store.command({ op: 'comparison.activate', slot }), slot);
    assert.equal((await activate('B')).kind, 'ack');
    await page.waitForFunction(() => window.verbRoom.store.state.comparison?.active === 'B');
    await combo.click();
    await page.getByRole('option', { name: 'Eco 2' }).click();
    await page.waitForFunction(() => window.verbRoom.store.state.document.editorFlags.ecoMode === 'eco2', null, { timeout: 3000 });
    assert.equal((await activate('A')).kind, 'ack');
    await page.waitForFunction(() => window.verbRoom.store.state.comparison?.active === 'A', null, { timeout: 3000 });
    assert.equal(await page.evaluate(() => window.verbRoom.store.state.document.editorFlags.ecoMode), 'eco2');

    // Schema & bridge validation accepts direct editor.setFlags and rejects invalid ecoMode.
    const directRes = await page.evaluate(async () => {
      const { bridge, store } = window.verbRoom;
      const rev = store.state.revision;
      const ok = await bridge.send({ schemaVersion: 1, sessionId: 'test', kind: 'command', requestId: 'r080-ok', baseRevision: rev, payload: { op: 'editor.setFlags', flags: { ecoMode: 'full' } } });
      const invalid = { schemaVersion: 1, sessionId: 'test', kind: 'command', requestId: 'r080-bad', baseRevision: ok.payload.revision, payload: { op: 'editor.setFlags', flags: { ecoMode: 'eco99' } } };
      const rejected = await bridge.send(invalid).then(() => false, error => /Contract validation/.test(error.message));
      return { okKind: ok.kind, mode: store.state.document.editorFlags.ecoMode, rejected };
    });
    assert.equal(directRes.okKind, 'ack');
    assert.equal(directRes.mode, 'full');
    assert.equal(directRes.rejected, true);
  } finally {
    await browser.close();
    server.close();
  }
});
