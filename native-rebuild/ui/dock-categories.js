import {escapeHTML as h} from './dom.js';
import {t} from './localization.js';

export const maxDockCategories = 32;
export const maxDockCategoryTitleBytes = 80;
export const maxDockCategoryCount = 200;
export const maxDockCategoryEditorItems = 2048;
export const maxDockCategoryItemNameLength = 1024;
const compactThreshold = 6;
const compactVisibleCount = 5;

const categoryIdPattern = /^[A-Za-z0-9_-]{1,64}$/;
const categoryTokenPattern = /^[A-Za-z0-9_-]{1,32}$/;
const controlCharPattern = /[\u0000-\u001f\u007f-\u009f]/u;
const loneSurrogatePattern = /[\uD800-\uDBFF](?![\uDC00-\uDFFF])|(?<![\uD800-\uDBFF])[\uDC00-\uDFFF]/;
const utf8Encoder = new TextEncoder();

const exactKeys = (value, required) =>
  !!value && typeof value === 'object' && !Array.isArray(value) &&
  required.every(key => Object.hasOwn(value, key)) &&
  Object.keys(value).every(key => required.includes(key));

export const validCategoryId = id => typeof id === 'string' && categoryIdPattern.test(id);
export const validCategoryToken = token => typeof token === 'string' && categoryTokenPattern.test(token);

export function validCategoryTitle(title) {
  if (typeof title !== 'string' || !title.trim() || controlCharPattern.test(title) || loneSurrogatePattern.test(title))
    return false;
  const bytes = utf8Encoder.encode(title).length;
  return bytes >= 1 && bytes <= maxDockCategoryTitleBytes;
}

export function encodeCategoryTitleHex(raw) {
  if (typeof raw !== 'string') return null;
  const title = raw.trim();
  if (!validCategoryTitle(title)) return null;
  const bytes = utf8Encoder.encode(title);
  return Array.from(bytes, byte => byte.toString(16).padStart(2, '0')).join('');
}

export function validDockCategories(categories) {
  if (!Array.isArray(categories) || categories.length > maxDockCategories) return false;
  const ids = new Set();
  for (const item of categories) {
    if (!exactKeys(item, ['id', 'title', 'count']) ||
        !validCategoryId(item.id) || ids.has(item.id) ||
        !validCategoryTitle(item.title) ||
        !Number.isSafeInteger(item.count) || item.count < 0 || item.count > maxDockCategoryCount)
      return false;
    ids.add(item.id);
  }
  return true;
}

export function validDockCategoryEditor(editor) {
  if (!exactKeys(editor, ['id', 'items']) || !validCategoryId(editor.id) ||
      !Array.isArray(editor.items) || editor.items.length > maxDockCategoryEditorItems)
    return false;
  const tokens = new Set();
  for (const item of editor.items) {
    if (!exactKeys(item, ['token', 'name', 'member']) ||
        !validCategoryToken(item.token) || tokens.has(item.token) ||
        typeof item.name !== 'string' || item.name.length > maxDockCategoryItemNameLength ||
        typeof item.member !== 'boolean')
      return false;
    tokens.add(item.token);
  }
  return true;
}

export function encodeDockCategoryCommand(args) {
  if (!Array.isArray(args) || args.length < 2 || typeof args[0] !== 'string') return null;
  const [op, first, second] = args;
  if (op === 'create' && args.length === 2) {
    const hex = encodeCategoryTitleHex(first);
    return hex ? ['dock', 'category', 'create', hex] : null;
  }
  if (op === 'rename' && args.length === 3) {
    if (!validCategoryId(first)) return null;
    const hex = encodeCategoryTitleHex(second);
    return hex ? ['dock', 'category', 'rename', first, hex] : null;
  }
  if (['delete', 'up', 'down', 'edit'].includes(op) && args.length === 2) {
    return validCategoryId(first) ? ['dock', 'category', op, first] : null;
  }
  if (['add', 'remove'].includes(op) && args.length === 3) {
    return validCategoryId(first) && validCategoryToken(second)
      ? ['dock', 'category', op, first, second]
      : null;
  }
  return null;
}

