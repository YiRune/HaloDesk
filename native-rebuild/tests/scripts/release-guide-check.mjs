// Check the staged update in a clean Edge profile, without starting the installed app.
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness} from '../../ui/tests/component-settings-browser.mjs';
import {WHATS_NEW_VERSION} from '../../ui/whats-new.js';

const artifacts = fileURLToPath(new URL('../../../build-artifacts/', import.meta.url));
const harness = await createBrowserHarness(path.join(artifacts, 'release-guide'),
  path.resolve(process.argv[2] || path.join(artifacts, 'native-rebuild/release/ui')));
try {
  for (const [width, height] of [[1280, 800], [800, 600]]) {
    const context = await harness.browser.newContext({viewport: {width, height}});
    try {
      await context.route('**/*', route => new URL(route.request().url()).origin === harness.origin
        ? route.continue() : route.abort());
      await context.addInitScript(() => {
        const key = 'halodesk.seenWhatsNewVersion';
        if (!localStorage.getItem(key)) localStorage.setItem(key, '2.1.1');
        const listeners = new Set();
        window.chrome.webview = {
          addEventListener(type, fn) { if (type === 'message') listeners.add(fn); },
          removeEventListener(type, fn) { listeners.delete(fn); },
          postMessage(command) { if (command === 'v1|ready') window.hostReady = true; }
        };
      });
      const page = await context.newPage();
      page.setDefaultTimeout(6000);
      const errors = [];
      page.on('pageerror', e => errors.push(e.message));
      const dialog = page.locator('.hd-whats-new-backdrop[role="dialog"]');
      await page.goto(harness.origin);
      await dialog.waitFor();
      assert.deepEqual(await dialog.locator('.hd-whats-new__ver').allTextContents(), ['v' + WHATS_NEW_VERSION]);
      assert.equal(await dialog.locator('.hd-whats-new__body').evaluate(el => el.scrollWidth <= el.clientWidth + 1), true);
      const button = dialog.locator('.hd-whats-new__cta');
      assert.equal(await button.evaluate(el => el.getBoundingClientRect().bottom <= innerHeight), true);
      await page.evaluate(() => document.fonts.ready);
      await page.screenshot({path: path.join(harness.output, 'guide-' + width + '.png'), animations: 'disabled'});
      await button.click();
      await dialog.waitFor({state: 'detached'});
      assert.equal(await page.evaluate(() => localStorage.getItem('halodesk.seenWhatsNewVersion')), WHATS_NEW_VERSION);
      await page.reload();
      await page.waitForFunction(() => window.hostReady);
      assert.equal(await dialog.count(), 0);
      await page.locator('[data-action="open-app-settings"]').click();
      await page.locator('[data-settings-section="about"]').click();
      for (const language of ['zh-CN', 'zh-TW', 'en']) {
        await page.evaluate(async lang => (await import('/localization.js')).setLanguage(lang), language);
        await page.locator('[data-open-whats-new]').click();
        await dialog.waitFor();
        assert.equal(await dialog.locator('.hd-whats-new__body').evaluate(el => el.scrollWidth <= el.clientWidth + 1), true);
        assert.equal(await dialog.locator('.hd-whats-new__cta').textContent(),
          { 'zh-CN': '开始体验', 'zh-TW': '開始體驗', en: 'Get Started' }[language]);
        await page.keyboard.press('Escape');
        await dialog.waitFor({state: 'detached'});
      }
      assert.deepEqual(errors, []);
      console.log('PASS upgrade guide, dismissal, reload and About', width, height);
    } finally { await context.close(); }
  }
} finally { await harness.close(); }
