import test from 'node:test';
import {createRequire} from 'node:module';
import assert from 'node:assert/strict';
import {createBridge, validHostMessage} from '../bridge.js';
import {initialState, reduce} from '../state.js';
import {dockPage, dockStatus, validDockState} from '../dock.js';
import {setLanguage} from '../localization.js';
import {createComponentSettingsCommands} from '../component-settings-commands.js';
import {searchSettings, settingById} from '../settings-index.js';
import {
  encodeCategoryTitleHex,
  encodeDockCategoryCommand,
  maxDockCategories,
  maxDockCategoryCount,
  maxDockCategoryEditorItems,
  maxDockCategoryItemNameLength,
  validDockCategories,
  validDockCategoryEditor,
  dockCategoriesSection,
  mountDockCategories,
  syncDockCategories,
} from '../dock-categories.js';

const snapshot = (fields = {}) => ({
  version: 1,
  type: 'dock-state',
  enabled: true,
  running: true,
  material: 'liquid-glass',
  reflection: false,
  systemTray: false,
  summonEnabled: false,
  summonShortcutCode: 0,
  summonHotkeyRegistered: false,
  iconScale: 100,
  position: 50,
  bottomOffset: 0,
  iconSpacing: 10,
  pinned: 0,
  added: 0,
  materialStatus: 'native-ready',
  loadStatus: 'loaded',
  error: '',
  result: 'snapshot',
  saved: false,
  ...fields,
});

const toHex = text => Buffer.from(text, 'utf8').toString('hex');

const jsdomPath = process.env.LUME_JSDOM_PATH || process.env.LUME_JSDOM;
test('real category editor keeps rejected drafts, ignores IME Enter and only clears on the matching save',
     {skip: !jsdomPath && 'Set LUME_JSDOM_PATH'}, () => {
  const {JSDOM} = createRequire(import.meta.url)(jsdomPath);
  const dom = new JSDOM('<main></main>', {url: 'https://lume.local/'});
  const root = dom.window.document.querySelector('main');
  const categories = [{id: 'w', title: '办公', count: 0}];
  const host = fields => snapshot({categoriesEnabled:true, categories, result:'applied', saved:true, ...fields});
  let state = reduce(initialState(), {type:'host', message:host({})});
  root.innerHTML = dockPage(state, 'settings');
  const sent = [];
  const ctl = mountDockCategories(root, {getState: () => state, onCommand: (...args) => {
    sent.push(args);
    state = reduce(state, {type:'request', scope:'dock', key:'category', value:args[0]});
    ctl.sync();
  }});
  const reply = fields => { state = reduce(state, {type:'host', message:host(fields)}); ctl.sync(); };
  const q = selector => root.querySelector(selector);
  const click = op => q('[data-dock-cat-op="' + op + '"]').click();
  const newName = () => q('[data-dock-category-new-input]');
  const rename = () => q('[data-dock-category-rename-input]');
  const member = () => q('[data-dock-category-member-token]');
  try {
    ctl.sync();
    newName().value = '工作';
    newName().dispatchEvent(new dom.window.KeyboardEvent('keydown', {key:'Enter', isComposing:true, bubbles:true}));
    assert.equal(sent.length, 0);
    click('create');
    assert.deepEqual(sent.at(-1), ['create','工作']);
    assert.equal(newName().value, '工作');
    reply({saved:false, result:'snapshot', error:'save'});
    assert.equal(newName().value, '工作');
    assert.equal(state.dockStatus, 'error');
    click('create');
    categories.push({id:'work', title:'工作', count:0});
    reply({});
    assert.equal(newName().value, '');
    click('rename-start');
    rename().value = '我的办公';
    click('rename-save');
    assert.deepEqual(sent.at(-1), ['rename', 'w', '我的办公']);
    reply({saved:false, result:'snapshot', error:'category'});
    assert.equal(rename().value, '我的办公');
    click('rename-save');
    categories[0].title = '我的办公';
    reply({});
    assert.equal(rename(), null);
    click('edit');
    assert.deepEqual(sent.at(-1), ['edit', 'w']);
    const editor = (token, isMember) => ({id:'w',items:[{token,name:'测试 <App>',member:isMember}]});
    reply({categoryEditor:editor('token_A',false)});
    assert.equal(root.querySelector('app'), null);
    member().click();
    assert.deepEqual(sent.at(-1), ['add','w','token_A']);
    categories[0].count = 1;
    reply({categoryEditor:editor('token_B',true)});
    assert.equal(member().checked, true);
    member().click();
    assert.deepEqual(sent.at(-1), ['remove','w','token_B']);
    reply({saved:false, result:'snapshot', error:'save',categoryEditor:editor('token_C',true)});
    assert.equal(member().checked, true);
  } finally { ctl.dispose(); dom.window.close(); }
});

