import { createBridge } from "./bridge.js";
import { prepareInitialView } from "./startup.js";
import {mountSettingsSelect} from './settings-frame.js';
import {mountSettingsChoice} from './settings-choice.js';
import {mountSettingsRanges} from './settings-range.js';
import {mountInteractionMotion} from './interaction-motion.js';
import {
  initialState,
  settingsRoute,
  reduce,
  createClockPreviewTimer,
  createVisibilityCleanup,
} from "./state.js";
import { mountTitlebar } from "./titlebar.js";
import {
  catalog, workspaceShell, syncWorkspace,
  syncMusicDesktopControls,
  search,
  unavailablePage,
} from "./pages.js";
import {updateClockPreview} from './clock.js';
import {mountDockSummonShortcut,syncDockControls} from './dock.js';
import {mountDockCategories} from './dock-categories.js';
import {islandStatus,syncIslandControls,validIslandHoverDelay,previewIslandHoverDelay} from './dynamic-island.js';
import {createComponentSettingsController} from './component-settings.js';
import {createComponentSettingsCommands} from './component-settings-commands.js';
import {taskbarHidingBlockedByTransparency,taskbarResetBlockedByTransparency} from './system-feature-state.js';
import {closeTaskbarTransparencyPrompt,showTaskbarTransparencyPrompt} from './taskbar.js';
import {mountOrganizerTitleEditor} from './organizer.js';
import {mountDeviceBatteryControls} from './device-battery.js';
import {islandStyleWidgets} from './island-styles.js';
import {mountExpandedWidgetPicker} from './expanded-widgets.js';
import {mountTodoBoards} from './todo-board.js';
import {mountIslandNotifications,syncIslandNotifications} from './island-notifications.js';
import {showWhatsNewIfNeeded, closeWhatsNew} from './whats-new.js';
import {mountGlassSettings} from './glass-settings.js';
import { modules, widgets, localizedItem } from "./catalog.js";
import { isWindowDragTarget, isWindowMaximizeBarTarget } from "./window-interaction.js";
import {createMusicDesktop,musicDesktopPage,syncMusicDesktopSettings} from './music-desktop.js';
import { mountApplicationSettings } from "./application-settings.js";
import { createNoticeController } from "./notice.js";
import { setLanguage, t } from "./localization.js";
import { createThemeController } from "./halodesk-theme.js";

import {settingById} from './settings-index.js';
import {mountSettingsSearch, focusSetting} from './settings-search.js';

const bridge = createBridge();
let state = initialState(),
  musicDesktopState = {enabled:false,pending:false},
  unavailableTitle = "",
  tab = "settings",
  applicationSettingsSection = "general",
  pillar = "overview",
  workspaceTab = "overview",
  widgetFilter = "all",
  lastRenderedView = "",
  lastRenderedTab = "",
  windowAnimTimer = 0,
  initialized = false;
const content = document.querySelector("#content"),
  app = document.querySelector("#app"),
  notice = document.querySelector("#notice");
