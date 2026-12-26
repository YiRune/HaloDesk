import test from 'node:test';
import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness} from './component-settings-browser.mjs';

test('the real island manager has no retired tools entry or history subscription', {
  skip: process.env.LUME_UI_BROWSER_TESTS !== '1', timeout: 60000,
}, async () => {
  const output = process.env.LUME_TOOLS_ENTRY_BROWSER_OUTPUT ||
    fileURLToPath(new URL('../../../build-artifacts/island-tools-entry/', import.meta.url));
  const harness = await createBrowserHarness(output);
  try {
    const page = await harness.browser.newPage({viewport:{width:1536, height:1000}});
    await page.addInitScript(() => {
      const listeners = new Set();
      window.commands = [];
      window.chrome = {webview:{
        addEventListener: (_, listener) => listeners.add(listener),
        removeEventListener: (_, listener) => listeners.delete(listener),
        postMessage(command) {
          window.commands.push(command);
          if (command === 'v1|ready') queueMicrotask(() => {
            for (const listener of listeners) listener({data:{version:1, type:'navigate', page:'dynamicIsland'}});
          });
        },
      }};
    });
    await page.goto(harness.origin);
    await page.locator('[data-whats-new-close]').first().click();
    const manager = page.locator('[data-settings-scope="dynamicIsland"]');
    await manager.locator('[data-tab="notifications"]').click();
    await manager.locator('[data-tab="settings"]').click();
    assert.equal(await manager.locator('[data-tab="tools"],[data-island-tool-item]').count(), 0);
    assert.equal(await page.evaluate(() => window.commands.some(c => c?.scope === 'island-tools')), false);
  } finally {
    await harness.close();
  }
});