test('dock-state validates categoriesEnabled, categories, categoryEditor, and category error', () => {
  assert.equal(validDockState(snapshot()), true);
  assert.equal(validHostMessage(snapshot()), true);

  const cats = [
    {id: 'dev_1', title: '开发工具', count: 0},
    {id: 'office-2', title: 'Office', count: maxDockCategoryCount},
  ];
  const editor = {
    id: 'dev_1',
    items: [
      {token: 'tok_A-1', name: 'VS Code', member: true},
      {token: 'tok_2', name: '记事本', member: false},
    ],
  };
  assert.equal(validDockState(snapshot({categoriesEnabled: true, categories: cats, categoryEditor: editor})), true);
  assert.equal(validHostMessage(snapshot({categoriesEnabled: false, categories: cats})), true);
  assert.equal(validDockState(snapshot({categoriesEnabled: true, categories: [], categoryEditor: {id: 'dev_1', items: []}})), true);

  // Category error is allowed and produces bilingual status messages.
  const errMsg = snapshot({error: 'category'});
  assert.equal(validHostMessage(errMsg), true);
  const errState = reduce(initialState(), {type: 'host', message: errMsg});
  assert.equal(errState.dockStatus, 'error');
  try {
    setLanguage('zh-CN');
    assert.match(dockStatus(errState), /分类/);
    setLanguage('en');
    assert.match(dockStatus(errState), /Category/);
  } finally {
    setLanguage('zh-CN');
  }

  // Reject malformed fields.
  assert.equal(validDockState(snapshot({categoriesEnabled: 'true'})), false);
  assert.equal(validDockCategories(Array.from({length: maxDockCategories + 1}, (_, i) => ({id: `c${i}`, title: '类', count: 0}))), false);
  assert.equal(validDockCategories(Array.from({length: maxDockCategories}, (_, i) => ({id: `c${i}`, title: '类', count: 0}))), true);
  assert.equal(validDockCategories([{id: 'dup', title: '甲', count: 0}, {id: 'dup', title: '乙', count: 0}]), false);
  assert.equal(validDockCategories([{id: 'bad id', title: '甲', count: 0}]), false);
  assert.equal(validDockCategories([{id: 'a', title: '   ', count: 0}]), false);
  assert.equal(validDockCategories([{id: 'a', title: '甲\n乙', count: 0}]), false);
  assert.equal(validDockCategories([{id: 'a', title: '甲'.repeat(27), count: 0}]), false); // 81 UTF-8 bytes
  assert.equal(validDockCategories([{id: 'a', title: '甲'.repeat(26), count: 0}]), true); // 78 UTF-8 bytes
  assert.equal(validDockCategories([{id: 'a', title: '甲', count: -1}]), false);
  assert.equal(validDockCategories([{id: 'a', title: '甲', count: maxDockCategoryCount + 1}]), false);
  assert.equal(validDockCategories([{id: 'a', title: '甲', count: 1.5}]), false);
  assert.equal(validDockCategories([{id: 'a', title: '甲', count: 0, paths: []}]), false);

  assert.equal(validDockCategoryEditor({id: 'a', items: [{token: 'C:\\app.exe', name: 'App', member: true}]}), false);
  assert.equal(validDockCategoryEditor({id: 'a', items: [{token: 'a/b', name: 'App', member: true}]}), false);
  assert.equal(validDockCategoryEditor({id: 'a', items: [{token: 't'.repeat(33), name: 'App', member: true}]}), false);
  assert.equal(validDockCategoryEditor({id: 'a', items: [{token: 't1', name: 'x'.repeat(maxDockCategoryItemNameLength), member: false}]}), true);
  assert.equal(validDockCategoryEditor({id: 'a', items: [{token: 't1', name: 'x'.repeat(maxDockCategoryItemNameLength + 1), member: false}]}), false);
  assert.equal(validDockCategoryEditor({id: 'a', items: [{token: 't1', name: 'App', member: 'yes'}]}), false);
  assert.equal(validDockCategoryEditor({id: 'a', items: [{token: 't1', name: 'App', member: true, path: 'C:\\a.exe'}]}), false);
  assert.equal(validDockCategoryEditor({id: 'a', items: [{token: 't1', name: 'A', member: true}, {token: 't1', name: 'B', member: false}]}), false);
  assert.equal(validDockCategoryEditor({
    id: 'a',
    items: Array.from({length: maxDockCategoryEditorItems + 1}, (_, i) => ({token: `t${i}`, name: 'A', member: false})),
  }), false);
  assert.equal(validDockCategoryEditor({
    id: 'a',
    items: Array.from({length: maxDockCategoryEditorItems}, (_, i) => ({token: `t${i}`, name: 'A', member: false})),
  }), true);
});

