import { escapeHTML as h, back, toggle } from "./dom.js";
import { modules, widgets, localizedItem } from "./catalog.js";
import { navigationLabels, resultMarkup, searchSettings } from "./settings-index.js";
import { getLanguage, t } from "./localization.js";
import { searchCatalog, taskbarDisplayedPreferences, organizerDisplayedEnabled } from "./state.js";
import { organizerStatus } from "./organizer.js";
import { HALODESK_LOGO, hdIcon, itemTones } from "./halodesk-icons.js";

const SEARCH_PAGE_SIZE = 24;
const SUPPORTED_IDS = new Set([
  "clock", "calendar", "performance", "deviceBattery", "pomodoro",
  "countdown", "moments", "spectrum", "almanac", "todayTodo",
  "weather", "organizer", "icons", "taskbar", "dock", "dynamicIsland", "music",
]);

function itemRuntime(item, state) {
  const supported = SUPPORTED_IDS.has(item.id);
  const preferences = item.id === "music"
    ? state.musicDesktop
    : item.id === "taskbar"
      ? taskbarDisplayedPreferences(state)
      : state[item.id];
  const enabled = item.id === "organizer"
    ? organizerDisplayedEnabled(state)
    : supported && !!preferences?.enabled;
  const status = item.id === "clock" ? state.status : state[`${item.id}Status`];
  const pending = item.id === "music"
    ? !!preferences?.pending
    : status === "saving" || (["taskbar", "dock", "dynamicIsland"].includes(item.id) && status === "loading");
  return { supported, enabled, pending };
}

function visibleModules() {
  return modules.filter((item) => !item.hidden && item.id !== "widgets");
}

function visibleWidgets() {
  return widgets.filter((item) => !item.hidden);
}

function countEnabled(items, state) {
  return items.reduce((sum, item) => sum + (itemRuntime(item, state).enabled ? 1 : 0), 0);
}

export function searchBox(query = "") {
  const label = t("搜索设置，如托盘、大小写提醒", "Search settings, e.g. Caps Lock");
  return `<form class="ModuleSearch" role="search">
    <button type="submit" class="hd-search-submit" aria-label="${t("搜索", "Search")}">${hdIcon("search")}</button>
    <input class="SearchInput" name="q" autocomplete="off" spellcheck="false" role="combobox" aria-autocomplete="list" aria-controls="settings-matches" aria-expanded="false" aria-keyshortcuts="Control+k" placeholder="${label}" aria-label="${label}" value="${h(query)}">
    <kbd>Ctrl K</kbd><button type="button" class="SearchClear" data-action="clear" aria-label="${t("清除搜索", "Clear search")}" ${query ? "" : "hidden"}>×</button>
    <div id="settings-matches" role="listbox" aria-label="${t("设置建议", "Settings suggestions")}" hidden></div>
    <span class="hd-search-status" role="status" aria-live="polite"></span>
  </form>`;
}

// Legacy export retained for compatibility with existing callers/tests.
export function toolbar(active = "desktopBeauty", query = "") {
  const label = active === "widgets" ? t("桌面组件", "Desktop widgets") : t("桌面美化", "Desktop styles");
  return `<header class="hd-topbar"><div class="hd-topbar__titles"><h1 class="hd-topbar__title">${h(label)}</h1></div><div class="hd-topbar__actions">${searchBox(query)}</div></header>`;
}

