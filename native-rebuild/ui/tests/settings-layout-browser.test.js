import test from 'node:test';
import assert from 'node:assert/strict';
import {mkdtemp, unlink, rmdir} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import path from 'node:path';
import {createBrowserHarness, createFixturePage, viewports} from './component-settings-browser.mjs';
import {widgets} from '../catalog.js';
import {initialState} from '../state.js';

test('settings fit every supported viewport, theme and language with advanced material controls expanded', {
  skip: process.env.LUME_UI_BROWSER_TESTS !== '1', timeout: 120000,
}, async () => {
  const output = await mkdtemp(path.join(tmpdir(), 'halodesk-settings-'));
  const harness = await createBrowserHarness(output);
  try {
    const {page, report} = await createFixturePage(harness, viewports[0]);
    await page.emulateMedia({reducedMotion: 'reduce'});
    const island = {version: 1, type: 'dynamicIsland-state', ...initialState().dynamicIsland,
      material: 'liquid-glass', loadStatus: 'loaded', error: '', result: 'snapshot', saved: false};
    await page.evaluate(message => componentFixture.receive(message), island);
    const routes = ['dock', 'dynamicIsland', 'dynamicIsland/settings', 'dynamicIsland/notifications',
      'icons', 'taskbar', 'applicationSettings/general', 'applicationSettings/performance', 'applicationSettings/about',
      ...widgets.filter(item => !item.hidden).map(({id}) => id === 'music' ? 'music/desktop' : id),
      'todayTodo/settings'];
    const failures = [];
    let revision = 1;
    for (const language of ['zh-CN','zh-TW','en']) {
      await page.evaluate(({language,revision}) => {
        const message = componentFixture.received.find(m => m.type === 'app-settings-state');
        componentFixture.receive({...message, language, revision});
      }, {language, revision: ++revision});
      assert.equal(await page.evaluate(() => document.documentElement.lang), language);
      for (const viewport of viewports) {
        await page.setViewportSize(viewport);
        const results = await page.evaluate(routes => {
          const issues = [];
          for (const route of routes) {
            const [view, section] = route.split('/');
            componentFixture.navigate(view, section === 'settings' ? undefined : section);
            if (section === 'settings') document.querySelector('[data-tab="settings"]').click();
            const region = document.querySelector('.hd-page');
            const scope = view === 'music' ? 'music-desktop' : view;
            const match = view === 'applicationSettings' ? `[data-settings-panel="${section}"]:not([hidden])`
              : `[data-settings-scope="${scope}"]`;
            if (!region.querySelector(match)) throw Error(route);
            if (['settings','notifications'].includes(section) &&
                !region.querySelector(`[data-tab="${section}"][aria-selected="true"]`)) throw Error(route);
            for (const detail of region.querySelectorAll('details')) detail.open = true;
            for (const theme of ['halodesk-light','halodesk-dark']) {
              document.documentElement.dataset.uiTheme = theme;
              const boxes = [document.documentElement, ...document.querySelectorAll(
                '.hd-shell,.hd-main,.hd-topbar,.hd-page,.hd-subbar,.settings-body,.settings-group__body,.island-home,.island-home__main,.island-appearance__scroll,.in-row,.glass-settings__panel,.application-settings__panel')];
              for (const box of boxes) {
                if (box.clientWidth && box.scrollWidth > box.clientWidth + 1)
                  issues.push([route,theme,box.className,box.scrollWidth,box.clientWidth]);
              }
            }
          }
          return issues;
        }, routes);
        if (results.length) failures.push([language,viewport.width,results]);
      }
    }
    assert.deepEqual(report.errors, []);
    assert.deepEqual(failures, []);
  } finally {
    await harness.close();
    await unlink(path.join(output, 'results.json'));
    await rmdir(output);
  }
});
