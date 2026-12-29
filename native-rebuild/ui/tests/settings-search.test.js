import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {initialState, reduce, settingsRoute} from '../state.js';
import {navigationLabels, normalizeSearch, resultMarkup, searchSettings, settingById, settingsIndex} from '../settings-index.js';
import {catalog, overview, search} from '../pages.js';
import {createComponentSettingsController} from '../component-settings.js';
import {mountApplicationSettings} from '../application-settings.js';
import {instanceScopes} from '../settings-frame.js';
import {musicDesktopPage} from '../music-desktop.js';
import {defaultIslandNotificationPreferences} from '../island-notifications-protocol.js';
import {validHostMessage} from '../bridge.js';
import {installStartupBrowserApis} from './startup-dom.mjs';
import {syncDockControls, dockPage} from '../dock.js';
import {islandPage, syncIslandControls} from '../dynamic-island.js';
import {islandStyleWidgets} from '../island-styles.js';
import {widgets} from '../catalog.js';
import {glassDefaults, cornerComponents} from '../glass-settings-protocol.js';
import {closeWhatsNew} from '../whats-new.js';

const jsdom = process.env.LUME_JSDOM_PATH || process.env.LUME_JSDOM;
const domOnly = {skip: !jsdom && 'Set LUME_JSDOM_PATH for real DOM tests'};
const settings = {
  version: 1, type: 'app-settings-state', revision: 1, language: 'zh-CN', autostart: false,
  busy: false, error: '', update: {status: 'idle', version: '', progress: 0},
  performanceSettings: {fullscreenBehavior: 'pause', focusBehavior: 'ignore', batteryBehavior: 'ignore',
    powerSaverBehavior: 'ignore', remoteDesktopBehavior: 'pause', restartAfterLockScreen: false,
    displayPausePolicy: 'per-display', algorithm: 'grid'},
};
const dock = {
  version: 1, type: 'dock-state', enabled: false, running: false, material: 'liquid-glass',
  reflection: false, systemTray: false, summonEnabled: false, summonShortcutCode: 0,
  summonHotkeyRegistered: false, iconScale: 100, position: 50, bottomOffset: 0, iconSpacing: 10,
  pinned: 0, added: 0, materialStatus: 'inactive', loadStatus: 'fresh', error: '', result: 'snapshot', saved: false,
};
const island = {
  version: 1, type: 'dynamicIsland-state', enabled: false, running: false, locked: false, expanded: false,
  focusing: false, finished: false, remaining: 0, hideFullscreen: true, topmost: true, hover: false,
  autoHide: false, size: 'standard', material: 'none', loadStatus: 'fresh', error: '', result: 'snapshot', saved: false,
};
const notifications = {
  version: 1, type: 'island-notifications-state', preferences: {...defaultIslandNotificationPreferences(), sleepEnabled: true},
  revision: 0, loaded: 'fresh', result: 'snapshot', saved: false, error: '', availability: 'not-connected', receiving: false,
};