function sidebar(activeNav, state, options = {}) {
  const wids = visibleWidgets();
  const widEnabled = countEnabled(wids, state);
  const isDark = options.themeResolved !== "halodesk-light";
  const themeLabel = isDark ? t("切换到浅色", "Switch to light") : t("切换到深色", "Switch to dark");

  const navBtn = (key, label, iconName, attrs, badge = "") => {
    const active = activeNav === key;
    return `<button type="button" class="hd-nav__item${active ? " is-active" : ""}" ${attrs} aria-label="${h(label)}" title="${h(label)}"${active ? ' aria-current="page"' : ""}>${hdIcon(iconName)}<span class="hd-nav__label">${h(label)}</span>${badge ? `<span class="hd-nav__badge">${h(badge)}</span>` : ""}</button>`;
  };

  return `<aside class="hd-sidebar" aria-label="HaloDesk ${t("导航", "navigation")}">
    <div class="hd-brand">
      <div class="hd-brand__logo">${HALODESK_LOGO}</div>
      <div class="hd-brand__text">
        <div class="hd-brand__name-row"><span class="hd-brand__name">HaloDesk</span><span class="hd-brand__tag">SE</span></div>
        <span class="hd-brand__sub">${t("本地桌面美化工作台", "Local desktop studio")}</span>
      </div>
    </div>
    <div class="hd-nav-section-label">${t("工作区", "Workspace")}</div>
    <nav class="hd-nav" aria-label="${t("主导航", "Main navigation")}">
      ${navBtn("overview", t(...navigationLabels.overview), "overview", 'data-workspace="overview"')}
      ${navBtn("dock", t(...navigationLabels.dock), "dock", 'data-view="dock"')}
      ${navBtn("controlCenter", t(...navigationLabels.controlCenter), "controlCenter", 'data-workspace="controlCenter"')}
      ${navBtn("dynamicIsland", t(...navigationLabels.dynamicIsland), "dynamicIsland", 'data-view="dynamicIsland"')}
      ${navBtn("notifications", t(...navigationLabels.notifications), "notifications", 'data-workspace="notifications"')}
      ${navBtn("beauty", t(...navigationLabels.beauty), "monitor", 'data-workspace="beauty"')}
      ${navBtn("widgets", t(...navigationLabels.widgets), "widgets", 'data-view="widgets"', `${widEnabled}/${wids.length}`)}
      ${navBtn("applicationSettings", t(...navigationLabels.applicationSettings), "settings", 'data-action="open-app-settings"')}
    </nav>
    <div class="hd-sidebar__spacer"></div>
    <div class="hd-sidebar__footer">
      <button type="button" class="hd-nav__item" data-action="toggle-theme" aria-label="${h(themeLabel)}" title="${h(themeLabel)}">${hdIcon(isDark ? "sun" : "moon")}<span class="hd-nav__label">${isDark ? t("雾白浅色", "Light mode") : t("曜石深色", "Dark mode")}</span></button>
    </div>
  </aside>`;
}

function titles(title, subtitle, showBack) {
  return `${showBack ? `<button type="button" class="hd-back-chip" data-action="back" aria-label="${t("返回", "Back")}">${hdIcon("arrowRight", "hd-icon hd-icon--back")}</button>` : ""}
    <h1 class="hd-topbar__title">${h(title)}</h1>
    ${subtitle ? `<span class="hd-topbar__subtitle">${h(subtitle)}</span>` : ""}`;
}

// Keep one mounted search form. Only the page host is owned by the
// component/application renderers, including applicationSettings.show().
export function workspaceShell() {
  return `<div class="hd-shell"><aside class="hd-sidebar"></aside><div class="hd-main">
    <header class="hd-topbar"><div class="hd-topbar__titles"></div>
      <div class="hd-topbar__actions">${searchBox()}</div></header>
    <div class="hd-page"></div></div></div>`;
}

export function syncWorkspace(root, state, options, activeNav, title = t(...navigationLabels[activeNav]), subtitle, showBack) {
  const nav = root.querySelector(".hd-sidebar");
  const scroll = nav.scrollTop;
  nav.outerHTML = sidebar(activeNav, state, options);
  root.querySelector(".hd-sidebar").scrollTop = scroll;
  root.querySelector(".hd-topbar__titles").innerHTML = titles(title, subtitle, showBack);
  const actions = root.querySelector(".hd-topbar__actions");
  if (actions.lang !== getLanguage()) {
    actions.lang = getLanguage();
    actions.innerHTML = searchBox(actions.querySelector(".SearchInput")?.value);
  }
}