test('bridge validates and hex-encodes dock category commands strictly', () => {
  const sent = [];
  const bridge = createBridge({postMessage: value => sent.push(value)});

  assert.equal(bridge.send('dock', 'categoriesEnabled', true), true);
  assert.equal(bridge.send('dock', 'categoriesEnabled', false), true);
  assert.equal(bridge.send('dock', 'categoriesEnabled', 'true'), false);
  assert.equal(bridge.send('dock', 'categoriesEnabled', true, 'extra'), false);

  assert.equal(bridge.send('dock', 'category', 'create', '  开发工具  '), true);
  assert.equal(bridge.send('dock', 'category', 'rename', 'dev_1', ' 办公套件 '), true);
  assert.equal(bridge.send('dock', 'category', 'delete', 'dev_1'), true);
  assert.equal(bridge.send('dock', 'category', 'up', 'dev_1'), true);
  assert.equal(bridge.send('dock', 'category', 'down', 'dev_1'), true);
  assert.equal(bridge.send('dock', 'category', 'edit', 'dev_1'), true);
  assert.equal(bridge.send('dock', 'category', 'add', 'dev_1', 'tok_01-A'), true);
  assert.equal(bridge.send('dock', 'category', 'remove', 'dev_1', 'tok_01-A'), true);

  assert.deepEqual(sent, [
    'v1|dock|categoriesEnabled|true',
    'v1|dock|categoriesEnabled|false',
    `v1|dock|category|create|${toHex('开发工具')}`,
    `v1|dock|category|rename|dev_1|${toHex('办公套件')}`,
    'v1|dock|category|delete|dev_1',
    'v1|dock|category|up|dev_1',
    'v1|dock|category|down|dev_1',
    'v1|dock|category|edit|dev_1',
    'v1|dock|category|add|dev_1|tok_01-A',
    'v1|dock|category|remove|dev_1|tok_01-A',
  ]);

  // Reject malformed commands.
  assert.equal(encodeCategoryTitleHex('   '), null);
  assert.equal(encodeCategoryTitleHex('a\nb'), null);
  assert.equal(encodeCategoryTitleHex('a\u0007b'), null);
  assert.equal(encodeCategoryTitleHex('甲'.repeat(27)), null);
  assert.equal(encodeCategoryTitleHex('a\ud800b'), null);
  assert.deepEqual(encodeDockCategoryCommand(['create', '😀']), ['dock', 'category', 'create', toHex('😀')]);
  for (const args of [
    [],
    ['create'],
    ['create', 'ok', 'extra'],
    ['create', '   '],
    ['create', 'bad\nline'],
    ['rename', 'bad id', 'ok'],
    ['rename', 'dev_1'],
    ['rename', 'dev_1', 'ok', 'extra'],
    ['delete', 'dev/1'],
    ['up'],
    ['down', ''],
    ['edit', 'dev_1', 'extra'],
    ['add', 'dev_1', 'C:\\app.exe'],
    ['remove', 'dev_1', 'tok/1'],
    ['unknown', 'dev_1'],
    ['reorder', 'dev_1'],
  ]) {
    assert.equal(bridge.send('dock', 'category', ...args), false, `expected reject for ${JSON.stringify(args)}`);
  }
});