content.innerHTML = workspaceShell();
const pageHost = content.querySelector(".hd-page");
const mountResizeHandles = () => {
  if (!app || app.querySelector(".hd-resize-handles")) return;
  const wrap = document.createElement("div");
  wrap.className = "hd-resize-handles";
  wrap.setAttribute("aria-hidden", "true");
  for (const edge of ["n", "s", "e", "w", "nw", "ne", "sw", "se"]) {
    const handle = document.createElement("div");
    handle.dataset.resizeEdge = edge;
    wrap.appendChild(handle);
  }
  wrap.addEventListener("pointerdown", (event) => {
    const edge = event.target?.dataset?.resizeEdge;
    if (event.button !== 0 || !edge || state.fullscreen) return;
    if (bridge.resize(edge)) event.preventDefault();
  });
  app.appendChild(wrap);
};
mountResizeHandles();
const triggerWindowOpenAnimation = () => {
  const rootEl = document.documentElement;
  if (!rootEl) return;
  clearTimeout(windowAnimTimer);
  rootEl.classList.remove("hd-window-closing", "hd-window-opening");
  if (window.matchMedia?.("(prefers-reduced-motion: reduce)")?.matches) return;
  void rootEl.offsetWidth;
  rootEl.classList.add("hd-window-opening");
  windowAnimTimer = setTimeout(() => rootEl.classList.remove("hd-window-opening"), 200);
};
const theme = createThemeController({
  doc: document,
  win: window,
  onChange: () => {
    applicationSettings.syncTheme?.();
    if (initialized) {
      if (["home", "desktopBeauty", "widgets", "search"].includes(state.view)) render();
      else syncChrome();
    }
  },
});
const interactionMotion = mountInteractionMotion(app);
const notices = createNoticeController(notice);
const visibilityCleanup = createVisibilityCleanup(
  () => {},
  generation => bridge.lifecycle("cleanup", generation),
);
const chosenMaterial = component => component === 'music' ? musicDesktopState.material || 'liquid-glass' : state[component]?.material;
const glass = mountGlassSettings(content, {
  send: (action, fields) => bridge.glassSettings(action, fields),
  isLiquid: component => chosenMaterial(component) === 'liquid-glass',
  isFrosted: component => chosenMaterial(component) === 'frosted-glass',
  isAcrylic: component => chosenMaterial(component) === 'acrylic',
});
const componentCommands = createComponentSettingsCommands({
  getState: () => state,
  request,
  send: (...command) => bridge.send(...command),
  showNotice,
  resetGlass: component => glass.reset(component),
  onTaskbarHidingBlocked: () => showTaskbarTransparencyPrompt(),
});
const musicDesktopController = createMusicDesktop({
  send: (action, fields) => bridge.musicDesktop(action, fields),
  onChange: value => {
    musicDesktopState = value;
    syncMusicDesktopControls(content, value);
    syncMusicDesktopSettings(content, value);
    glass.sync();
  },
  onError: () => showNotice(t('桌面音乐组件操作失败，请重试', 'Could not update the desktop music widget.')),
});
const unmountOrganizerTitleEditor = mountOrganizerTitleEditor(content, {
  getState: () => state,
  save: (collectionId, title) => request('organizer', 'rename', collectionId, title),
});
const unmountDeviceBatteryControls = mountDeviceBatteryControls(content, {
  send: (action, fields) => bridge.deviceBattery(action, fields),
});
const unmountSelect = mountSettingsSelect(content, (id, value) => id === 'music-desktop-material'
  ? musicDesktopController.setMaterial(value) : componentCommands.select(id, value));
const unmountChoice = mountSettingsChoice(content);
const dockSummonShortcut = mountDockSummonShortcut(content, {
  getState: () => state,
  onShortcut: code => request('dock', 'summonShortcut', code),
  onCaptureChange: active => bridge.send('dock', 'summonCapture', active),
});
const dockCategories = mountDockCategories(content, {
  getState: () => state,
  onCommand: (op, ...args) => request('dock', 'category', op, ...args),
});
const componentSettings = createComponentSettingsController({
  root: content,
  showNotice,
  afterSync: (scope) => {
    if (scope === 'dock' || scope === 'all') {
      dockSummonShortcut.sync();
      dockCategories.sync();
    }
    unmountChoice.refresh();
  },
});
const unmountRanges = mountSettingsRanges(content, (scope, key, value) => request(scope, ...key.split('.'), value));
const todoBoards = mountTodoBoards(content, { bridge });
let islandNotificationTimeout = null;
function sendIslandNotificationCommand(command) {
  const { action, ...fields } = command;
  delete fields.version; delete fields.scope;
  if (action !== 'snapshot' && ['loading', 'saving', 'unavailable'].includes(state.islandNotificationsStatus)) return false;
  if (action === 'snapshot' && state.islandNotificationsStatus === 'saving') return false;
  clearTimeout(islandNotificationTimeout);
  dispatch({ type: 'request', scope: 'island-notifications', key: action });
  const sent = bridge.islandNotifications(action, fields);
  if (!sent) { dispatch({ type: 'unavailable', scope: 'island-notifications' }); return false; }
  if (['loading', 'saving'].includes(state.islandNotificationsStatus)) islandNotificationTimeout = setTimeout(() => {
    islandNotificationTimeout = null; dispatch({ type: 'unavailable', scope: 'island-notifications' });
  }, 5000);
  return true;
}
const unmountIslandNotifications = mountIslandNotifications(content, { getState: () => state, send: sendIslandNotificationCommand });
const unmountExpandedWidgets = mountExpandedWidgetPicker(content, {
  getState: () => state,
  onChange: code => request('dynamicIsland', 'expandedLayout', code),
});
function notify(title) {
  showNotice(t(`${title}暂未接入`, `${title} is not yet available`));
}
function showNotice(text, options) {
  notices.show(text, options);
}
const titlebar = mountTitlebar(
  document.querySelector("#titlebar"),
  bridge,
  notify,
  { onSettings: showApplicationSettings },
);
const applicationSettings = mountApplicationSettings(pageHost, {
  bridge,
  theme,
  changePage: update => {
    const current = ++generation;
    pendingSetting = null;
    interactionMotion.changePage(() => {
      if (generation !== current) return;
      applicationSettingsSection = update().dataset.settingsSection;
      unmountChoice.refresh();
    });
  },
  onBack: goBack,
  onLanguage: (language) => {
    setLanguage(language);
    document.documentElement.lang = language;
    titlebar.setLanguage(language);
    if (initialized && state.view !== "applicationSettings") render();
    else if (initialized) syncChrome();
  },
});
function showApplicationSettings(section = "general") {
  navigate({view: "applicationSettings", section});
}

