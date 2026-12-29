import {getLanguage, t} from './localization.js';
import {resultMarkup, searchSettings} from './settings-index.js';

const inputSelector = '.ModuleSearch .SearchInput';
const blocked = doc => doc.querySelector(
  '[data-hotkey-capture].is-capturing,[data-dock-summon-shortcut][aria-pressed="true"],' +
  '[aria-modal="true"]:not([hidden]),[data-settings-choice-popup="time"],dialog[open],[data-taskbar-transparency-prompt]'
);
const editing = element => element?.matches?.(
  '[contenteditable="true"],textarea,input:not([type="range"],[type="checkbox"],.SearchInput)'
);

export function mountSettingsSearch(root, navigate, openSetting, cancelPending) {
  const doc = root.ownerDocument;
  const input = () => root.querySelector(inputSelector);
  const list = () => root.querySelector('#settings-matches');
  let composing = false, active = -1, previous = null;
  const clear = () => {
    root.querySelector('.SearchClear').hidden = !input().value;
  };
  function close() {
    active = -1;
    list().hidden = true;
    list().replaceChildren();
    input().removeAttribute('aria-activedescendant');
    input().setAttribute('aria-expanded', 'false');
    root.querySelector('.hd-search-status').textContent = '';
  }
  function select(index) {
    const rows = list().querySelectorAll('[role="option"]');
    if (!rows.length) return;
    active = (index + rows.length) % rows.length;
    rows.forEach((node, i) => node.setAttribute('aria-selected', String(i === active)));
    input().setAttribute('aria-activedescendant', rows[active].id);
    rows[active].scrollIntoView?.({block: 'nearest'});
  }
  function refresh() {
    clear();
    cancelPending();
    const query = input().value.trim();
    if (!query || composing) return close();
    const results = searchSettings(query, {}, {locale: getLanguage()});
    const count = results.length;
    const status = count ? t(`找到 ${count} 项设置`, `${count} settings found`) : t('没有匹配的设置', 'No matching settings');
    const options = results.slice(0, 8).map((item, i) =>
      `<button type="button" tabindex="-1" role="option" id="match-${i}" data-setting-link="${item.id}">${resultMarkup(item)}</button>`);
    options.push(`<button type="button" tabindex="-1" role="option" id="match-all" data-search-all>${count ? t(`查看全部 · ${count}`, `See all · ${count}`) : t('没有匹配的设置，搜索模块和组件', 'No settings found. Search modules and widgets')}</button>`);
    list().innerHTML = options.join('');
    list().hidden = false;
    input().setAttribute('aria-expanded', 'true');
    root.querySelector('.hd-search-status').textContent = status;
    select(0);
  }
  function submit() {
    const query = input().value.trim();
    if (query && !composing) navigate({view: 'search', query});
  }
  function keydown(event) {
    if (event.defaultPrevented || event.isComposing || composing || event.keyCode === 229) return;
    if (event.ctrlKey && !event.shiftKey && !event.altKey && !event.metaKey && event.key?.toLowerCase() === 'k') {
      if (blocked(doc) || editing(doc.activeElement)) return;
      event.preventDefault();
      if (doc.activeElement !== input()) previous = doc.activeElement;
      input().focus();
      input().select();
      refresh();
      return;
    }
    if (event.target !== input()) return;
    if (event.key === 'Escape') {
      event.preventDefault();
      close();
      if (previous?.isConnected) previous.focus({preventScroll: true});
      else input().blur();
    } else if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
      event.preventDefault();
      if (list().hidden) refresh();
      else select(active + (event.key === 'ArrowDown' ? 1 : -1));
    } else if (event.key === 'Enter') {
      event.preventDefault();
      const id = list().querySelector('[aria-selected="true"]')?.dataset.settingLink;
      if (id) openSetting(id);
      else submit();
    }
  }
  const controller = new doc.defaultView.AbortController();
  const options = {signal: controller.signal};
  doc.addEventListener('keydown', keydown, options);
  root.addEventListener('compositionstart', event => {
    if (event.target === input()) { composing = true; close(); }
  }, options);
  root.addEventListener('compositionend', event => {
    if (event.target === input()) { composing = false; refresh(); }
  }, options);
  root.addEventListener('input', event => {
    if (event.target === input() && !event.isComposing) refresh();
  }, options);
  root.addEventListener('focusin', event => {
    if (event.target === input()) refresh();
  }, options);
  root.addEventListener('focusout', event => {
    if (event.target.closest('.ModuleSearch') && !event.relatedTarget?.closest?.('.ModuleSearch')) close();
  }, options);
  root.addEventListener('mousedown', event => {
    if (event.target.closest('#settings-matches')) event.preventDefault();
  }, options);
  root.addEventListener('click', event => {
    if (event.target.closest('[data-search-all]')) submit();
    if (event.target.closest('.SearchClear')) {
      input().value = '';
      input().focus();
      refresh();
    }
  }, options);
  root.addEventListener('submit', event => {
    if (!event.target.matches('.ModuleSearch')) return;
    event.preventDefault();
    submit();
  }, options);
  return {
    close,
    restore(query) {input().value = query; clear();},
    dispose() {controller.abort();},
  };
}