const uiStateByRoot = new WeakMap();
const getUiState = root => {
  let entry = uiStateByRoot.get(root);
  if (!entry) {
    entry = {
      expanded: false,
      renamingId: null,
      renameDraft: '',
      confirmDeleteId: null,
      editorOpenId: null,
      feedback: '',
      pending: null,
      listSig: '',
      editorSig: '',
      editorListSig: '',
    };
    uiStateByRoot.set(root, entry);
  }
  return entry;
};

const isBusy = state => ['loading', 'saving'].includes(state.dockStatus);
const categoriesSignature = categories =>
  categories.map(item => `${item.id}\0${item.title}\0${item.count}`).join('\n');
const editorItemsSignature = items =>
  items.map(item => `${item.token}\0${item.name}\0${item.member ? 1 : 0}`).join('\n');

function categoryErrorText(state, ui) {
  if (ui.feedback) return ui.feedback;
  if (state.dockStatus === 'error' && state.dockError === 'category')
    return t('分类名称重复或无效，或列表已更新，请刷新后重试。', 'Category name is invalid or already exists, or the list changed. Refresh and try again.');
  return '';
}

function validateLocalTitle(raw) {
  const title = typeof raw === 'string' ? raw.trim() : '';
  if (!title) return {error: t('请输入分类名称。', 'Enter a category name.')};
  if (controlCharPattern.test(title) || loneSurrogatePattern.test(title))
    return {error: t('分类名称不能包含控制字符或无效字符。', 'Category name cannot contain control or invalid characters.')};
  if (utf8Encoder.encode(title).length > maxDockCategoryTitleBytes)
    return {error: t('分类名称过长（最多 80 UTF-8 字节）。', 'Category name is too long (max 80 UTF-8 bytes).')};
  return {title};
}