test('local settings search ranks labels, aliases, paths and descriptions across languages', () => {
  for (const [queries, expected] of [
    [['caps', ' 大 写 锁 定 ', '大小写', 'cApS LoCk', '大寫鎖定'], 'dynamicIsland.capsLockHudEnabled'],
    [['^', '隐藏 ^'], 'dock.showNotificationArea'],
    [['Win+A', ' WIN + a '], 'dock.nativeSystemPanel'],
    [['接管', 'takeover'], 'dynamicIsland.systemTakeoverEnabled'],
    [['气泡', '智能分流', '优先灵动岛', '優先 Smooth 氣泡', 'Prefer Smooth bubbles', 'Smart split'], 'dynamicIsland.notificationBubbleMode'],
    [['大小', '无极'], 'dynamicIsland.sizePercent'],
    [['卡片光效', '流光', '素雅', '无光效', '無光效', 'Card glow', 'glowStyle'], 'dynamicIsland.glowStyle'],
    [['启动台热键', '啟動台熱鍵', 'Launchpad hotkey'], 'applicationSettings.launchpadHotkey'],
    [['内嵌'], 'dock.embedTrayInControlCenter'],
  ]) for (const query of queries) assert.equal(searchSettings(query)[0]?.id, expected, query);
  for (const query of ['组件与样式', '組件與樣式', 'Widgets and styles'])
    assert.equal(searchSettings(query).filter(row => row.target.view === 'dynamicIsland').length, 15, query);
  assert.equal(normalizeSearch(' Win + A ^'), 'win+a^');
  assert.equal(searchSettings('caps', {}, {locale: 'en'})[0].label, 'Caps Lock alert');
  assert.equal(searchSettings('caps', {language: 'zh-TW'})[0].label, '大小寫提醒');
  assert.equal(searchSettings('caps')[0].path, '通知与提醒 › 键盘与播放');
  assert.ok(searchSettings('Dock 反射').some(({id}) => id === 'dock.glass.fresnelFactor'));
  assert.ok(searchSettings('Dock 反射').some(({id}) => id === 'dock.reflection'));
  for (const word of ['极光','启动台','性能','电量','勿扰','专注','任务栏','透明','收纳']) assert.ok(searchSettings(word).length, word);
  assert.ok(searchSettings('材质').length > 24);
  assert.equal(searchSettings('材质', {}, {limit: 4}).length, 4);
  assert.ok(searchSettings('时间')[0].rank > searchSettings('时间').at(-1).rank);
});

test('search never consumes private values or injects markup', () => {
  const model = initialState();
  model.organizer.title = 'private-83fb';
  const original = structuredClone(model);
  const attack = '<img src=x onerror="alert(1)">';
  for (const word of ['', '     ', 'missing-9a43', 'private-83fb', attack, '诊断', '剪贴板历史', 'interfaceScale'])
    assert.deepEqual(searchSettings(word, model), []);
  assert.deepEqual(model, original);
  assert.doesNotMatch(search({...model, query: attack}), /<img src=x/);
  assert.equal(resultMarkup({label: '<b>', path: '"&'}), '<strong>&lt;b&gt;</strong><small>&quot;&amp;</small>');
});

test('eight primary destinations, legacy workspaces and host deep links reuse original views', () => {
  const html = overview(initialState());
  const nav = html.match(/<nav class="hd-nav"[^]*?<\/nav>/)[0];
  const labels = [...nav.matchAll(/<span class="hd-nav__label">([^<]+)<\/span>/g)].map(match => match[1]);
  assert.deepEqual(labels, ['总览','Dock 与启动台','控制中心','灵动岛','通知与提醒','桌面与任务栏','桌面组件','通用设置']);
  assert.equal((nav.match(/aria-current="page"/g) || []).length, 1);
  assert.match(html, /data-workspace="beauty">全部模块/);
  for (const alias of ['home', 'overview', 'beauty']) {
    const route = settingsRoute(alias);
    assert.equal(route.view, 'desktopBeauty');
    assert.equal(route.workspaceTab, alias === 'beauty' ? 'beauty' : 'overview');
    assert.equal(reduce({...initialState(), view: 'dock'}, {type: 'navigate', view: alias}).view, 'desktopBeauty');
  }
  assert.equal(settingsRoute('widgets').view, 'widgets');
  assert.equal(settingsRoute('controlCenter').view, 'dock');
  assert.equal(settingsRoute('notifications').tab, 'notifications');
  assert.equal(settingsRoute({view: 'dynamicIsland', section: 'notifications'}).pillar, 'notifications');
  assert.equal(settingsRoute({view: 'applicationSettings', section: 'about'}).section, 'about');
  assert.equal(settingsRoute('music').view, 'musicDesktop');
  assert.equal((catalog(initialState(), true).match(/class="hd-card__open"/g) || []).length, 13);
});