const globalSearch = mountSettingsSearch(content, navigate, openSetting, () => { pendingSetting = null; });
let generation = 0, pendingSetting;
const scrollAreas = () => [...pageHost.querySelectorAll(
  ".hd-content, .settings-body, .application-settings__panel:not([hidden]), .island-home__main, .island-appearance__scroll"
)];
function currentRoute() {
  const active = document.activeElement;
  const focus = active.matches(".SearchInput") || active.closest("#settings-matches") ? ".SearchInput" :
    ["data-open", "data-setting-link", "data-tab", "data-workspace", "data-view"].map(name =>
      active.hasAttribute(name) ? `[${name}="${active.getAttribute(name)}"]` : "").find(Boolean);
  return {view: state.view, tab, pillar, workspaceTab, widgetFilter, query: state.query,
    section: pageHost.querySelector(".application-settings")?.dataset.settingsSection,
    style: state.islandStyleWidget, scroll: scrollAreas().map(area => area.scrollTop), focus,
    input: content.querySelector(".SearchInput").value};
}

function openSetting(id) {
  const entry = settingById(id);
  if (!entry) return;
  const {view, material} = entry.target;
  const chosen = chosenMaterial(view === "musicDesktop" ? "music" : view);
  const inactive = material ? material !== chosen :
    id.endsWith(".glass.reset") && !["liquid-glass", "acrylic", "frosted-glass"].includes(chosen);
  if (inactive) {
    const picker = settingById(view + ".material");
    const name = material === "acrylic" ? t("亚克力", "Acrylic") : material === "frosted-glass" ?
      t("磨砂玻璃", "Frosted glass") : material ? t("液态玻璃", "Liquid glass") : t("玻璃材质", "a glass material");
    navigate({...picker.target, hint: t(`选择${name}后即可调整此项。`, `Select ${name} to adjust this option.`)});
  } else navigate(entry.target);
}

function locateSetting() {
  if (!pendingSetting || pendingSetting.generation !== generation) return;
  const {entry, hint} = pendingSetting;
  const status = entry.target.scope === "island-notifications" ? state.islandNotificationsStatus :
    entry.target.view === "clock" ? state.status : state[entry.target.view + "Status"];
  if (status === "loading" || status === "saving") return;
  pendingSetting = null;
  focusSetting(pageHost, entry, hint);
}