function renderListItems(categories, ui, disabled) {
  if (!categories.length) {
    return `<p class="dock-cat-empty" data-dock-category-empty>${h(t(
      '在上方输入名称创建分类。然后在应用网格中右键选择分类，或将应用拖到分类标签上。',
      'No custom categories yet. Create one above. You can also right-click an item in Apps or drag it onto a category label.',
    ))}</p>`;
  }
  const hasActiveTarget = ui.renamingId || ui.confirmDeleteId || ui.editorOpenId;
  const shouldCompact = categories.length > compactThreshold && !ui.expanded && !hasActiveTarget;
  const visible = shouldCompact ? categories.slice(0, compactVisibleCount) : categories;
  const hiddenCount = categories.length - visible.length;
  const rows = visible.map((cat, idx) => {
    const isFirst = idx === 0;
    const isLast = idx === categories.length - 1;
    const renaming = ui.renamingId === cat.id;
    const confirming = ui.confirmDeleteId === cat.id;
    const editing = ui.editorOpenId === cat.id;
    const countText = t(`${cat.count} 项`, `${cat.count}`);
    const titlePart = renaming
      ? `<div class="dock-cat-rename">
          <input type="text" class="dock-cat-input" data-dock-category-rename-input="${h(cat.id)}"
            value="${h(ui.renamingId === cat.id ? ui.renameDraft : cat.title)}" aria-label="${h(t('重命名分类', 'Rename category'))}" />
          <button type="button" class="dock-cat-btn is-primary" data-dock-cat-op="rename-save" data-dock-cat-id="${h(cat.id)}" ${disabled ? 'disabled' : ''}>${t('保存', 'Save')}</button>
          <button type="button" class="dock-cat-btn" data-dock-cat-op="rename-cancel" data-dock-cat-id="${h(cat.id)}">${t('取消', 'Cancel')}</button>
        </div>`
      : `<div class="dock-cat-info">
          <span class="dock-cat-title">${h(cat.title)}</span>
          <span class="dock-cat-count" data-dock-category-count="${h(cat.id)}">${h(countText)}</span>
        </div>`;
    const confirmPart = confirming
      ? `<div class="dock-cat-confirm" role="alertdialog" aria-label="${h(t('确认删除分类', 'Confirm delete category'))}">
          <p>${h(t(
            `确定删除「${cat.title}」吗？仅移除分类标签，不会删除或改动任何应用与文件。`,
            `Delete "${cat.title}"? This only removes the category label. Apps and files are kept.`,
          ))}</p>
          <div class="dock-cat-confirm-actions">
            <button type="button" class="dock-cat-btn is-danger" data-dock-cat-op="delete-confirm" data-dock-cat-id="${h(cat.id)}" ${disabled ? 'disabled' : ''}>${t('确认删除', 'Confirm delete')}</button>
            <button type="button" class="dock-cat-btn" data-dock-cat-op="delete-cancel" data-dock-cat-id="${h(cat.id)}">${t('取消', 'Cancel')}</button>
          </div>
        </div>`
      : '';
    return `<li class="dock-cat-row${editing ? ' is-editing' : ''}" data-dock-category-row="${h(cat.id)}">
      <div class="dock-cat-row-main">
        ${titlePart}
        <div class="dock-cat-actions">
          <button type="button" class="dock-cat-btn" data-dock-cat-op="up" data-dock-cat-id="${h(cat.id)}" aria-label="${h(t(`上移 ${cat.title}`, `Move ${cat.title} up`))}" ${disabled || isFirst ? 'disabled' : ''}>${t('上移', 'Up')}</button>
          <button type="button" class="dock-cat-btn" data-dock-cat-op="down" data-dock-cat-id="${h(cat.id)}" aria-label="${h(t(`下移 ${cat.title}`, `Move ${cat.title} down`))}" ${disabled || isLast ? 'disabled' : ''}>${t('下移', 'Down')}</button>
          <button type="button" class="dock-cat-btn" data-dock-cat-op="edit" data-dock-cat-id="${h(cat.id)}" aria-pressed="${editing}" ${disabled ? 'disabled' : ''}>${editing ? t('收起成员', 'Hide') : t('成员', 'Members')}</button>
          <button type="button" class="dock-cat-btn" data-dock-cat-op="rename-start" data-dock-cat-id="${h(cat.id)}" ${disabled || renaming ? 'disabled' : ''}>${t('改名', 'Rename')}</button>
          <button type="button" class="dock-cat-btn is-danger-outline" data-dock-cat-op="delete-ask" data-dock-cat-id="${h(cat.id)}" ${disabled || confirming ? 'disabled' : ''}>${t('删除', 'Delete')}</button>
        </div>
      </div>
      ${confirmPart}
    </li>`;
  }).join('');
  const toggleBtn = categories.length > compactThreshold
    ? `<button type="button" class="dock-cat-expand" data-dock-cat-op="toggle-expand" aria-expanded="${!shouldCompact}">${shouldCompact
        ? h(t(`展开其余 ${hiddenCount} 个分类`, `Show ${hiddenCount} more`))
        : h(t('收起分类列表', 'Collapse list'))}</button>`
    : '';
  return `<ul class="dock-cat-list${categories.length > compactThreshold && !shouldCompact ? ' is-scrollable' : ''}" data-dock-category-list>${rows}</ul>${toggleBtn}`;
}

function renderEditorInner(categories, editor, ui, disabled) {
  if (!ui.editorOpenId) return '';
  const cat = categories.find(item => item.id === ui.editorOpenId);
  if (!cat) return '';
  const matching = editor && editor.id === ui.editorOpenId ? editor : null;
  const header = `<div class="dock-cat-editor-head">
    <strong>${h(t(`管理「${cat.title}」成员`, `Members in "${cat.title}"`))}</strong>
    <div class="dock-cat-editor-head-actions">
      <button type="button" class="dock-cat-btn" data-dock-cat-op="editor-refresh" data-dock-cat-id="${h(cat.id)}" ${disabled ? 'disabled' : ''}>${t('刷新', 'Refresh')}</button>
      <button type="button" class="dock-cat-btn" data-dock-cat-op="editor-close">${t('关闭', 'Close')}</button>
    </div>
  </div>`;
  if (!matching) {
    return `${header}<p class="dock-cat-empty">${h(t('正在读取可选项目…', 'Loading selectable items…'))}</p>`;
  }
  if (!matching.items.length) {
    return `${header}<p class="dock-cat-empty">${h(t('当前应用网格中没有可添加的项目。', 'No selectable items in Apps right now.'))}</p>`;
  }
  const items = matching.items.map(item =>
    `<label class="dock-cat-member" data-dock-category-member="${h(item.token)}">
      <input type="checkbox" data-dock-category-member-token="${h(item.token)}" ${item.member ? 'checked' : ''} ${disabled ? 'disabled' : ''} />
      <span>${h(item.name)}</span>
    </label>`,
  ).join('');
  return `${header}<div class="dock-cat-editor-list" data-dock-category-editor-list>${items}</div>`;
}