test('setting identifiers and targets are stable, unique and localized', () => {
  assert.equal(new Set(settingsIndex.map(row => row.id)).size, settingsIndex.length);
  for (const entry of settingsIndex) {
    assert.equal(settingById(entry.id), entry);
    const {target} = entry;
    assert.ok(navigationLabels[target.pillar], entry.id);
    assert.equal(target.anchor, entry.id);
    assert.ok(target.view && target.tab && target.selector && typeof target.section === 'string', entry.id);
    for (const lang of ['zh-CN', 'zh-TW', 'en', 'en-US']) assert.ok(entry.label[lang] && entry.path[lang], entry.id);
  }
  const notificationRows = settingsIndex.filter(entry => entry.target.tab === 'notifications');
  assert.equal(notificationRows.length, 28);
  const protocol = notificationRows.filter(row => row.target.scope === 'island-notifications');
  assert.equal(protocol.length, 26);
  assert.deepEqual(protocol.map(row => row.id.split('.')[1]).sort(),
    Object.keys(defaultIslandNotificationPreferences()).filter(key => key !== 'updateEnabled').sort());
  for (const name of ['播放弹出', '音樂彈出', 'Pop up on playback'])
    assert.equal(searchSettings(name, {}, {locale: 'en-US'})[0].id, 'dynamicIsland.autoPopupEnabled');
});

test('every material picker indexes all editable protocol fields, including the RGB tint picker', () => {
  const pickers = settingsIndex.filter(entry => entry.id.endsWith('.material'));
  assert.equal(pickers.length, 14);
  for (const {target: {view,tab}} of pickers) {
    const expected = Object.keys(glassDefaults()).filter(key => key !== 'cornerRadius' || cornerComponents.includes(view));
    const fields = settingsIndex.filter(row => row.id.startsWith(view + '.glass.') && !row.id.endsWith('.reset'));
    assert.ok(fields.every(row => row.target.tab === tab));
    const actual = fields.flatMap(row => {
      const key = row.id.split('.').at(-1);
      return key === 'tint' ? ['tintRed','tintGreen','tintBlue'] : key;
    });
    assert.deepEqual(actual.sort(),expected.sort(),view);
  }
});

test('the overview keeps every enabled widget when more than eight are enabled', () => {
  const state = initialState();
  const library = widgets.filter(item => !item.hidden);
  for (const {id} of library) {
    const scope = id === 'music' ? 'musicDesktop' : id;
    state[scope] = {...state[scope], enabled:true};
  }
  const html = overview(state);
  for (const {id} of library) assert.ok(html.includes(`data-open="${id}"`),id);
  assert.ok(html.includes('13/13'));
});

test('performance edits preserve all hidden host preferences', domOnly, () => {
  const {JSDOM} = createRequire(import.meta.url)(jsdom);
  const dom = new JSDOM('<main></main>', {url:'https://lume.local/'});
  const root = dom.window.document.querySelector('main');
  const writes = [];
  const application = mountApplicationSettings(root, {bridge:{applicationSettings(action,fields) {
    if (action !== 'snapshot') writes.push([action,fields]);
    return true;
  }}});
  try {
    const performanceSettings = {...settings.performanceSettings, focusBehavior:'pause',
      restartAfterLockScreen:true, displayPausePolicy:'all', algorithm:'foreground'};
    application.handleMessage({...settings,performanceSettings});
    application.show('performance');
    const select = root.querySelector('[data-performance-setting="batteryBehavior"]');
    select.value = 'pause';
    select.dispatchEvent(new dom.window.Event('change',{bubbles:true}));
    assert.deepEqual(writes, [['performanceSettings',{value:{...performanceSettings,batteryBehavior:'pause'}}]]);
  } finally { application.dispose(); dom.window.close(); }
});