function navigate(destination, mode = "push") {
  const route = settingsRoute(destination);
  const serial = ++generation;
  const previous = currentRoute();
  const {view, section} = route;
  if (mode === "back") state = reduce(state, {type: "back"});
  else if (mode === "host") {
    const history = view === "desktopBeauty" ? [] : ["icons", "taskbar", "dock", "dynamicIsland"].includes(view)
      ? ["desktopBeauty"] : ["desktopBeauty", "widgets"];
    state = {...state, view, history: state.view === view ? state.history : history};
  } else if (mode === "push" && (state.view !== view || route.anchor || route.query || route.pillar !== pillar)) {
    state = reduce(state, {type: "navigate", view, query: route.query, previous});
  }
  if (state.view !== view) return;
  pendingSetting = null;
  closeTaskbarTransparencyPrompt();
  globalSearch.close();
  tab = route.tab;
  pillar = route.pillar;
  workspaceTab = route.workspaceTab;
  widgetFilter = route.widgetFilter || widgetFilter;
  if (view === "applicationSettings") applicationSettingsSection = section;
  if (view === "dynamicIsland" && islandStyleWidgets.includes(section)) state = {...state, islandStyleWidget: section};
  if (mode === "back") {
    state = {...state, query: route.query ?? state.query, islandStyleWidget: route.style ?? state.islandStyleWidget};
    globalSearch.restore(route.input || "");
  } else if (route.query !== undefined) globalSearch.restore(route.query);

  const update = () => {
    if (serial !== generation) return;
    render();
    if (view === "musicDesktop" && !musicDesktopState.pending) musicDesktopController.load();
    if (view === "dynamicIsland" && tab === "notifications")
      sendIslandNotificationCommand({version: 1, scope: "island-notifications", action: "snapshot"});
    if (route.anchor) {
      pendingSetting = {generation: serial, entry: settingById(route.anchor), hint: route.hint};
      locateSetting();
    } else if (mode === "back") {
      scrollAreas().forEach((area, i) => { area.scrollTop = route.scroll?.[i] || 0; });
      if (route.focus) content.querySelector(route.focus)?.focus({preventScroll: true});
    } else if (view === "dynamicIsland" && islandStyleWidgets.includes(section)) {
      pageHost.querySelector("[data-island-styles]")?.scrollIntoView?.({block: "nearest"});
    }
  };
  // Local tab changes retain the editor context. Install the selected tab
  // synchronously and let render() animate its body and selection indicator.
  if (mode === "host" || (mode === "replace" && route.tab !== previous.tab)) update();
  else interactionMotion.changePage(update);
}
function goBack() {
  navigate(state.history.at(-1) || "overview", "back");
}
function dispatch(event) {
  const previousState = state;
  state = reduce(state, event);
  glass.sync();
  if ((event.type === 'host' && event.message.type === 'island-notifications-state') ||
      (['request', 'unavailable'].includes(event.type) && event.scope === 'island-notifications')) {
    if (event.type === 'host' && state.islandNotificationsStatus !== 'saving') {
      clearTimeout(islandNotificationTimeout); islandNotificationTimeout = null;
    }
    syncIslandNotifications(content, state); unmountChoice.refresh(); locateSetting(); return;
  }
  if ((event.type === 'host' && event.message.type === 'dynamicIsland-state') ||
      (['request', 'unavailable'].includes(event.type) && event.scope === 'dynamicIsland')) {
    syncIslandControls(content, state);
    locateSetting();
    if (['error', 'unavailable', 'recovered'].includes(state.dynamicIslandStatus) &&
        !content.querySelector('[data-settings-scope="dynamicIsland"]')) showNotice(islandStatus(state));
    return;
  }
  if (event.type === 'host' && event.message.type === 'music-desktop-state') {
    musicDesktopController.receive(event.message);
    return;
  }
  if (event.type === "host" && event.message.type === "resource-snapshot") return;
  if (componentSettings.receive(event, previousState, state)) { locateSetting(); return; }
  if (event.type === "host" && event.message.type === "window") {
    app.classList.toggle("fullscreen", state.fullscreen);
    titlebar.update(state.fullscreen);
  } else if (state !== previousState) render();
}
function syncChrome() {
  syncWorkspace(content, {...state, musicDesktop: musicDesktopState}, {themeResolved: theme.getResolved()},
    pillar, state.view === "search" ? t("搜索结果", "Search results") : undefined, "", state.view === "search");
}
function render() {
  interactionMotion.capture();
  dockSummonShortcut.cancel();
  if (state.view !== "applicationSettings") applicationSettings.hide();
  app.classList.toggle("fullscreen", state.fullscreen);
  titlebar.update(state.fullscreen);
  const options = {root: content, workspaceTab, widgetFilter, themeResolved: theme.getResolved()};
  const model = {...state, musicDesktop: musicDesktopState};
  if (!["home", "desktopBeauty", "widgets", "search"].includes(state.view)) syncChrome();
  switch (state.view) {
    case "applicationSettings":
      applicationSettings.show(applicationSettingsSection);
      break;
    case "home":
    case "desktopBeauty":
    case "widgets":
      pageHost.innerHTML = catalog(model, state.view === "widgets", options);
      break;
    case "musicDesktop":
      pageHost.innerHTML = musicDesktopPage(musicDesktopState, tab);
      break;
    case "search":
      pageHost.innerHTML = search(model, options);
      break;
    default: {
      const page = componentSettings.render(state.view, state, tab);
      if (page !== undefined) { pageHost.innerHTML = page; break; }
      const item = [...modules, ...widgets].find(item => item.title === unavailableTitle);
      pageHost.innerHTML = unavailablePage(item ? localizedItem(item).title
        : unavailableTitle === "此功能" ? t("此功能", "This feature") : unavailableTitle);
    }
  }
  const activeTab = state.view === "desktopBeauty" ? workspaceTab : tab;
  const viewChanged = initialized && (state.view !== lastRenderedView || activeTab !== lastRenderedTab);
  lastRenderedView = state.view;
  lastRenderedTab = activeTab;
  if (viewChanged && !app.classList.contains("hd-changing-page") && !window.matchMedia?.("(prefers-reduced-motion: reduce)")?.matches) {
    const target = content.querySelector(".hd-content, .settings-body, .application-settings__panel:not([hidden])") || content.firstElementChild;
    if (target) {
      target.classList.remove("hd-view-enter");
      void target.offsetWidth;
      target.classList.add("hd-view-enter");
    }
  }
  componentSettings.syncScopes(['dock', 'dynamicIsland', ...(state.view === 'weather' ? ['weather'] : [])], state);
  if (state.view === 'dynamicIsland' && tab === 'notifications') syncIslandNotifications(content, state);
  glass.sync();
  unmountChoice.refresh();
  updateVisibility();
}
function updateClock() {
  updateClockPreview(
    content.querySelector(".clock-preview"),
    state.clock.style,
    new Date(),
    state.clock,
  );
}
const clockTimer = createClockPreviewTimer(updateClock);
function updateVisibility() {
  const visible = document.visibilityState === "visible" && state.visible;
  clockTimer.update({
    nativeVisible: state.visible,
    documentVisible: document.visibilityState === "visible",
    view: state.view,
    tab,
    previewOpen: !!content.querySelector(".clock-preview-disclosure")?.open,
  });
  app.classList.toggle("suspended", !visible);
}
function request(scope, key, ...values) {
  if ((scope === 'clock' ? state.status : state[`${scope}Status`]) === 'saving') return;
  if (['taskbar', 'dock', 'dynamicIsland'].includes(scope) && state[`${scope}Status`] === 'loading') return;
  if (scope === 'taskbar' && ['autoHide', 'hideBehavior'].includes(key) && taskbarHidingBlockedByTransparency(state)) {
    showTaskbarTransparencyPrompt();
    return;
  }
  if (scope === 'taskbar' && key === 'reset' && taskbarResetBlockedByTransparency(state)) {
    showTaskbarTransparencyPrompt();
    return;
  }
  if (bridge.send(scope, key, ...values))
    dispatch({ type: "request", scope, key, value: values[0] });
  else dispatch({ type: "unavailable", scope });
}
const closeBlockedHideBehaviorListbox = () => {
  const trigger = content.querySelector('#taskbar-hide-behavior');
  if (trigger) {
    const list = trigger.nextElementSibling;
    if (list) list.hidden = true;
    trigger.setAttribute('aria-expanded', 'false');
  }
  return trigger;
};
content.addEventListener("click", (event) => {
  if (['saving', 'loading'].includes(state.taskbarStatus) || !taskbarHidingBlockedByTransparency(state)) return;
  if (!event.target.closest?.('#taskbar-hide-behavior, [data-select-owner="taskbar-hide-behavior"]')) return;
  event.preventDefault();
  event.stopPropagation();
  const trigger = closeBlockedHideBehaviorListbox();
  showTaskbarTransparencyPrompt(trigger);
}, true);
content.addEventListener("keydown", (event) => {
  if (['saving', 'loading'].includes(state.taskbarStatus) || !taskbarHidingBlockedByTransparency(state)) return;
  const trigger = event.target.closest?.('#taskbar-hide-behavior');
  if (!trigger || !['ArrowDown', 'ArrowUp', 'Home', 'End', 'Enter', ' '].includes(event.key)) return;
  event.preventDefault();
  event.stopPropagation();
  closeBlockedHideBehaviorListbox();
  showTaskbarTransparencyPrompt(trigger);
}, true);
content.addEventListener("click", (event) => {
  const button = event.target.closest("button");
  if (!button || button.disabled || button.getAttribute('aria-disabled') === 'true') return;
  notices.dismiss();
  if (button.dataset.settingLink) {
    openSetting(button.dataset.settingLink);
  } else if (button.dataset.workspace) {
    if (button.dataset.workspace === "controlCenter") openSetting("dock.systemTray");
    else navigate(button.dataset.workspace);
  } else if (button.dataset.widgetFilter) {
    navigate({view: "widgets", widgetFilter: button.dataset.widgetFilter}, "replace");
  } else if (button.dataset.action === "toggle-settings-info") {
    const panel = content.querySelector("[data-settings-info]");
    if (panel) {
      const open = panel.hidden;
      panel.hidden = !open;
      button.setAttribute("aria-expanded", String(open));
    }
  } else if (button.dataset.action === "toggle-theme") {
    theme.toggle();
  } else if (button.dataset.action === "open-app-settings") {
    showApplicationSettings("general");
  } else if (button.dataset.view) {
    navigate(button.dataset.view);
  } else if (button.dataset.action === "back") {
    goBack();
  } else if (button.dataset.open) {
    const item = [...modules, ...widgets].find(item => item.id === button.dataset.open);
    if (item && !item.hidden) navigate(item.id);
    else {
      unavailableTitle = item?.title || "此功能";
      navigate("unavailable");
    }
  } else if (button.dataset.islandStyleWidget) {
    if (islandStyleWidgets.includes(button.dataset.islandStyleWidget)) {
      state = { ...state, islandStyleWidget: button.dataset.islandStyleWidget }; syncIslandControls(content, state);
    }
  } else if (button.dataset.islandClockStyle) {
    const style = button.dataset.islandClockStyle;
    if (['simple', 'progress', 'digital', 'date', 'flip', 'pixel'].includes(style) && style !== (state.dynamicIsland.clockStyle ?? 'simple')) request('dynamicIsland', 'clockStyle', style);
  } else if (button.dataset.islandCalendarStyle) {
    const style = button.dataset.islandCalendarStyle;
    if (['default', 'chinese-almanac'].includes(style) && style !== (state.dynamicIsland.calendarStyle ?? 'default')) request('dynamicIsland', 'calendarStyle', style);
  } else if (button.dataset.islandMusicStyle) {
    const style = button.dataset.islandMusicStyle;
    if (['modern', 'vinyl'].includes(style) && style !== (state.dynamicIsland.musicStyle ?? 'modern')) request('dynamicIsland', 'musicStyle', style);
  } else if (button.dataset.islandCountdownStyle) {
    const style = button.dataset.islandCountdownStyle;
    if (['standard', 'violet'].includes(style) && style !== (state.dynamicIsland.countdownStyle ?? 'standard')) request('dynamicIsland', 'countdownStyle', style);
  } else if (button.dataset.islandBatteryStyle) {
    const style = button.dataset.islandBatteryStyle;
    if (['cards', 'rings', 'bars'].includes(style) && style !== (state.dynamicIsland.batteryStyle ?? 'cards')) request('dynamicIsland', 'batteryStyle', style);
  } else if (button.dataset.islandPreference) {
    if (componentCommands.islandPreference?.(button.dataset)) return;
    const key = button.dataset.islandPreference;
    if (key === 'glowStyle' && ['aurora', 'subtle', 'none'].includes(button.dataset.value) && button.dataset.value !== (state.dynamicIsland.glowStyle || 'aurora')) {
      request('island', key, button.dataset.value);
    }
    if (['material', 'size', 'animationSpeed', 'bounce'].includes(key) && state.dynamicIsland[key] !== button.dataset.value) request('dynamicIsland', key, button.dataset.value);
  } else if (button.dataset.islandScreen !== undefined) {
    const screen = Number(button.dataset.islandScreen);
    if (Number.isInteger(screen) && screen >= 0 && screen <= 64 && screen !== state.dynamicIsland.screen) request('dynamicIsland', 'screen', screen);
  } else if (button.dataset.islandExpansion) {
    const mode = button.dataset.islandExpansion;
    if (['click', 'hover'].includes(mode) && state.dynamicIsland.hover !== (mode === 'hover')) request('dynamicIsland', 'hover', mode === 'hover');
  } else if (button.matches('button[data-island-shape]')) {
    if (button.dataset.islandShape !== state.dynamicIsland.shape) request('dynamicIsland', 'shape', button.dataset.islandShape);
  } else if (button.dataset.dockScreen !== undefined) {
    const screen = Number(button.dataset.dockScreen);
    if (Number.isInteger(screen) && screen >= 0 && screen <= state.dock.screenCount && screen !== state.dock.screen) request('dock', 'screen', screen);
  } else if (button.dataset.dockRunningPreview !== undefined) {
    const preview = button.dataset.dockRunningPreview === 'true';
    if (state.dock.showRunning && preview !== state.dock.runningPreview) request('dock', 'runningPreview', preview);
  } else if (button.dataset.dockSummonMode) {
    const mode = button.dataset.dockSummonMode;
    if (state.dock.summonEnabled && mode !== state.dock.summonMode) request('dock', 'summonMode', mode);
  } else if (button.dataset.dockMaterial) {
    if (button.dataset.dockMaterial !== state.dock.material) request('dock', 'material', button.dataset.dockMaterial);
  } else if (button.dataset.dockStartAction) {
    if (['smooth', 'launchpad', 'windows'].includes(button.dataset.dockStartAction) &&
        button.dataset.dockStartAction !== (state.dock.startMenuAction ?? 'smooth'))
      request('dock', 'startMenuAction', button.dataset.dockStartAction);
  } else if (button.dataset.dockLayer) {
    const topmost = button.dataset.dockLayer === 'above';
    if (['desktop', 'above'].includes(button.dataset.dockLayer) && topmost !== !!state.dock.topmost) request('dock', 'topmost', topmost);
  } else if (button.dataset.dockBounce !== undefined) {
    const bounce = Number(button.dataset.dockBounce);
    if (Number.isInteger(bounce) && bounce >= 0 && bounce <= 2 && bounce !== (state.dock.bounce ?? 1)) request('dock', 'bounce', bounce);
  } else if (button.dataset.dockLaunchpadTheme) {
    if (button.dataset.dockLaunchpadTheme !== (state.dock.launchpadTheme ?? 'dark')) request('dock', 'launchpadTheme', button.dataset.dockLaunchpadTheme);
  } else if (button.dataset.dockPosition) {
    if (button.dataset.dockPosition !== state.dock.positionMode) request('dock', 'positionMode', button.dataset.dockPosition);
  } else if (button.dataset.action === "taskbar-autoHide" && taskbarHidingBlockedByTransparency(state)) {
    showTaskbarTransparencyPrompt(button);
    return;
  } else if (button.dataset.action === "taskbar-reset" && taskbarResetBlockedByTransparency(state)) {
    showTaskbarTransparencyPrompt(button);
    return;
  } else if (componentCommands.action(button.dataset.action)) return;
  else if (button.dataset.action === "music-toggle" || button.dataset.musicAction === "desktop-enabled")
    musicDesktopController.setEnabled(!musicDesktopState.enabled);
  else if (button.dataset.tab) navigate({view: state.view, tab: button.dataset.tab}, "replace");
});
app.addEventListener("pointerdown", (event) => {
  if (event.button !== 0 || !isWindowDragTarget(event.target)) return;
  if (bridge.send("window", "drag")) event.preventDefault();
}, true);
app.addEventListener("dblclick", (event) => {
  if (!isWindowMaximizeBarTarget(event.target)) return;
  if (bridge.send("window", "maximize")) event.preventDefault();
});
content.addEventListener("input", (event) => {
  if (event.target.matches('[data-island-hover-delay]')) {
    if (event.target.disabled || event.target.getAttribute('aria-disabled') === 'true') syncIslandControls(content, state);
    else previewIslandHoverDelay(event.target, event.target.valueAsNumber);
    return;
  }
  if (componentCommands.input(event.target)) return;
});
content.addEventListener("change", (event) => {
  if (event.target.id === 'dock-edge') {
    const edge = event.target.value;
    if (event.target.disabled || !['top', 'bottom', 'left', 'right'].includes(edge)) { syncDockControls(content, state); return; }
    if (edge !== (state.dock.edge ?? 'bottom')) request('dock', 'edge', edge);
    return;
  }
  if (event.target.matches('[data-island-hover-delay]')) {
    const slider = event.target, value = slider.valueAsNumber;
    if (slider.disabled || slider.getAttribute('aria-disabled') === 'true' || !validIslandHoverDelay(value)) { syncIslandControls(content, state); return; }
    if (value !== (state.dynamicIsland.hoverDelayMs ?? 300)) {
      slider.dataset.submitted = String(value); request('dynamicIsland', 'hoverDelayMs', value);
    }
    return;
  }
  componentCommands.change(event.target);
});
content.addEventListener("toggle", (event) => {
  if (event.target.matches(".clock-preview-disclosure")) updateVisibility();
}, true);
document.addEventListener("visibilitychange", updateVisibility);
const unsubscribe = bridge.subscribe((message) => {
  if (message.type === 'glass-settings-state') { glass.receive(message); return; }
  if (message.type === 'todo-board-state') { todoBoards.receive(message); return; }
  if (applicationSettings.handleMessage(message)) return;
  if (message.type === "navigate") {
    if (message.page === "music" && message.section !== "desktop") return;
    navigate({view: message.page, section: message.section},
      ["applicationSettings", "music"].includes(message.page) ? "push" : "host");
  } else if (message.type === "visibility") {
    state = reduce(state, { type: "host", message });
    updateVisibility();
    if (message.visible && message.present) {
      titlebar.cancelClose?.();
      triggerWindowOpenAnimation();
    } else if (!message.visible) {
      titlebar.cancelClose?.();
      clearTimeout(windowAnimTimer);
      document.documentElement?.classList.remove("hd-window-closing", "hd-window-opening");
    }
    if (!message.visible && state.visible === false && state.visibilityGeneration === message.generation)
      visibilityCleanup.acknowledge(message.generation);
  } else dispatch({ type: "host", message });
});
window.addEventListener("beforeunload", () => {
  closeTaskbarTransparencyPrompt();
  closeWhatsNew(false);
  globalSearch.dispose();
  glass.dispose();
  clearTimeout(islandNotificationTimeout); unmountIslandNotifications();
  interactionMotion.dispose();
  unmountExpandedWidgets();
  todoBoards.dispose();
  notices.dispose();
  musicDesktopController.dispose();
  unmountSelect();
  unmountOrganizerTitleEditor();
  unmountDeviceBatteryControls();
  unmountChoice();
  unmountRanges();
  dockSummonShortcut.dispose();
  dockCategories.dispose();
  clockTimer.dispose();
  theme.dispose();
  applicationSettings.dispose();
  titlebar.dispose();
  unsubscribe();
});
render();
initialized = true;
prepareInitialView(content).then(() => {
  if (!bridge.send("ready")) dispatch({ type: "unavailable", scope: "all" });
  else applicationSettings.requestSnapshot();
  showWhatsNewIfNeeded();
}).catch(() => {
  showNotice(t("首页资源加载失败，请检查安装包内的界面资源。", "Could not load home page resources. Check the UI resources in the installation package."));
});
