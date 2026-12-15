import test from "node:test";
import assert from "node:assert/strict";
import { initialState, reduce } from "../state.js";
import { home, toolbar, search, library, wallpaperDetail } from "../pages.js";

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
  assert.match(bar, /--tab-count:1/);
});

test("home and retired wallpaper views all render desktopBeauty catalog", () => {
  const state = initialState();
  for (const fn of [home, library, wallpaperDetail]) {
    const html = fn(state);
    assert.match(html, /DesktopBeautyLayout/);
    assert.match(html, /任务栏美化/);
    assert.doesNotMatch(html, /HomeHero/);
    assert.doesNotMatch(html, /WallpaperLibraryLayout/);
  }
});

test("navigation normalizes home and wallpaper routes to desktopBeauty", () => {
  let state = initialState();
  for (const target of ["home", "wallpaperLocal", "wallpaperOfficial", "wallpaperDetail"]) {
    const next = reduce(state, { type: "navigate", view: target });
    assert.equal(next.view, "desktopBeauty");
  }
  const widgets = reduce(state, { type: "navigate", view: "widgets" });
  assert.equal(widgets.view, "widgets");
  const back = reduce(widgets, { type: "back" });
  assert.equal(back.view, "desktopBeauty");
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
