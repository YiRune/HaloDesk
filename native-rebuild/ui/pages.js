import { escapeHTML as h, back, toggle } from "./dom.js";
import { modules, widgets, localizedItem } from "./catalog.js";
import { t } from "./localization.js";
import { searchCatalog, taskbarDisplayedPreferences, organizerDisplayedEnabled } from "./state.js";
import { organizerStatus } from "./organizer.js";

const SEARCH_PAGE_SIZE = 24;

export function toolbar(active = "desktopBeauty", query = "") {
  const views = ["desktopBeauty"];
  const activeView = views.includes(active) ? active : views[0];
  const labels = [t("桌面美化", "Desktop styles")];
  return `<div class="ModuleToolbar"><div class="toolbar-side left"></div><nav class="HomeModuleTabs" style="--tab-count:${views.length}" aria-label="${t("模块导航","Module navigation")}"><span class="HomeModuleHighlight" style="transform:translateX(${views.indexOf(activeView) * 100}%)"></span>${views.map((view, i) => `<button class="module-tab${view === activeView ? " active" : ""}" data-view="${view}" ${view === activeView ? 'aria-current="page"' : ""}>${labels[i]}</button>`).join("")}</nav><div class="toolbar-side right">${searchBox(query)}</div></div>`;
}
export function searchBox(query = "") {
  const label=t("搜索桌面美化、组件","Search desktop styles and widgets");
  return `<form class="ModuleSearch" role="search"><svg width="15" height="15" viewBox="0 0 24 24" aria-hidden="true"><circle cx="10.5" cy="10.5" r="7" fill="none" stroke="currentColor" stroke-width="2.8"/><path d="m16 16 5 5" stroke="currentColor" stroke-width="2.8"/></svg><input class="SearchInput" name="q" autocomplete="off" spellcheck="false" placeholder="${label}" aria-label="${label}" value="${h(query)}"><button type="button" class="SearchClear" data-action="clear" aria-label="${t("清除搜索","Clear search")}" ${query ? "" : "hidden"}>×</button></form>`;
}
export function home(state) {
  return catalog(state, false);
}
export function card(item, state, isWidget = false) {
  const display=localizedItem(item);
  const supported = ["clock","calendar","performance","deviceBattery","pomodoro","countdown","moments","spectrum","almanac","todayTodo","weather","organizer","icons","taskbar","dock","dynamicIsland","music"].includes(item.id);
  const preferences = item.id==='music'?state.musicDesktop:item.id==='taskbar'?taskbarDisplayedPreferences(state):state[item.id];
  const enabled = item.id==='organizer'?organizerDisplayedEnabled(state):supported && !!preferences?.enabled;
  const status = item.id === "clock" ? state.status : state[`${item.id}Status`];
  const pending = item.id==='music'?!!preferences?.pending:
    status === "saving" || (["taskbar","dock","dynamicIsland"].includes(item.id) && status === "loading");
  const action = item.id === "clock" ? "toggle" : supported ? `${item.id}-toggle` : "unsupported";
  const busyLabel=item.id==='organizer'?`<span class="organizer-pending" data-organizer-pending role="status" ${pending?'':'hidden'}>${pending?h(organizerStatus(state)):''}</span>`:'';
  const control=toggle(enabled, display.title, action, supported ? pending : true);
  const organizerControl=item.id==='organizer'?control.replace('<button ',`<button aria-busy="${pending}" title="${pending?h(organizerStatus(state)):''}" `):control;
  return `<article class="Card" aria-label="${h(display.title)}${isWidget ? t("组件"," widget") : t("模块"," module")}${t("卡片"," card")}"><button class="OpenButton" data-open="${item.id}" aria-label="${h(t(`打开${display.title}设置`,`Open ${display.title} settings`))}"><h3 class="Title">${h(display.title)}</h3><p class="Description">${h(display.description)}</p></button>${isWidget || item.toggle ? `<div class="Toggle">${busyLabel}${organizerControl}</div>` : ""}</article>`;
}
export function catalog(state, isWidgets) {
  return `<div class="ExperienceRoot${isWidgets ? " widget-catalog" : ""}">${isWidgets ? "" : toolbar("desktopBeauty")}<div class="MarketShell"><section class="DesktopBeautyLayout">${isWidgets ? `<div class="list-back">${back(t("返回桌面美化","Back to desktop styles"))}</div>` : ""}<div class="CardGrid" role="region" aria-label="${isWidgets ? t("组件列表","Widgets") : t("桌面美化模块","Desktop styles")}">${(isWidgets ? widgets : modules).filter(item=>!item.hidden).map((item) => card(item, state, isWidgets)).join("")}</div></section></div></div>`;
}
export function syncMusicDesktopControls(root,state,action='music-toggle') {
  root.querySelectorAll(`[data-action="${action}"]`).forEach(button=>{
    button.classList.toggle('checked',state.enabled);
    button.setAttribute('aria-checked',String(state.enabled));
    button.disabled=state.pending;
  });
}
export function library(state) {
  return catalog(state, false);
}
export function search(state) {
  const result=searchCatalog([...modules.filter(item=>!item.hidden),...widgets.filter(item=>!item.hidden)],state.query);
  const pageItems=result.slice(0,SEARCH_PAGE_SIZE);
  return `<div class="ExperienceRoot"><div class="MarketShell"><section class="SearchResultsLayout wallpaper-search-results"><div class="SearchResultsHead">${back()}<div class="SearchResultsSearch">${searchBox(state.query)}</div></div><div class="wallpaper-grid">${pageItems.length?pageItems.map(item=>card(item,state,widgets.some(widget=>widget.id===item.id))).join(""):`<div class="empty">${t("没有找到匹配的内容","No matching content found")}</div>`}</div><p class="availability">${t("搜索范围：桌面美化模块与桌面组件","Search scope: Desktop styles and widgets")}</p></section></div></div>`;
}
export function unavailablePage(title) {
  return `<div class="settings"><div class="settings-head">${back()}<div><h3>${h(title)}</h3><p>${t("该功能暂未接入","This feature is not yet available")}</p></div></div><div class="settings-body"><p>${t(`此版本尚未接入${h(title)}，没有更改系统设置。`,`${h(title)} is not available in this version. System settings have not been changed.`)}</p></div></div>`;
}