function shell({ activeNav, title, subtitle, query, showBack, state, body, options = {} }) {
  const page = `<div class="hd-content" role="region" aria-label="${h(title)}">${body}</div>`;
  if (options.root) {
    syncWorkspace(options.root, state, options, activeNav, title, subtitle, showBack);
    return page;
  }
  return `<div class="hd-shell">${sidebar(activeNav, state, options)}<div class="hd-main">
    <header class="hd-topbar"><div class="hd-topbar__titles">${titles(title, subtitle, showBack)}</div>
      <div class="hd-topbar__actions">${searchBox(query)}</div></header>${page}</div></div>`;
}

export function card(item, state, isWidget = false) {
  const display = localizedItem(item);
  const { supported, enabled, pending } = itemRuntime(item, state);
  const action = item.id === "clock" ? "toggle" : supported ? `${item.id}-toggle` : "unsupported";
  const tone = itemTones[item.id] || "sky";
  const hasToggle = isWidget || !!item.toggle;
  const busyLabel = item.id === "organizer"
    ? `<span class="organizer-pending" data-organizer-pending role="status" ${pending ? "" : "hidden"}>${pending ? h(organizerStatus(state)) : ""}</span>`
    : "";
  const control = toggle(enabled, display.title, action, supported ? pending : true);
  const organizerControl = item.id === "organizer"
    ? control.replace("<button ", `<button aria-busy="${pending}" title="${pending ? h(organizerStatus(state)) : ""}" `)
    : control;
  const rightSlot = hasToggle
    ? `<div class="hd-card__toggle">${busyLabel}${organizerControl}</div>`
    : `<span class="hd-card__arrow" aria-hidden="true">${hdIcon("arrowRight")}</span>`;

  return `<article class="hd-card${enabled ? " is-enabled" : ""}" data-tone="${h(tone)}" aria-label="${h(display.title)}${isWidget ? t("组件", " widget") : t("模块", " module")}${t("卡片", " card")}">
    <button type="button" class="hd-card__open" data-open="${h(item.id)}" aria-label="${h(t(`打开${display.title}设置`, `Open ${display.title} settings`))}">
      <div class="hd-card__top">
        <span class="hd-card__icon">${hdIcon(item.id)}</span>
      </div>
      <div class="hd-card__body">
        <div class="hd-card__title-row">
          <h3 class="hd-card__title">${h(display.title)}</h3>
          ${enabled ? `<span class="hd-status-dot" title="${t("已开启", "Enabled")}" aria-label="${t("已开启", "Enabled")}"></span>` : ""}
        </div>
        <p class="hd-card__desc">${h(display.description)}</p>
      </div>
    </button>
    ${rightSlot}
  </article>`;
}