test('reducer keeps open categoryEditor across ordinary dock-state snapshots and preserves categories when disabled', () => {
  let state = initialState();
  assert.equal(state.dock.categoriesEnabled, false);
  assert.deepEqual(state.dock.categories, []);
  assert.equal(state.dockCategoryEditor, null);

  const cats = [{id: 'dev', title: '开发', count: 1}, {id: 'work', title: '办公', count: 0}];
  const editor = {id: 'dev', items: [{token: 't1', name: 'Editor', member: true}]};
  state = reduce(state, {type: 'host', message: snapshot({categoriesEnabled: true, categories: cats, categoryEditor: editor})});
  assert.equal(state.dock.categoriesEnabled, true);
  assert.deepEqual(state.dock.categories, cats);
  assert.deepEqual(state.dockCategoryEditor, editor);
  assert.notEqual(state.dockCategoryEditor, editor);

  // Ordinary snapshot without categoryEditor keeps the open editor intact.
  state = reduce(state, {type: 'host', message: snapshot({categoriesEnabled: true, categories: cats})});
  assert.deepEqual(state.dockCategoryEditor, editor);

  // Disabling closes the editor but keeps categories list.
  const disabledState = reduce(state, {type: 'host', message: snapshot({categoriesEnabled: false, categories: cats})});
  assert.equal(disabledState.dock.categoriesEnabled, false);
  assert.deepEqual(disabledState.dock.categories, cats);
  assert.equal(disabledState.dockCategoryEditor, null);

  // Removing the edited category clears the dangling editor.
  const removedState = reduce(state, {type: 'host', message: snapshot({categoriesEnabled: true, categories: [{id: 'work', title: '办公', count: 0}]})});
  assert.equal(removedState.dockCategoryEditor, null);
});