function buildPanelMarkup(state, ui) {
  const categories = state.dock.categories ?? [];
  const disabled = isBusy(state);
  const full = categories.length >= maxDockCategories;
  const feedback = categoryErrorText(state, ui);
  return `<div class="dock-categories" data-dock-categories-panel>
    <div class="dock-cat-header">
      <span class="dock-cat-summary" data-dock-category-summary>${h(t(`已创建 ${categories.length} / ${maxDockCategories} 个分类`, `${categories.length} / ${maxDockCategories} categories`))}</span>
      <span class="dock-cat-hint">${h(t('同一应用可加入多个分类。关闭后保留分类。', 'Apps can belong to multiple categories. Turning this off keeps your categories.'))}</span>
    </div>
    <div class="dock-cat-create">
      <input type="text" class="dock-cat-input" data-dock-category-new-input
        placeholder="${h(t('输入新分类名称（如：开发工具）', 'New category name (e.g. Dev Tools)'))}"
        aria-label="${h(t('新分类名称', 'New category name'))}" />
      <button type="button" class="dock-cat-btn is-primary" data-dock-cat-op="create" ${disabled || full ? 'disabled' : ''}>${t('新增分类', 'Add category')}</button>
    </div>
    <p class="dock-cat-feedback" data-dock-category-feedback role="alert" ${feedback ? '' : 'hidden'}>${h(feedback)}</p>
    <div data-dock-category-list-wrap>${renderListItems(categories, ui, disabled)}</div>
    <div class="dock-cat-editor" data-dock-category-editor${ui.editorOpenId ? '' : ' hidden'}>${renderEditorInner(categories, state.dockCategoryEditor, ui, disabled)}</div>
  </div>`;
}

export function dockCategoriesSection(state) {
  const enabled = state.dock.categoriesEnabled ?? false;
  if (!enabled) return '<div class="dock-categories-slot" data-dock-categories-slot hidden></div>';
  return `<div class="dock-categories-slot" data-dock-categories-slot>${buildPanelMarkup(state, {
    expanded: false,
    renamingId: null,
    renameDraft: '',
    confirmDeleteId: null,
    editorOpenId: null,
    feedback: '',
    pending: null,
  })}</div>`;
}

function patchEditor(editorEl, state, ui, disabled) {
  const categories = state.dock.categories ?? [];
  const cat = ui.editorOpenId ? categories.find(item => item.id === ui.editorOpenId) : null;
  if (!cat) {
    ui.editorOpenId = null;
    ui.editorSig = '';
    ui.editorListSig = '';
    editorEl.hidden = true;
    editorEl.innerHTML = '';
    return;
  }
  editorEl.hidden = false;
  const editor = state.dockCategoryEditor && state.dockCategoryEditor.id === cat.id
    ? state.dockCategoryEditor
    : null;
  const listSig = editor ? editor.items.map(item => `${item.token}\0${item.name}`).join('\n') : '';
  const fullSig = `${cat.id}\0${cat.title}\0${disabled ? 1 : 0}\0${editor ? editorItemsSignature(editor.items) : 'loading'}`;
  if (fullSig === ui.editorSig) return;
  const existingList = editorEl.querySelector('[data-dock-category-editor-list]');
  // Update checkboxes in place when only member flags or busy state changed,
  // preserving scroll position and focus.
  if (editor && existingList && listSig === ui.editorListSig) {
    const titleEl = editorEl.querySelector('.dock-cat-editor-head strong');
    const wantTitle = t(`管理「${cat.title}」成员`, `Members in "${cat.title}"`);
    if (titleEl && titleEl.textContent !== wantTitle) titleEl.textContent = wantTitle;
    const refreshBtn = editorEl.querySelector('[data-dock-cat-op="editor-refresh"]');
    if (refreshBtn) refreshBtn.disabled = disabled;
    for (const item of editor.items) {
      const box = existingList.querySelector(`[data-dock-category-member-token="${item.token}"]`);
      if (box) {
        if (box.checked !== item.member) box.checked = item.member;
        box.disabled = disabled;
      }
    }
    ui.editorSig = fullSig;
    return;
  }
  const prevScroll = existingList ? existingList.scrollTop : 0;
  editorEl.innerHTML = renderEditorInner(categories, editor, ui, disabled);
  const nextList = editorEl.querySelector('[data-dock-category-editor-list]');
  if (nextList && prevScroll > 0) nextList.scrollTop = prevScroll;
  ui.editorSig = fullSig;
  ui.editorListSig = listSig;
}

