import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { initialState } from "../state.js";
import { overview, catalog, search, home } from "../pages.js";
import { hdIcon, HALODESK_LOGO } from "../halodesk-icons.js";
import { getSavedThemeMode, resolveTheme, applyTheme, createThemeController } from "../halodesk-theme.js";

function memoryStorage(initial = {}) {
  const map = new Map(Object.entries(initial));
  return {
    getItem: (k) => (map.has(k) ? map.get(k) : null),
    setItem: (k, v) => map.set(k, String(v)),
  };
}

test("halodesk-theme resolves and persists dark, light and system modes", () => {
  const storage = memoryStorage();
  const doc = { documentElement: { dataset: {} } };
  const lightWin = { matchMedia: () => ({ matches: true, addEventListener() {}, removeEventListener() {} }) };

  assert.equal(getSavedThemeMode(storage), "dark");
  assert.equal(resolveTheme("system", lightWin), "halodesk-light");
  assert.equal(resolveTheme("dark", lightWin), "halodesk-dark");
  assert.equal(applyTheme("light", doc, lightWin), "halodesk-light");
  assert.equal(doc.documentElement.dataset.uiTheme, "halodesk-light");

  const changes = [];
  const controller = createThemeController({ doc, win: lightWin, storage, onChange: (e) => changes.push(e) });
  assert.equal(controller.getMode(), "dark");
  assert.equal(controller.isDark(), true);
  assert.equal(controller.toggle(), "halodesk-light");
  assert.equal(storage.getItem("halodesk-ui-theme"), "light");
  assert.equal(controller.setMode("system"), "halodesk-light");
  assert.equal(changes.length, 2);
  controller.dispose();
});

test("halodesk-icons returns valid SVG markup for logo and known items", () => {
  assert.match(HALODESK_LOGO, /^<svg\b/);
  for (const name of ["overview", "beauty", "widgets", "settings", "taskbar", "dock", "dynamicIsland", "clock", "deviceBattery", "organizer"]) {
    assert.match(hdIcon(name), /^<svg class="hd-icon"/);
  }
});

test("overview renders persistent HaloDesk sidebar, hero stats and core cards", () => {
  const state = {
    ...initialState(),
    dock: { ...initialState().dock, enabled: true },
    clock: { ...initialState().clock, enabled: true },
  };
  const html = overview(state, { themeResolved: "halodesk-dark" });
  assert.match(html, /class="hd-shell"/);
  assert.match(html, /class="hd-sidebar"/);
  assert.match(html, /data-workspace="overview"/);
  assert.match(html, /data-workspace="beauty"/);
  assert.match(html, /data-view="widgets"/);
  assert.match(html, /data-action="toggle-theme"/);
  assert.match(html, /data-action="open-app-settings"/);
  assert.match(html, /class="hd-status-strip"/);
  assert.match(html, /hd-card is-enabled/);
  assert.equal(home(state, { themeResolved: "halodesk-dark" }), html);
});

test("widgets catalog supports enabled filter and empty state", () => {
  const emptyState = initialState();
  const filteredEmpty = catalog(emptyState, true, { widgetFilter: "enabled", themeResolved: "halodesk-light" });
  assert.match(filteredEmpty, /data-widget-filter="enabled"/);
  assert.match(filteredEmpty, /还没有开启任何桌面组件/);

  const withClock = { ...emptyState, clock: { ...emptyState.clock, enabled: true } };
  const filteredOne = catalog(withClock, true, { widgetFilter: "enabled", themeResolved: "halodesk-light" });
  assert.match(filteredOne, /data-open="clock"/);
  assert.doesNotMatch(filteredOne, /data-open="weather"/);
  assert.match(filteredOne, /曜石深色/);
});

test("search view renders inside HaloDesk shell with matching cards and empty fallback", () => {
  const state = { ...initialState(), query: "Dock" };
  const html = search(state, { themeResolved: "halodesk-dark" });
  assert.match(html, /class="hd-shell"/);
  assert.match(html, /data-open="dock"/);
  assert.match(html, /data-action="back"/);

  const none = search({ ...initialState(), query: "zzz-not-found-zzz" });
  assert.match(none, /没有找到匹配的内容/);

  const xss = search({ ...initialState(), query: `<img src=x onerror="alert(1)">` });
  assert.doesNotMatch(xss, /<img src=x/);
  assert.match(xss, /&lt;img src=x onerror=&quot;alert\(1\)&quot;&gt;/);
});

test("shell paints sidebar fill on #app and pins vertical line-heights for low-scale stability", () => {
  const shellCss = readFileSync(new URL("../halodesk-ui-shell.css", import.meta.url), "utf8");
  const settingsCss = readFileSync(new URL("../halodesk-ui-settings.css", import.meta.url), "utf8");
  const componentsCss = readFileSync(new URL("../halodesk-ui-components.css", import.meta.url), "utf8");

  // Single rounded clip-path AA pass: sidebar background moves to #app gradient.
  assert.match(shellCss, /--hd-sidebar-width:\s*224px;/);
  assert.match(shellCss, /linear-gradient\(90deg,\s*var\(--hd-sidebar\) 0 var\(--hd-sidebar-width\),\s*var\(--hd-bg\) var\(--hd-sidebar-width\)\);/);
  assert.match(shellCss, /\.hd-shell\s*\{[^}]*grid-template-columns:\s*var\(--hd-sidebar-width\) minmax\(0, 1fr\);/s);
  assert.match(shellCss, /\.hd-sidebar\s*\{[^}]*background:\s*transparent;/s);
  assert.match(componentsCss, /@media \(max-width: 1020px\)\s*\{\s*#app\s*\{\s*--hd-sidebar-width:\s*188px;/s);
  assert.match(componentsCss, /@media \(max-width: 840px\)\s*\{\s*#app\s*\{\s*--hd-sidebar-width:\s*68px;/s);

  // Explicit pixel line-heights eliminate Chromium DPR rounding drift on home & beauty pages.
  for (const [css, selector] of [
    [shellCss, /\.hd-topbar__title\s*\{[^}]*line-height:\s*\d+px;/s],
    [shellCss, /\.hd-topbar__subtitle\s*\{[^}]*line-height:\s*\d+px;/s],
    [shellCss, /\.hd-stat-chip\s*\{[^}]*line-height:\s*\d+px;/s],
    [shellCss, /\.hd-hero__eyebrow\s*\{[^}]*line-height:\s*\d+px;/s],
    [shellCss, /\.hd-section__title\s*\{[^}]*line-height:\s*\d+px;/s],
    [shellCss, /\.hd-link-btn\s*\{[^}]*line-height:\s*\d+px;/s],
    [settingsCss, /\.hd-banner-link\s*\{[^}]*min-height:\s*\d+px;/s],
    [settingsCss, /\.hd-banner-link__text strong\s*\{[^}]*line-height:\s*\d+px;/s],
    [settingsCss, /\.hd-banner-link__text span\s*\{[^}]*line-height:\s*\d+px;/s],
    [settingsCss, /\.hd-card__title\s*\{[^}]*line-height:\s*\d+px;/s],
    [settingsCss, /\.hd-card__desc\s*\{[^}]*line-height:\s*\d+px;/s],
  ]) {
    assert.match(css, selector);
  }
});