test('16 panel and tray combinations explain both stored preferences without changing them', () => {
  for (const nativeSystemPanel of [false, true]) for (const nativeSystemTray of [false, true])
    for (const embedTrayInControlCenter of [false, true]) for (const showNotificationArea of [false, true]) {
      const model = initialState();
      model.dockStatus = 'idle';
      Object.assign(model.dock, {nativeSystemPanel, nativeSystemTray, embedTrayInControlCenter, showNotificationArea});
      const before = structuredClone(model);
      const page = dockPage(model);
      const blocked = nativeSystemPanel || nativeSystemTray;
      const active = embedTrayInControlCenter && !blocked;
      const hint = page.match(/<p data-tray-explanation[^>]*>([^<]*)/)[1];
      assert.equal(hint.includes('Windows 快速设置'), nativeSystemPanel);
      assert.equal(hint.includes('Windows 托盘'), nativeSystemTray);
      assert.equal(hint.includes('暂不能内嵌'), blocked);
      assert.equal(hint.includes('已内嵌'), active);
      assert.ok(hint.includes(showNotificationArea ? '「显示 ^」' : '「隐藏 ^」'));
      if (blocked) assert.ok(hint.includes(embedTrayInControlCenter ? '「开启」' : '「关闭」'));
      for (const [field, value, disabled] of [
        ['showNotificationArea',showNotificationArea,active],
        ['embedTrayInControlCenter',embedTrayInControlCenter,blocked],
        ['nativeSystemPanel',nativeSystemPanel,false], ['nativeSystemTray',nativeSystemTray,false],
      ]) {
        const id = 'dock.' + field;
        assert.ok(page.includes(`data-setting-link="${id}"`));
        const action = settingById(id).target.selector.slice(1,-1);
        const tag = page.match(new RegExp(`<button[^>]*${action}[^>]*>`))[0];
        assert.ok(tag.includes(`aria-checked="${value}"`));
        assert.equal(tag.includes(' disabled'), disabled);
      }
      assert.deepEqual(model, before);
    }
});

test('live panel hints and disabled reasons match a fresh render for all 16 combinations', domOnly, () => {
  const {JSDOM} = createRequire(import.meta.url)(jsdom);
  const model = initialState();
  model.dockStatus = 'idle';
  const dom = new JSDOM(dockPage(model));
  const root = dom.window.document;
  const arrow = root.querySelector('[data-action="dock-show-notification-area"]');
  const embed = root.querySelector('[data-action="embedTrayInControlCenter"]');
  try {
    for (let i = 0; i < 16; ++i) {
      Object.assign(model.dock, {nativeSystemPanel: !!(i & 1), nativeSystemTray: !!(i & 2),
        embedTrayInControlCenter: !!(i & 4), showNotificationArea: !!(i & 8)});
      syncDockControls(root, model);
      assert.equal(root.querySelector('[data-tray-explanation]').textContent, dockPage(model).match(/<p data-tray-explanation[^>]*>([^<]*)/)[1]);
      assert.equal(arrow.disabled, (i & 7) === 4);
      assert.equal(embed.disabled, !!(i & 3));
      assert.equal(arrow.getAttribute('aria-checked'), String(!!(i & 8)));
      assert.equal(embed.getAttribute('aria-checked'), String(!!(i & 4)));
      for (const control of [arrow,embed]) assert.equal(control.getAttribute('aria-describedby'), 'tray-explanation');
    }
  } finally { dom.window.close(); }
});

test('reminder editors exist only on notifications and summaries track confirmed island values', domOnly, () => {
  const {JSDOM} = createRequire(import.meta.url)(jsdom);
  const model = initialState();
  model.dynamicIslandStatus = 'idle';
  const dom = new JSDOM(islandPage(model, 'settings'));
  const root = dom.window.document;
  try {
    for (const key of ['capsLockHudEnabled','autoPopupEnabled']) {
      const {target} = settingById('dynamicIsland.' + key);
      assert.equal(target.tab, 'notifications');
      assert.equal(target.pillar, 'notifications');
      const count = tab => (islandPage(model, tab).match(new RegExp(`data-action="dynamicIsland-${key}"`, 'g')) || []).length;
      assert.deepEqual(['home','settings','todo','notifications'].map(count), [0,0,0,1]);
      assert.equal(root.querySelectorAll(`[data-setting-link="dynamicIsland.${key}"]`).length, 1);
      const status = root.querySelector(`[data-reminder-status="${key}"]`);
      assert.equal(status.textContent, '已开启');
      model.dynamicIsland[key] = false;
      syncIslandControls(root, model);
      assert.equal(status.textContent, '已关闭');
    }
  } finally { dom.window.close(); }
});