export function overview(state, options = {}) {
  const mods = visibleModules();
  const wids = visibleWidgets();
  const modEnabled = countEnabled(mods, state);
  const widEnabled = countEnabled(wids, state);

  // Always show every enabled widget on the overview page, then fill up to at least 8 slots.
  const sortedWidgets = [...wids].sort((a, b) => Number(itemRuntime(b, state).enabled) - Number(itemRuntime(a, state).enabled));
  const featuredWidgets = sortedWidgets.slice(0, Math.max(8, widEnabled));

  const body = `
    <section class="hd-status-strip" aria-label="${t("工作台概览", "Studio overview")}">
      <div class="hd-hero__eyebrow">${hdIcon("shield")}<span>${t("纯本地运行 · 零后台推送", "Local only · Zero telemetry")}</span></div>
      <div class="hd-status-strip__stats">
        <span class="hd-stat-chip">${t("美化模块", "Styles")} <strong>${modEnabled}/${mods.length}</strong></span>
        <span class="hd-stat-chip">${t("桌面组件", "Widgets")} <strong>${widEnabled}/${wids.length}</strong></span>
      </div>
    </section>

    <section class="hd-section">
      <div class="hd-section__head">
        <h2 class="hd-section__title">${t("核心美化", "Core styles")} <span class="hd-section__count">${modEnabled}/${mods.length}</span></h2>
        <button type="button" class="hd-link-btn" data-workspace="beauty">${t("全部模块", "View all")}${hdIcon("arrowRight")}</button>
      </div>
      <div class="hd-grid hd-grid--modules">${mods.map((item) => card(item, state, false)).join("")}</div>
    </section>

    <section class="hd-section">
      <div class="hd-section__head">
        <h2 class="hd-section__title">${t("桌面组件", "Desktop widgets")} <span class="hd-section__count">${widEnabled}/${wids.length}</span></h2>
        <button type="button" class="hd-link-btn" data-view="widgets">${t(`查看全部 ${wids.length} 项`, `View all ${wids.length}`)}${hdIcon("arrowRight")}</button>
      </div>
      <div class="hd-grid">${featuredWidgets.map((item) => card(item, state, true)).join("")}</div>
    </section>
  `;

  return shell({
    activeNav: "overview",
    title: t("总览", "Overview"),
    subtitle: t("快捷管理桌面美化与组件", "Quick control for styles and widgets"),
    state,
    body,
    options,
  });
}

export function home(state, options = {}) {
  return overview(state, options);
}

export function catalog(state, isWidgets, options = {}) {
  if (!isWidgets && options.workspaceTab === "overview") {
    return overview(state, options);
  }
  const mods = visibleModules();
  const wids = visibleWidgets();
  const filter = options.widgetFilter === "enabled" ? "enabled" : "all";

  if (isWidgets) {
    const enabledCount = countEnabled(wids, state);
    const list = filter === "enabled" ? wids.filter((item) => itemRuntime(item, state).enabled) : wids;
    const body = `
      <div class="hd-filter-bar">
        <div class="hd-pills" role="tablist" aria-label="${t("筛选桌面组件", "Filter desktop widgets")}">
          <button type="button" role="tab" class="hd-pill${filter === "all" ? " is-active" : ""}" aria-selected="${filter === "all"}" data-widget-filter="all">${t("全部", "All")} (${wids.length})</button>
          <button type="button" role="tab" class="hd-pill${filter === "enabled" ? " is-active" : ""}" aria-selected="${filter === "enabled"}" data-widget-filter="enabled">${t("已开启", "Enabled")} (${enabledCount})</button>
        </div>
        <span class="hd-result-meta">${t(`当前显示 ${list.length} 项`, `Showing ${list.length}`)}</span>
      </div>
      <div class="hd-grid">${list.length
        ? list.map((item) => card(item, state, true)).join("")
        : `<div class="hd-empty">${hdIcon("widgets")}<strong>${t("还没有开启任何桌面组件", "No widgets enabled yet")}</strong><span>${t("切换到「全部」挑选并开启喜欢的组件", "Switch to All to enable widgets")}</span></div>`
      }</div>`;
    return shell({
      activeNav: "widgets",
      title: t("桌面组件", "Desktop widgets"),
      subtitle: t(`已开启 ${enabledCount} / ${wids.length}`, `${enabledCount} of ${wids.length} active`),
      state,
      body,
      options,
    });
  }

  const enabledCount = countEnabled(mods, state);
  const widEnabled = countEnabled(wids, state);
  const body = `
    <section class="hd-section">
      <div class="hd-section__head">
        <h2 class="hd-section__title">${t("系统级美化模块", "System style modules")} <span class="hd-section__count">${enabledCount}/${mods.length}</span></h2>
      </div>
      <div class="hd-grid hd-grid--modules">${mods.map((item) => card(item, state, false)).join("")}</div>
    </section>
    <section class="hd-section">
      <div class="hd-section__head">
        <h2 class="hd-section__title">${t("快捷入口", "Quick access")}</h2>
      </div>
      <button type="button" class="hd-banner-link" data-open="organizer" data-tone="sky">
        <span class="hd-banner-link__main"><span class="hd-card__icon">${hdIcon("organizer")}</span><strong>${t("图标收纳", "Icon organizer")}</strong></span>
        ${hdIcon("arrowRight")}
      </button>
      <button type="button" class="hd-banner-link" data-view="widgets" data-tone="emerald">
        <div class="hd-banner-link__main">
          <span class="hd-card__icon">${hdIcon("widgets")}</span>
          <div class="hd-banner-link__text">
            <strong>${t("桌面组件库", "Desktop widgets")}</strong>
            <span>${t(`共 ${wids.length} 款可独立启停的小组件（当前已开启 ${widEnabled} 项）：时间、日历、天气、待办、性能、设备电量、音乐等`, `${wids.length} independent widgets (${widEnabled} active): clock, calendar, weather, tasks, performance, battery, music & more`)}</span>
          </div>
        </div>
        <span class="hd-banner-link__cta">${t("浏览组件", "Browse")}${hdIcon("arrowRight")}</span>
      </button>
    </section>`;
  return shell({
    activeNav: "beauty",
    title: t(...navigationLabels.beauty),
    subtitle: t("任务栏、桌面图标、Dock 与灵动岛", "Taskbar, icons, Dock & Dynamic Island"),
    state,
    body,
    options,
  });
}

