import test from "node:test";
import assert from "node:assert/strict";
import { initialState, reduce } from "../state.js";
import { home, toolbar, search, library } from "../pages.js";

test("initial view defaults directly to desktopBeauty without wallpaper tabs", () => {
  const state = initialState();
  assert.equal(state.view, "desktopBeauty");

  const bar = toolbar(state.view);
  assert.match(bar, /桌面美化/);
  assert.doesNotMatch(bar, /我的壁纸/);
  assert.doesNotMatch(bar, /官方壁纸/);
  assert.doesNotMatch(bar, /data-view="wallpaperLocal"/);
  assert.doesNotMatch(bar, /data-view="wallpaperOfficial"/);
  assert.doesNotMatch(bar, /data-view="home"/);
  assert.match(bar, /hd-topbar/);
});

test("home renders overview and retired wallpaper library view renders desktopBeauty catalog", () => {
  const state = initialState();
  const homeHtml = home(state);
  assert.match(homeHtml, /hd-shell/);
  assert.match(homeHtml, /hd-status-strip/);
  assert.match(homeHtml, /任务栏美化/);
  assert.doesNotMatch(homeHtml, /HomeHero/);
  assert.doesNotMatch(homeHtml, /WallpaperLibraryLayout/);

  const libHtml = library(state);
  assert.match(libHtml, /hd-shell/);
  assert.match(libHtml, /系统级美化模块/);
  assert.match(libHtml, /任务栏美化/);
  assert.doesNotMatch(libHtml, /HomeHero/);
  assert.doesNotMatch(libHtml, /WallpaperLibraryLayout/);
});

test("navigation normalizes home and wallpaper routes to desktopBeauty", () => {
  const state = reduce(initialState(), { type: "navigate", view: "clock" });
  for (const target of ["home", "wallpaperLocal", "wallpaperOfficial", "wallpaperDetail"]) {
    const next = reduce(state, { type: "navigate", view: target });
    assert.equal(next.view, "desktopBeauty");
  }
  const widgets = reduce(state, { type: "navigate", view: "widgets" });
  assert.equal(widgets.view, "widgets");
  const back = reduce(widgets, { type: "back" });
  assert.equal(back.view, "clock");
});

test("retired wallpaper, account and radial messages cannot recreate UI state", () => {
  const state = reduce(initialState(), { type: "request", scope: "dock" });
  for (const key of ["wallpaper", "wallpaperEngagement", "radial", "slide"]) {
    assert.equal(Object.hasOwn(state, key), false);
  }
  for (const type of ["account-state", "wallpaper-state", "wallpaper-engagement-state", "wallpaper-progress", "radial-state"]) {
    assert.equal(reduce(state, { type: "host", message: { type, revision: 10 } }), state);
  }
  assert.equal(reduce(state, { type: "navigate", view: "radial" }), state);
  assert.equal(reduce(state, { type: "unavailable", scope: "all" }).dockStatus, "unavailable");
});

test("search excludes wallpaper items and searches only desktop styles and widgets", () => {
  const state = {
    ...initialState(),
    query: "任务栏",
    wallpaper: {
      ...initialState().wallpaper,
      library: [{ id: "w1", title: "任务栏动态壁纸", kind: "video" }],
      catalog: [{ id: "w2", title: "任务栏官方壁纸", kind: "image" }],
    },
  };
  const html = search(state);
  assert.match(html, /任务栏美化/);
  assert.doesNotMatch(html, /任务栏动态壁纸/);
  assert.doesNotMatch(html, /任务栏官方壁纸/);
  assert.doesNotMatch(html, /我的壁纸/);
});