test('every indexed target exists on its real page and rendered setting keys are indexed', domOnly, () => {
  const {JSDOM} = createRequire(import.meta.url)(jsdom);
  const dom = new JSDOM('<main></main>', {url:'https://lume.local/'});
  const root = dom.window.document.querySelector('main');
  const model = initialState();
  for (const scope of instanceScopes) Object.assign(model[scope], {instances: 2, instance: 2});
  model.moments.items = [{name:'example.png', video:false}];
  model.deviceBattery.devices = [{key:'example', name:'new', originalName:'old', kind:'mouse'}];
  const components = createComponentSettingsController({root, showNotice() {}});
  const application = mountApplicationSettings(root, {bridge:{applicationSettings: () => true}});
  try {
    application.handleMessage({...settings, gamePrograms:['C:\\Example\\game.exe']});
    const library = widgets.filter(item => !item.hidden);
    assert.equal(library.length, 13);
    const pages = Map.groupBy(settingsIndex, ({target}) => [target.view, target.tab, target.section].join('/'));
    const expected = ['desktopBeauty','widgets','dock','icons','taskbar','dynamicIsland',
      ...library.map(({id}) => id === 'music' ? 'musicDesktop' : id)].map(view => view + '/settings/');
    expected.push('todayTodo/todo/', 'dynamicIsland/notifications/', 'dynamicIsland/home/',
      ...islandStyleWidgets.map(widget => 'dynamicIsland/home/' + widget),
      ...['general','performance','about'].map(section => 'applicationSettings/settings/' + section));
    assert.deepEqual([...pages.keys()].sort(), expected.sort());
    const missing = new Set();
    for (const entries of pages.values()) {
      const {view, tab, section} = entries[0].target;
      if (view === 'dynamicIsland' && section) model.islandStyleWidget = section;
      if (view === 'applicationSettings') application.show(section);
      else if (view === 'desktopBeauty') root.innerHTML = overview(model);
      else if (view === 'widgets') root.innerHTML = catalog(model, true);
      else if (view === 'musicDesktop') root.innerHTML = musicDesktopPage({}, tab);
      else root.innerHTML = components.render(view, model, tab);
      const region = view === 'applicationSettings' ? root.querySelector(`[data-settings-panel="${section}"]`) : root;
      for (const {id, target} of entries) {
        assert.ok(region.querySelector(target.selector), id);
        const route = settingsRoute(target);
        for (const key of ['view','tab','section','anchor','pillar']) assert.equal(route[key], target[key], id);
      }
      for (const link of region.querySelectorAll('[data-setting-link]'))
        assert.ok(settingById(link.dataset.settingLink), link.outerHTML);
      // Navigation, disclosure and editor chrome have no preference of their own.
      // Audit their underlying control, including hidden alternatives and inactive materials.
      const cards = view === 'desktopBeauty' || view === 'widgets';
      const body = region.querySelector('.settings-body') || region;
      const controls = body.querySelectorAll(cards ? '[role="switch"]' : 'button, input, select, textarea');
      const candidates = settingsIndex.filter(({target}) => (target.view === view || (cards && target.view === 'widgets')) && target.tab === tab &&
        (view !== 'applicationSettings' || target.section === section));
      for (const node of controls) {
        if (node.closest('[data-todo-board]') || node.matches('[data-setting-link],[data-view],[data-glass-tab],[data-island-notification-editor]')) continue;
        let control = node;
        if (node.hasAttribute('data-select-owner')) control = body.querySelector('#' + node.dataset.selectOwner);
        if (node.hasAttribute('data-setting-number')) control = body.querySelector('#' + node.dataset.settingNumber);
        if (node.hasAttribute('data-glass-number')) control = node.closest('.glass-settings__row').querySelector('[data-glass-key]');
        if (node.closest('[data-settings-instances]')) control = node.closest('[data-settings-instances]').querySelector('[aria-selected="true"]');
        if (node.hasAttribute('data-island-expanded-move')) control = node.closest('[data-island-expanded-chip]').querySelector('[data-island-expanded-toggle]');
        if (node.hasAttribute('data-island-style-card')) {
          const widget = node.closest('[data-island-style-cards]').dataset.islandStyleCards;
          control = body.querySelector(`[data-island-style-widget="${widget}"]`);
        }
        const matches = candidates.filter(({target}) => control?.matches(target.selector));
        if (matches.length !== 1) missing.add(view + ' ' + node.outerHTML.slice(0,135));
      }
    }
    assert.deepEqual([...missing], []);
  } finally { application.dispose(); dom.window.close(); }
});