const visible = element => element && !element.closest('[hidden],[inert]');
const disabled = element => element.matches(':disabled,[aria-disabled="true"]');
function control(root, selector) {
  if (!selector) return null;
  const candidates = [...root.querySelectorAll(selector)];
  const source = candidates.find(el => visible(el) && el.matches('[aria-pressed="true"]')) ||
    candidates.find(visible) || candidates[0];
  return source?.hasAttribute('data-settings-choice-source') ? source.nextElementSibling : source;
}

// Called after the renderer and control proxies have synchronized. Only open
// presentation UI. Never synthesize an input, change or preference click.
export function focusSetting(root, entry, hint = '') {
  const {target, prerequisite} = entry;
  const disclosure = root.querySelector(target.selector)?.closest('.hd-material-details');
  if (disclosure) disclosure.open = true;
  if (target.glassTab) {
    const tab = root.querySelector(`[data-glass-tab="${target.glassTab}"]`);
    if (visible(tab) && tab.getAttribute('aria-selected') !== 'true') tab.click();
  }
  let node = control(root, target.selector);
  const panel = node?.closest('[data-island-notification-panel]');
  if (panel?.hidden) {
    const button = root.querySelector(`[aria-controls="${panel.id}"]`);
    if (button && !disabled(button)) button.click();
  }
  if (!visible(node)) {
    node = control(root, prerequisite);
    hint ||= t('此项当前不可用，请先检查这里的设置。', 'This option is unavailable. Check this setting first.');
  }
  if (!visible(node)) return;
  for (let details = node.closest('details'); details; details = details.parentElement?.closest('details')) details.open = true;
  if (disabled(node)) {
    if (entry.id === 'dock.embedTrayInControlCenter' || entry.id === 'dock.showNotificationArea')
      hint ||= root.querySelector('[data-tray-explanation]')?.textContent;
    hint ||= t('此项当前不可用。', 'This option is currently unavailable.');
    node = node.closest('.setting-row,.in-row-shell,.hd-card,.application-settings__field,.settings-group') || node.parentElement;
  }
  if (hint) {
    const explanation = root.ownerDocument.createElement('p');
    explanation.className = 'hd-target-hint';
    explanation.textContent = entry.label[getLanguage()] + ' · ' + hint;
    const row = node.closest('.setting-row,.in-row-shell,.hd-card,.application-settings__field,.settings-group') || node;
    row.before(explanation);
    if (node.tabIndex < 0 || !node.matches('input,select,button')) node = explanation;
    node.addEventListener('blur', () => explanation.remove(), {once: true});
  }
  if (node.tabIndex < 0 && !node.matches('input,select,button')) node.tabIndex = -1;
  const reduced = root.ownerDocument.defaultView.matchMedia?.('(prefers-reduced-motion: reduce)')?.matches;
  node.focus({preventScroll: true});
  node.scrollIntoView?.({block: 'center', inline: 'nearest', behavior: reduced ? 'instant' : 'smooth'});
  node.classList.add('hd-search-target');
  root.ownerDocument.defaultView.setTimeout(() => node.classList.remove('hd-search-target'), 1500);
}