export function syncMusicDesktopControls(root, state, action = "music-toggle") {
  root.querySelectorAll(`[data-action="${action}"]`).forEach((button) => {
    button.classList.toggle("checked", state.enabled);
    button.setAttribute("aria-checked", String(state.enabled));
    button.disabled = state.pending;
    const cardEl = button.closest(".hd-card");
    if (cardEl) cardEl.classList.toggle("is-enabled", !!state.enabled);
  });
}

export function library(state, options = {}) {
  return catalog(state, false, options);
}

export function search(state, options = {}) {
  const pool = [...visibleModules(), ...visibleWidgets()];
  const result = searchCatalog(pool, state.query);
  const matches = searchSettings(state.query, state, {locale: getLanguage()});
  const pageItems = result.slice(0, SEARCH_PAGE_SIZE);
  const body = `
    <div class="hd-filter-bar">
      <span class="hd-result-meta">${t(`关键词 “${h(state.query)}” · 找到 ${matches.length + result.length} 项匹配`, `“${h(state.query)}” · ${matches.length + result.length} matching item(s)`)}</span>
    </div>
    <div class="hd-search-results">${matches.map(item => `<button type="button" data-setting-link="${h(item.id)}">${resultMarkup(item)}</button>`).join("")}</div>
    <div class="hd-grid">${pageItems.length || matches.length
      ? pageItems.map((item) => card(item, state, visibleWidgets().some((w) => w.id === item.id))).join("")
      : `<div class="hd-empty">${hdIcon("search")}<strong>${t("没有找到匹配的内容", "No matching content found")}</strong><span>${t("试试搜索「时钟」「Dock」「电量」「天气」或「待办」", "Try searching Clock, Dock, Battery, Weather or Todo")}</span></div>`
    }</div>`;
  return shell({
    activeNav: "",
    title: t("搜索结果", "Search results"),
    query: state.query,
    showBack: true,
    state,
    body,
    options,
  });
}

export function unavailablePage(title) {
  return `<div class="settings"><div class="settings-head">${back()}<div><h3>${h(title)}</h3><p>${t("该功能暂未接入", "This feature is not yet available")}</p></div></div><div class="settings-body"><p>${t(`此版本尚未接入${h(title)}，没有更改系统设置。`, `${h(title)} is not available in this version. System settings have not been changed.`)}</p></div></div>`;
}