test('WebView search preserves the shell and IME, awaits sync, and sends only read requests', domOnly, async () => {
  const {JSDOM, VirtualConsole} = createRequire(import.meta.url)(jsdom);
  const errors = [], virtualConsole = new VirtualConsole();
  virtualConsole.on('jsdomError', error => errors.push(error.message));
  const dom = new JSDOM('<div id="app"><header id="titlebar"></header><main id="content"></main><div id="notice" hidden></div></div>',
    {url: 'https://lume.local/', pretendToBeVisual: true, virtualConsole});
  const originals = Object.getOwnPropertyDescriptors(globalThis);
  globalThis.window = dom.window;
  globalThis.document = window.document;
  globalThis.matchMedia = () => ({matches: true});
  const finish = installStartupBrowserApis(window);
  const listeners = new Set(), commands = [];
  window.chrome = {webview: {
    addEventListener: (_, callback) => listeners.add(callback),
    removeEventListener: (_, callback) => listeners.delete(callback),
    postMessage: value => commands.push(value),
  }};
  const receive = data => {
    assert.ok(validHostMessage(data), data.type);
    listeners.forEach(listener => listener({data}));
  };
  const find = selector => {
    const element = document.querySelector(selector);
    assert.ok(element, selector);
    return element;
  };
  const press = (key, options = {}) => document.activeElement.dispatchEvent(
    new window.KeyboardEvent('keydown', {key, bubbles: true, cancelable: true, ...options}));
  try {
    await import('../app.js?settings-search');
    await finish(commands);
    closeWhatsNew(false);
    receive(settings);
    receive(island);
    const input = find('.SearchInput');
    const fill = query => {
      press('k', {ctrlKey: true});
      assert.equal(document.activeElement, input);
      input.value = query;
      input.dispatchEvent(new window.Event('input', {bubbles: true}));
    };
    const jump = query => { fill(query); press('Enter'); };
    const focused = selector => assert.equal(document.activeElement, find(selector), selector);

    fill('caps');
    input.dispatchEvent(new window.CompositionEvent('compositionstart', {bubbles:true}));
    input.value = '大写锁定';
    input.dispatchEvent(new window.Event('input', {bubbles:true}));
    press('Enter', {isComposing:true});
    assert.ok(find('#settings-matches').hidden);
    assert.ok(find('.hd-status-strip'));
    input.dispatchEvent(new window.CompositionEvent('compositionend', {bubbles:true}));
    assert.equal(input.getAttribute('aria-activedescendant'), 'match-0');
    press('ArrowDown');
    assert.equal(input.getAttribute('aria-activedescendant'), 'match-all');
    press('ArrowUp');
    press('Enter');
    focused('[data-action="dynamicIsland-capsLockHudEnabled"]');
    assert.ok(document.activeElement.classList.contains('hd-search-target'));
    assert.equal(find('.SearchInput'), input);
    fill('^');
    press('Escape');
    focused('[data-action="dynamicIsland-capsLockHudEnabled"]');

    find('.hd-nav [data-workspace="controlCenter"]').click();
    assert.ok(find('[data-settings-scope="dock"]'));
    receive({...dock, embedTrayInControlCenter: true});
    focused('[data-action="dock-system-tray"]');
    jump('^');
    focused('.hd-target-hint');
    assert.match(document.activeElement.textContent, /内嵌/);
    assert.equal(find('[data-action="dock-show-notification-area"]').getAttribute('aria-checked'), 'true');
    jump('Win+A');
    focused('[data-action="nativeSystemPanel"]');
    jump('Dock 反射');
    focused('[data-action="dock-reflection"]');
    fill('Dock 反射');
    find('#settings-matches [data-setting-link="dock.glass.fresnelFactor"]').click();
    focused('[data-glass-key="fresnelFactor"]');
    assert.ok(document.activeElement.closest('details').open);

    find('.hd-nav [data-workspace="notifications"]').click();
    assert.equal(find('[data-tab="notifications"]').getAttribute('aria-selected'), 'true');
    assert.equal(commands.at(-1).action, 'snapshot');
    receive(notifications);
    find('[data-tab="settings"]').click();
    find('[data-setting-link="dynamicIsland.autoPopupEnabled"]').click();
    focused('[data-action="dynamicIsland-autoPopupEnabled"]');
    find('[data-action="back"]').click();
    receive(notifications);
    assert.ok(find('[data-reminder-status="autoPopupEnabled"]'));
    jump('就寝时间');
    receive(notifications);
    focused('[data-island-notification-key="sleepTime"] + [data-settings-choice-trigger]');
    jump('接管');
    jump('启动台热键');
    receive(notifications);
    focused('[data-hotkey-capture]');
    assert.equal(find('.application-settings').dataset.settingsSection, 'performance');
    assert.equal(find('.SearchInput'), input);
    const modal = document.createElement('div');
    modal.setAttribute('aria-modal', 'true');
    document.body.appendChild(modal);
    press('k', {ctrlKey:true});
    focused('[data-hotkey-capture]');
    modal.remove();
    jump('大小');
    focused('#island-size-percent');
    receive({version:1, type:'navigate', page:'dynamicIsland', section:'notifications'});
    receive(notifications);
    assert.ok(find('.hd-nav [data-workspace="notifications"][aria-current="page"]'));
    assert.deepEqual(commands.filter(command => typeof command === 'string'
      ? command !== 'v1|ready' : command.action !== 'snapshot'), []);
    assert.deepEqual(errors, []);
    jump('caps');
    focused('[data-action="dynamicIsland-capsLockHudEnabled"]');
    const caps = document.activeElement;
    const playback = find('[data-action="dynamicIsland-autoPopupEnabled"]');
    const takeover = find('[data-island-notification-key="systemTakeoverEnabled"]');
    assert.equal(takeover.disabled, true);
    assert.equal(caps.disabled, false);
    const prefs = {...notifications.preferences, updateEnabled: false, systemTakeoverEnabled: false};
    const snapshot = {...notifications, preferences: prefs, revision: 5};
    receive(snapshot);
    const start = commands.length;
    takeover.click();
    assert.equal(playback.disabled, false);
    caps.click();
    receive(island);
    receive(snapshot);
    assert.equal(caps.getAttribute('aria-disabled'), 'true');
    assert.equal(takeover.getAttribute('aria-disabled'), 'true');
    receive({...island, loadStatus: 'loaded', result: 'applied', saved: true, capsLockHudEnabled: false});
    assert.equal(takeover.getAttribute('aria-disabled'), 'true');
    playback.click();
    receive({...snapshot, loaded:'loaded', revision: 6, result: 'applied', saved: true, preferences: {...prefs, systemTakeoverEnabled: true}});
    assert.equal(takeover.getAttribute('aria-disabled'), 'false');
    assert.equal(playback.getAttribute('aria-disabled'), 'true');
    receive({...island, loadStatus: 'loaded', result: 'applied', saved: true, capsLockHudEnabled: false, autoPopupEnabled: false});
    assert.equal(playback.getAttribute('aria-checked'), 'false');
    assert.deepEqual(commands.slice(start), [
      {version: 1, scope: 'island-notifications', action: 'set', key: 'systemTakeoverEnabled', value: true},
      'v1|dynamicIsland|capsLockHudEnabled|false', 'v1|dynamicIsland|autoPopupEnabled|false',
    ]);
    assert.equal(reduce(initialState(), {type:'host',message:snapshot}).islandNotifications.preferences.updateEnabled, false);
    assert.deepEqual(errors, []);
  } finally {
    window.dispatchEvent(new window.Event('beforeunload'));
    dom.window.close();
    for (const key of ['window','document','matchMedia']) {
      if (originals[key]) Object.defineProperty(globalThis, key, originals[key]);
      else delete globalThis[key];
    }
  }
});