export function syncDockCategories(root, state) {
  const slot = root.querySelector('[data-dock-categories-slot]');
  if (!slot) return;
  const ui = getUiState(root);
  const enabled = state.dock.categoriesEnabled ?? false;
  if (!enabled) {
    ui.renamingId = null;
    ui.renameDraft = '';
    ui.confirmDeleteId = null;
    ui.editorOpenId = null;
    ui.feedback = '';
    ui.pending = null;
    ui.listSig = '';
    ui.editorSig = '';
    ui.editorListSig = '';
    if (!slot.hidden || slot.innerHTML !== '') {
      slot.hidden = true;
      slot.innerHTML = '';
    }
    return;
  }
  const categories = state.dock.categories ?? [];
  const disabled = isBusy(state);
  if (state.dockStatus === 'saved' && ui.pending) {
    if (ui.pending.op === 'create') {
      const input = slot.querySelector('[data-dock-category-new-input]');
      if (input) input.value = '';
      ui.feedback = '';
    } else if (ui.pending.op === 'rename' && ui.renamingId === ui.pending.id) {
      ui.renamingId = null;
      ui.renameDraft = '';
      ui.feedback = '';
    } else if (ui.pending.op === 'delete' && ui.confirmDeleteId === ui.pending.id) {
      ui.confirmDeleteId = null;
      ui.feedback = '';
    }
    ui.pending = null;
  } else if (['error', 'unavailable'].includes(state.dockStatus) && ui.pending) {
    ui.pending = null;
  }
  if (ui.renamingId && !categories.some(item => item.id === ui.renamingId)) {
    ui.renamingId = null;
    ui.renameDraft = '';
  }
  if (ui.confirmDeleteId && !categories.some(item => item.id === ui.confirmDeleteId)) {
    ui.confirmDeleteId = null;
  }
  if (ui.editorOpenId && !categories.some(item => item.id === ui.editorOpenId)) {
    ui.editorOpenId = null;
  }

  slot.hidden = false;
  if (!slot.querySelector('[data-dock-categories-panel]')) {
    slot.innerHTML = buildPanelMarkup(state, ui);
    ui.listSig = '';
    ui.editorSig = '';
    ui.editorListSig = '';
  }
  const summary = slot.querySelector('[data-dock-category-summary]');
  const wantSummary = t(`已创建 ${categories.length} / ${maxDockCategories} 个分类`, `${categories.length} / ${maxDockCategories} categories`);
  if (summary && summary.textContent !== wantSummary) summary.textContent = wantSummary;
  const createBtn = slot.querySelector('[data-dock-cat-op="create"]');
  if (createBtn) createBtn.disabled = disabled || categories.length >= maxDockCategories;
  const feedbackEl = slot.querySelector('[data-dock-category-feedback]');
  const feedback = categoryErrorText(state, ui);
  if (feedbackEl) {
    if (feedbackEl.textContent !== feedback) feedbackEl.textContent = feedback;
    feedbackEl.hidden = !feedback;
  }
  const listWrap = slot.querySelector('[data-dock-category-list-wrap]');
  const nextListSig = `${categoriesSignature(categories)}\0${disabled ? 1 : 0}\0${ui.expanded ? 1 : 0}\0${ui.renamingId || ''}\0${ui.confirmDeleteId || ''}\0${ui.editorOpenId || ''}`;
  if (listWrap && nextListSig !== ui.listSig) {
    const prevList = listWrap.querySelector('[data-dock-category-list]');
    const prevScroll = prevList ? prevList.scrollTop : 0;
    const prevRenameInput = ui.renamingId ? listWrap.querySelector(`[data-dock-category-rename-input="${ui.renamingId}"]`) : null;
    const keepRename = prevRenameInput ? {
      value: prevRenameInput.value,
      start: prevRenameInput.selectionStart,
      end: prevRenameInput.selectionEnd,
      focused: root.ownerDocument?.activeElement === prevRenameInput,
    } : null;
    listWrap.innerHTML = renderListItems(categories, ui, disabled);
    const nextList = listWrap.querySelector('[data-dock-category-list]');
    if (nextList && prevScroll > 0) nextList.scrollTop = prevScroll;
    if (keepRename) {
      const nextInput = listWrap.querySelector(`[data-dock-category-rename-input="${ui.renamingId}"]`);
      if (nextInput) {
        nextInput.value = keepRename.value;
        if (keepRename.focused) {
          nextInput.focus();
          try { nextInput.setSelectionRange(keepRename.start, keepRename.end); } catch {}
        }
      }
    }
    ui.listSig = nextListSig;
  }
  const editorEl = slot.querySelector('[data-dock-category-editor]');
  if (editorEl) patchEditor(editorEl, state, ui, disabled);
}