test('dockPage places categories toggle under launchpadEnabled and hides management panel when disabled', () => {
  const offState = {...initialState(), dockStatus: 'idle'};
  const offHtml = dockPage(offState, 'settings');
  const launchpadPos = offHtml.indexOf('data-action="dock-launchpad-enabled"');
  const catTogglePos = offHtml.indexOf('data-action="dock-categories-enabled"');
  assert.ok(launchpadPos > 0 && catTogglePos > launchpadPos, 'categories toggle sits right below launchpadEnabled');
  assert.doesNotMatch(offHtml, /data-dock-categories-panel/);
  assert.doesNotMatch(dockCategoriesSection(offState), /data-dock-categories-panel/);

  try {
    // Empty state guidance (zh-CN and en).
    const emptyState = {...offState, dock: {...offState.dock, categoriesEnabled: true, categories: []}};
    setLanguage('zh-CN');
    const emptyZh = dockPage(emptyState, 'settings');
    assert.match(emptyZh, /data-dock-categories-panel/);
    assert.match(emptyZh, /右键/);
    assert.match(emptyZh, /拖到/);
    setLanguage('en');
    const emptyEn = dockPage(emptyState, 'settings');
    assert.match(emptyEn, /right-click/i);
    assert.match(emptyEn, /drag/i);

    // XSS escaping and compact collapsible mode for many categories.
    setLanguage('zh-CN');
    const many = Array.from({length: 8}, (_, i) => ({id: `c${i}`, title: i === 0 ? '<img src=x>' : `分类${i}`, count: i}));
    const manyState = {...offState, dock: {...offState.dock, categoriesEnabled: true, categories: many}};
    const manyHtml = dockPage(manyState, 'settings');
    assert.doesNotMatch(manyHtml, /<img src=x>/);
    assert.match(manyHtml, /&lt;img src=x&gt;/);
    assert.match(manyHtml, /aria-expanded="false"/);
    assert.match(manyHtml, /展开其余 3 个分类/);
  } finally {
    setLanguage('zh-CN');
  }
});

test('component commands and settings search include app categories', () => {
  const calls = [];
  let state = {...initialState(), dockStatus: 'idle'};
  const commands = createComponentSettingsCommands({
    getState: () => state,
    request: (...args) => calls.push(args),
    send: () => {},
    showNotice: () => {},
  });
  assert.equal(commands.action('dock-categories-enabled'), true);
  assert.deepEqual(calls, [['dock', 'categoriesEnabled', true]]);

  assert.equal(settingById('dock.categoriesEnabled')?.target.view, 'dock');
  assert.equal(searchSettings('应用分类')[0]?.id, 'dock.categoriesEnabled');
  assert.equal(searchSettings('App categories', {}, {locale: 'en'})[0]?.id, 'dock.categoriesEnabled');
});

test('syncDockCategories and mountDockCategories preserve input, scroll, and editor across identical snapshots', () => {
  const createFakeElement = () => {
    const listeners = new Map();
    const els = new Map();
    const makeEl = (key) => {
      if (!els.has(key)) {
        els.set(key, {
          key,
          hidden: false,
          disabled: false,
          checked: false,
          value: '',
          textContent: '',
          innerHTML: '',
          scrollTop: 0,
          selectionStart: 0,
          selectionEnd: 0,
          focused: false,
          focus() { this.focused = true; root.ownerDocument.activeElement = this; },
          select() {},
          setSelectionRange(s, e) { this.selectionStart = s; this.selectionEnd = e; },
          querySelector(sel) { return els.get(sel) || null; },
          querySelectorAll() { return []; },
        });
      }
      return els.get(key);
    };
    const slot = makeEl('[data-dock-categories-slot]');
    const panel = makeEl('[data-dock-categories-panel]');
    const summary = makeEl('[data-dock-category-summary]');
    const createBtn = makeEl('[data-dock-cat-op="create"]');
    const createInput = makeEl('[data-dock-category-new-input]');
    const feedback = makeEl('[data-dock-category-feedback]');
    const listWrap = makeEl('[data-dock-category-list-wrap]');
    const list = makeEl('[data-dock-category-list]');
    const editorEl = makeEl('[data-dock-category-editor]');
    const editorList = makeEl('[data-dock-category-editor-list]');
    const editorHeadTitle = makeEl('.dock-cat-editor-head strong');
    const editorRefresh = makeEl('[data-dock-cat-op="editor-refresh"]');
    const memberBox = makeEl('[data-dock-category-member-token="t1"]');
    listWrap.innerHTML = '<ul data-dock-category-list></ul>';
    editorEl.innerHTML = '<div data-dock-category-editor-list></div>';
    slot.innerHTML = '<div data-dock-categories-panel></div>';

    const root = {
      ownerDocument: {activeElement: null},
      querySelector(sel) { return els.get(sel) || null; },
      addEventListener(type, fn) { listeners.set(type, fn); },
      removeEventListener(type) { listeners.delete(type); },
      emit(type, event) { listeners.get(type)?.(event); },
      _els: {slot, panel, summary, createBtn, createInput, feedback, listWrap, list, editorEl, editorList, editorHeadTitle, editorRefresh, memberBox},
    };
    return root;
  };

  const root = createFakeElement();
  const commands = [];
  let state = {
    ...initialState(),
    dockStatus: 'idle',
    dock: {...initialState().dock, categoriesEnabled: true, categories: [{id: 'dev', title: '开发', count: 1}]},
    dockCategoryEditor: {id: 'dev', items: [{token: 't1', name: 'Code', member: true}]},
  };
  const mounted = mountDockCategories(root, {
    getState: () => state,
    onCommand: (...args) => commands.push(args),
  });
  mounted.sync();

  // Simulate user typing and scrolling.
  root._els.createInput.value = '正在输入的新分类';
  root._els.createInput.selectionStart = 3;
  root._els.createInput.selectionEnd = 5;
  root._els.list.scrollTop = 42;
  const beforeListHtml = root._els.listWrap.innerHTML;

  // Identical snapshot arrives: must NOT rebuild list or touch input/cursor/scroll.
  syncDockCategories(root, state);
  assert.equal(root._els.createInput.value, '正在输入的新分类');
  assert.equal(root._els.createInput.selectionStart, 3);
  assert.equal(root._els.createInput.selectionEnd, 5);
  assert.equal(root._els.list.scrollTop, 42);
  assert.equal(root._els.listWrap.innerHTML, beforeListHtml);

  // Open editor, simulate scroll, and receive an ordinary snapshot without categoryEditor.
  root.emit('click', {target: {closest: () => ({dataset: {dockCatOp: 'edit', dockCatId: 'dev'}, disabled: false})}});
  assert.deepEqual(commands, [['edit', 'dev']]);
  root._els.editorList.scrollTop = 64;
  root._els.memberBox.checked = true;
  const beforeEditorHtml = root._els.editorEl.innerHTML;

  // Checkbox toggled by host reply updates in-place without rebuilding editor DOM or losing scroll.
  state = {...state, dockCategoryEditor: {id: 'dev', items: [{token: 't1', name: 'Code', member: false}]}};
  syncDockCategories(root, state);
  assert.equal(root._els.editorEl.innerHTML, beforeEditorHtml);
  assert.equal(root._els.memberBox.checked, false);
  assert.equal(root._els.editorList.scrollTop, 64);

  // Delete confirmation asks before sending delete; cancel does not send.
  root.emit('click', {target: {closest: () => ({dataset: {dockCatOp: 'delete-ask', dockCatId: 'dev'}, disabled: false})}});
  assert.match(root._els.listWrap.innerHTML, /不会删除或改动任何应用与文件/);
  root.emit('click', {target: {closest: () => ({dataset: {dockCatOp: 'delete-cancel'}, disabled: false})}});
  assert.equal(commands.length, 1);

  root.emit('click', {target: {closest: () => ({dataset: {dockCatOp: 'delete-confirm', dockCatId: 'dev'}, disabled: false})}});
  assert.deepEqual(commands.at(-1), ['delete', 'dev']);

  // Create clears input only on saved acknowledgement, not on snapshot or error.
  root._els.createInput.value = ' 设计工具 ';
  root.emit('click', {target: {closest: () => ({dataset: {dockCatOp: 'create'}, disabled: false})}});
  assert.deepEqual(commands.at(-1), ['create', '设计工具']);
  syncDockCategories(root, {...state, dockStatus: 'saving'});
  assert.equal(root._els.createInput.value, ' 设计工具 ');
  syncDockCategories(root, {...state, dockStatus: 'saved'});
  assert.equal(root._els.createInput.value, '');

  mounted.dispose();
});