export function mountDockCategories(root, {getState, onCommand}) {
  const ui = getUiState(root);
  const submitCreate = () => {
    const state = getState();
    if (isBusy(state) || !(state.dock.categoriesEnabled ?? false)) return;
    const input = root.querySelector('[data-dock-category-new-input]');
    if (!input) return;
    const check = validateLocalTitle(input.value);
    if (check.error) {
      ui.feedback = check.error;
      syncDockCategories(root, state);
      input.focus();
      return;
    }
    ui.feedback = '';
    // A prior "saved" state must not acknowledge the new request. Wait
    // for the host response before clearing the user's input.
    ui.pending = {op: 'create'};
    onCommand('create', check.title);
  };
  const submitRename = id => {
    const state = getState();
    if (isBusy(state) || !validCategoryId(id)) return;
    const cat = (state.dock.categories ?? []).find(item => item.id === id);
    const input = root.querySelector(`[data-dock-category-rename-input="${id}"]`);
    if (!cat || !input) return;
    const check = validateLocalTitle(input.value);
    if (check.error) {
      ui.feedback = check.error;
      ui.renameDraft = input.value;
      syncDockCategories(root, state);
      root.querySelector(`[data-dock-category-rename-input="${id}"]`)?.focus();
      return;
    }
    ui.feedback = '';
    if (check.title === cat.title) {
      ui.renamingId = null;
      ui.renameDraft = '';
      syncDockCategories(root, state);
      return;
    }
    ui.renameDraft = check.title;
    ui.pending = {op: 'rename', id};
    onCommand('rename', id, check.title);
  };
  const click = event => {
    const btn = event.target?.closest?.('[data-dock-cat-op]');
    if (!btn || btn.disabled) return;
    const state = getState();
    const op = btn.dataset.dockCatOp;
    const id = btn.dataset.dockCatId || '';
    if (op === 'create') { submitCreate(); return; }
    if (op === 'toggle-expand') {
      ui.expanded = !ui.expanded;
      syncDockCategories(root, state);
      return;
    }
    if (op === 'rename-start' && validCategoryId(id)) {
      const cat = (state.dock.categories ?? []).find(item => item.id === id);
      if (!cat) return;
      ui.renamingId = id;
      ui.renameDraft = cat.title;
      ui.confirmDeleteId = null;
      ui.feedback = '';
      syncDockCategories(root, state);
      const input = root.querySelector(`[data-dock-category-rename-input="${id}"]`);
      if (input) { input.focus(); input.select?.(); }
      return;
    }
    if (op === 'rename-cancel') {
      const prevId = ui.renamingId;
      ui.renamingId = null;
      ui.renameDraft = '';
      ui.feedback = '';
      syncDockCategories(root, state);
      if (prevId) root.querySelector(`[data-dock-cat-op="rename-start"][data-dock-cat-id="${prevId}"]`)?.focus();
      return;
    }
    if (op === 'rename-save' && validCategoryId(id)) { submitRename(id); return; }
    if (op === 'delete-ask' && validCategoryId(id)) {
      ui.confirmDeleteId = id;
      ui.renamingId = null;
      ui.renameDraft = '';
      ui.feedback = '';
      syncDockCategories(root, state);
      return;
    }
    if (op === 'delete-cancel') {
      ui.confirmDeleteId = null;
      syncDockCategories(root, state);
      return;
    }
    if (op === 'delete-confirm' && validCategoryId(id) && !isBusy(state)) {
      ui.feedback = '';
      ui.pending = {op: 'delete', id};
      onCommand('delete', id);
      return;
    }
    if ((op === 'up' || op === 'down') && validCategoryId(id) && !isBusy(state)) {
      ui.feedback = '';
      onCommand(op, id);
      return;
    }
    if (op === 'edit' && validCategoryId(id) && !isBusy(state)) {
      ui.feedback = '';
      if (ui.editorOpenId === id) {
        ui.editorOpenId = null;
        syncDockCategories(root, state);
      } else {
        ui.editorOpenId = id;
        ui.editorSig = '';
        ui.editorListSig = '';
        syncDockCategories(root, state);
        onCommand('edit', id);
      }
      return;
    }
    if (op === 'editor-refresh' && validCategoryId(id) && !isBusy(state)) {
      ui.feedback = '';
      onCommand('edit', id);
      return;
    }
    if (op === 'editor-close') {
      ui.editorOpenId = null;
      syncDockCategories(root, state);
    }
  };
  const input = event => {
    const target = event.target;
    if (target?.matches?.('[data-dock-category-new-input]')) {
      if (ui.feedback) {
        ui.feedback = '';
        const el = root.querySelector('[data-dock-category-feedback]');
        if (el) { el.textContent = ''; el.hidden = true; }
      }
    } else if (target?.matches?.('[data-dock-category-rename-input]')) {
      ui.renameDraft = target.value;
      if (ui.feedback) {
        ui.feedback = '';
        const el = root.querySelector('[data-dock-category-feedback]');
        if (el) { el.textContent = ''; el.hidden = true; }
      }
    }
  };
  const keydown = event => {
    if (event.isComposing || event.keyCode === 229) return;
    if (event.target?.matches?.('[data-dock-category-new-input]') && event.key === 'Enter') {
      event.preventDefault();
      submitCreate();
    } else if (event.target?.matches?.('[data-dock-category-rename-input]')) {
      const id = event.target.dataset.dockCategoryRenameInput;
      if (event.key === 'Enter') {
        event.preventDefault();
        submitRename(id);
      } else if (event.key === 'Escape') {
        event.preventDefault();
        ui.renamingId = null;
        ui.renameDraft = '';
        ui.feedback = '';
        syncDockCategories(root, getState());
        root.querySelector(`[data-dock-cat-op="rename-start"][data-dock-cat-id="${id}"]`)?.focus();
      }
    }
  };
  const change = event => {
    const box = event.target;
    if (!box?.matches?.('[data-dock-category-member-token]')) return;
    const state = getState();
    const token = box.dataset.dockCategoryMemberToken;
    const editor = state.dockCategoryEditor;
    if (isBusy(state) || !ui.editorOpenId || !editor || editor.id !== ui.editorOpenId || !validCategoryToken(token)) {
      const current = editor?.items?.find(item => item.token === token);
      if (current) box.checked = current.member;
      return;
    }
    ui.feedback = '';
    onCommand(box.checked ? 'add' : 'remove', ui.editorOpenId, token);
  };
  root.addEventListener('click', click);
  root.addEventListener('input', input);
  root.addEventListener('keydown', keydown);
  root.addEventListener('change', change);
  return {
    sync() { syncDockCategories(root, getState()); },
    dispose() {
      root.removeEventListener('click', click);
      root.removeEventListener('input', input);
      root.removeEventListener('keydown', keydown);
      root.removeEventListener('change', change);
      uiStateByRoot.delete(root);
    },
  };
}
