import test, { afterEach } from "node:test";
import assert from "node:assert/strict";
import { existsSync } from "node:fs";
import { createHash } from "node:crypto";
import { createRequire } from "node:module";
import { setLanguage, getLanguage } from "../localization.js";
import { initialState, searchCatalog } from "../state.js";
import * as catalogData from "../catalog.js";
import * as pages from "../pages.js";
import { back } from "../dom.js";
import { clockPage, syncClockControls } from "../clock.js";
import { calendarPage, calendarStatus, calendarNotice, syncCalendarControls } from "../calendar.js";
import { performancePage, performanceStatus, performanceNotice, syncPerformanceControls } from "../performance.js";
import { almanacPage, almanacStatus, almanacNotice, syncAlmanacControls } from "../almanac.js";
import { weatherPage, weatherStatus, weatherNotice, weatherCities, syncWeatherControls } from "../weather.js";
import { organizerPage, organizerStatus, organizerNotice, syncOrganizerControls } from "../organizer.js";
import { desktopIconsPage, desktopIconsStatus, desktopIconsNotice, syncDesktopIconsControls } from "../desktop-icons.js";
import { taskbarPage, taskbarStatus, syncTaskbarControls, taskbarTransparencyPromptCopy } from "../taskbar.js";
import { validHostMessage } from "../bridge.js";

afterEach(() => setLanguage("zh-CN"));

const componentPages = {
  clock: clockPage, calendar: calendarPage, performance: performancePage,
  almanac: almanacPage, weather: weatherPage, organizer: organizerPage,
  icons: desktopIconsPage, taskbar: taskbarPage,
};
const componentSync = {
  clock: syncClockControls, calendar: syncCalendarControls, performance: syncPerformanceControls,
  almanac: syncAlmanacControls, weather: syncWeatherControls, organizer: syncOrganizerControls,
  icons: syncDesktopIconsControls, taskbar: syncTaskbarControls,
};
const componentTitles = {
  clock: ["时间", "Clock"], calendar: ["日历", "Calendar"], performance: ["性能", "Performance"],
  almanac: ["黄历", "Almanac"], weather: ["天气", "Weather"], organizer: ["图标收纳", "Icon organizer"],
  icons: ["图标隐藏", "Icon hiding"], taskbar: ["任务栏美化", "Taskbar appearance"],
};
// Optional DOM coverage uses the same existing development dependency as other UI tests.
const jsdomPath = process.env.LUME_JSDOM_PATH || process.env.LUME_JSDOM;

function renderCases(state = initialState()) {
  const cases = {
    home: () => pages.home(state),
    toolbar: () => pages.toolbar("wallpaperLocal", "天气 & <图标>"),
    catalog: () => pages.catalog(state, false),
    widgets: () => pages.catalog(state, true),
    library: () => pages.library({ ...state, view: "wallpaperLocal" }),
    search: () => pages.search({ ...state, query: "天气" }),
  };
  for (const [key, page] of Object.entries(componentPages)) {
    for (const tab of ["settings", "details"]) cases[`${key}-${tab}`] = () => page(state, tab);
  }
  return cases;
}

// 中文渲染基线：对齐当前 HaloDesk 页面结构，移除已下线的壁纸详情与 minimize 页面。
const chineseBaseline = {
  "home": "cef612d4db9cfa3da6caff8e972d8facf516c30ad87abc1fc1286c3c432754b7",
  "toolbar": "cd99ea80906858765519853943ba1a02c147af3563ec304ccd9033b1bfd791fc",
  "catalog": "03640789548d352b5e236e7ed32b9ea6d46e7e02511c23aed17ec20cc2f92f9c",
  "widgets": "923c948551c5855f7b3dbb330fc68ab14a03ff1f2d063ed3ba2c02c5f7cb7516",
  "library": "03640789548d352b5e236e7ed32b9ea6d46e7e02511c23aed17ec20cc2f92f9c",
  "search": "02ab88a19b7db68a954697325df9e8570daca6491a14cd7d4d302b0b9c94e400",
  "clock-settings": "0d87bad8888613f9bc5c24c6d143fb84692ea966b3bddf493a392ea3ea809abc",
  "clock-details": "12cb9be1a0bff082b888484bbf05f34800c5b45eb7edce9b9f7eeb6377c8b49e",
  "calendar-settings": "4f7707af672ab706e85ae2b2972b2cd93fb81c8016186a771b359efd527b06fb",
  "calendar-details": "2ca9b6e371f25013ca8e9d76b88a56b1a752aa7d93566d111e313a1409afc786",
  "performance-settings": "e2e60c6c9dc8adf2b31f5aba1f7d443b959275fc673580c7ef3b83294c12cd6b",
  "performance-details": "e1ecf0c7949dca7e0ce091a39cd40c1ba1a2a965f8725f4ce2da188d0c1657df",
  "almanac-settings": "ddddccde9563dad09ea54cd90dcd4173dc6da0654a2e5c415ccebcc2467ab52e",
  "almanac-details": "767c0fb67f23e10e501d7c2f3502a8e4af5939cff1cf20ba5972062de2ad5319",
  "weather-settings": "d2ec2288bd32c9648d5b71bf7509894754203c86e25511caa868d090aeac6d6a",
  "weather-details": "b8e74e704eb923004c5ae40f6da8084be1af9547f6df5da242eede3b9f0af53e",
  "organizer-settings": "64ce8faffe6447a1bbe3f0813f266c9a679a9848af82066d0da7457afbf5307b",
  "organizer-details": "b96670bc009535f1a44db4a5b165ef9193efd96dab8c1f1f22bd9b91438234ee",
  "icons-settings": "b05778a3073b4783397f9d1052a9d4145d8fed0b4a5f981cb1bdad5f338106eb",
  "icons-details": "54f48e7ad3c5348ab28ca5500c3f0181b38b5fc83dbb34097bdf07954835bd67",
  "taskbar-settings": "728b78fdc00e985c2edec0d96843ec5fd48c3842ad473f01858c425fa9b95c18",
  "taskbar-details": "713f4ecf40f819623a0128e0cd4a0eb0d43e6b576555954caa39f3526caaba5a",
};

function selectors(html) {
  return html.match(/\b(?:class|id|data-[\w-]+|role|style|value|min|max|step|aria-(?:checked|selected|current|expanded|controls))="[^"]*"/g);
}

test("localization exposes Simplified, Traditional, and English UI text", async () => {
  assert.ok(existsSync(new URL("../localization.js", import.meta.url)), "localization module exists");
  const { setLanguage, getLanguage, t } = await import("../localization.js");
  assert.equal(getLanguage(), "zh-CN");
  assert.equal(t("设置", "Settings"), "设置");
  assert.equal(setLanguage("en"), "en");
  assert.equal(getLanguage(), "en");
  assert.equal(t("设置", "Settings"), "Settings");
  assert.equal(t("用户原文"), "用户原文");
  assert.equal(setLanguage("zh-TW"), "zh-TW");
  assert.equal(t("设置", "Settings"), "設置");
  assert.equal(t("开机启动"), "開機啟動");
  for (const language of ["en-US", "zh", "", null, undefined, {}, "__proto__"]) {
    assert.equal(setLanguage(language), "zh-CN");
    assert.equal(getLanguage(), "zh-CN");
  }
  setLanguage("en");
  assert.equal(setLanguage("zh-CN"), "zh-CN");
  assert.equal(t("设置", "Settings"), "设置");
});

test("默认中文渲染与已确认的页面快照逐字节一致", () => {
  assert.equal(getLanguage(), "zh-CN");
  for (const [name, render] of Object.entries(renderCases())) {
    assert.equal(createHash("sha256").update(render()).digest("hex"), chineseBaseline[name], name);
  }
});

test("English navigation and search controls keep their original selectors", () => {
  const chinese = pages.toolbar("desktopBeauty", "天气");
  setLanguage("en");
  const html = pages.toolbar("desktopBeauty", "天气");
  for (const label of ["Desktop styles", "Search settings, e.g. Caps Lock", "Clear search"]) {
    assert.ok(html.includes(label), label);
  }
  assert.match(html, /value="天气"/);
  assert.deepEqual(selectors(html), selectors(chinese));
  assert.match(back(), /aria-label="Back"/);
});

test("catalog localizes only known module display fields and never mutates Chinese search data", () => {
  const raw = structuredClone([catalogData.modules, catalogData.widgets]);
  setLanguage("en");
  assert.equal(typeof catalogData.localizedItem, "function");
  const item = catalogData.widgets.find(entry => entry.id === "weather");
  const display = catalogData.localizedItem(item);
  assert.equal(display.id, "weather");
  assert.equal(display.title, "Weather");
  assert.notEqual(display.description, item.description);
  assert.equal(searchCatalog(catalogData.widgets, "天气")[0], item);
  assert.equal(searchCatalog(catalogData.widgets, "Weather").length, 0, "search data is intentionally unchanged");
  const userItem = { id: "weather", title: "天气", description: "用户的天气收藏" };
  assert.equal(catalogData.localizedItem(userItem), userItem);
  assert.deepEqual([catalogData.modules, catalogData.widgets], raw);
  const html = pages.catalog(initialState(), false) + pages.catalog(initialState(), true);
  for (const label of ["Taskbar appearance", "Icon hiding", "Desktop widgets",
    "Clock", "Calendar", "Weather", "Almanac", "Performance", "Desktop music", "Icon organizer"]) assert.ok(html.includes(label), label);
  assert.ok(!html.includes("macOS minimize animation"), "minimize animation hidden");
  assert.match(pages.search({ ...initialState(), query: "天气" }), />Weather<\/h3>/);
});

test("every component settings and details page resolves translations at render time", () => {
  const state = initialState();
  const keywords = {
    clock: ["Clock style", "Style 2"],
    calendar: ["Calendar style", "Style 1", "Style 2", "Text color", "Accent color"],
    performance: ["Performance", "Material", "Liquid glass", "Frosted glass"],
    almanac: ["Almanac", "Material"],
    weather: ["Weather", "Material"],
    organizer: ["Icon organizer", "Material", "Icon size"],
    icons: ["Auto-hide idle desktop icons", "Auto-hide delay", "Restore icons on any input"],
    taskbar: ["Taskbar transparency", "Automatically hide taskbar"],
  };
  for (const [key, page] of Object.entries(componentPages)) {
    const chinese = page(state);
    setLanguage("en");
    const html = page(state);
    assert.doesNotMatch(html, />Enable widget<|>Enable feature</, `${key} 不再显示内部主开关文案`);
    for (const label of [...keywords[key], "About", "Restore defaults"]) assert.ok(html.includes(label), `${key}: ${label}`);
    assert.deepEqual(selectors(html), selectors(chinese), key);
    assert.doesNotMatch(page(state, "details"), /[\u3400-\u9fff]/u, `${key}: English details`);
    setLanguage("zh-CN");
    assert.equal(page(state), chinese, key);
  }
});

test("known component status and recovery messages translate at the point of use", () => {
  setLanguage("en");
  for (const [scope, status, notice] of [
    ["calendar", calendarStatus, calendarNotice], ["performance", performanceStatus, performanceNotice],
    ["almanac", almanacStatus, almanacNotice], ["weather", weatherStatus, weatherNotice],
    ["organizer", organizerStatus, organizerNotice], ["icons", desktopIconsStatus, desktopIconsNotice],
  ]) {
    for (const value of ["loading", "saving", "unavailable", "error"]) {
      const state = { ...initialState(), [`${scope}Status`]: value, [`${scope}Error`]: value === "error" ? "runtime" : "" };
      if (value === "saving") assert.equal(status(state), "", `${scope}: saving has no notification`);
      else assert.ok(status(state), `${scope}: ${value}`);
      assert.doesNotMatch(status(state), /[\u3400-\u9fff]/u, `${scope}: ${value}`);
    }
    const saved = { ...initialState(), [`${scope}Status`]: "saved" };
    assert.match(notice(saved, { previousStatus: "saving" }), scope === "organizer" ? /organizer closed/i : /applied and saved/i);
    assert.equal(notice(saved, { previousStatus: "saving", hasInlineStatus: true }), null);
  }
  assert.doesNotMatch(taskbarStatus({ ...initialState(), taskbarStatus: "error", taskbarError: "core-start" }), /[\u3400-\u9fff]/u);
});

test("language round trips restore every captured page and leave user data untouched", () => {
  const state = initialState();
  state.weather.city = "shanghai";
  state.organizer.title = "我的收藏";
  const before = structuredClone(state), cities = structuredClone(weatherCities);
  for (const [name, render] of Object.entries(renderCases(state))) {
    const chinese = render();
    setLanguage("en");
    assert.notEqual(render(), chinese, name);
    setLanguage("zh-CN");
    assert.equal(render(), chinese, name);
  }
  setLanguage("en");
  assert.match(weatherPage(state), /<select id="weather-prefecture"/);
  assert.match(weatherPage(state), /<span id="weather-city"><span>Shanghai<\/span><\/span>/);
  assert.deepEqual(weatherCities, cities);
  assert.deepEqual(state, before);
});

test("partial clock updates use the active language", () => {
  const state = initialState();
  const span = {};
  const trigger = { setAttribute() {}, querySelector: () => span, nextElementSibling: { querySelectorAll: () => [] } };
  const clockRoot = {
    querySelectorAll: () => [],
    querySelector: selector => selector === "#clock-style" ? trigger : null,
  };
  state.clock.style = "mond";
  setLanguage("en");
  syncClockControls(clockRoot, state);
  assert.equal(span.textContent, "Style 2");
  setLanguage("zh-CN");
  syncClockControls(clockRoot, state);
  assert.equal(span.textContent, "样式二");
});

test("unavailable page translates only its chrome and escapes custom names", () => {
  setLanguage("en");
  assert.match(pages.unavailablePage("Custom <name>"), /Custom &lt;name&gt; is not available in this version/);
  assert.match(pages.search({ ...initialState(), query: "not-a-real-widget" }), /No matching content found/);
});

test("all defined component error codes and recovered settings stay reversible", () => {
  const cases = [
    ["calendar", calendarStatus, ["invalid", "runtime", "save", "rollback", "load"]],
    ["performance", performanceStatus, ["runtime", "save", "rollback"]],
    ["almanac", almanacStatus, ["runtime", "save", "rollback"]],
    ["weather", weatherStatus, ["runtime", "save", "rollback"]],
    ["organizer", organizerStatus, ["runtime", "save", "rollback", "editor", "open", "invalid", "target", "limit"]],
    ["icons", desktopIconsStatus, ["runtime", "input-busy", "visibility", "save", "rollback"]],
    ["taskbar", taskbarStatus, ["load", "save", "busy", "unsupported", "missing-payload", "payload-integrity",
      "conflict", "discover", "read-appearance", "apply-appearance", "read-auto-hide", "apply-auto-hide",
      "core-start", "core-exited", "core-stop", "cancelled", "recovery", "watch", "system-effects-disabled", "runtime", "framework-install", "core-access-denied",
      "core-restart-required", "core-attach-timeout", "core-effect-unconfirmed", "core-failure"]],
  ];
  for (const [scope, status, errors] of cases) {
    for (const error of errors) {
      const state = { ...initialState(), [`${scope}Status`]: "error", [`${scope}Error`]: error };
      const chinese = status(state);
      setLanguage("en");
      assert.ok(status(state), `${scope}: ${error}`);
      assert.doesNotMatch(status(state), /[\u3400-\u9fff]/u, `${scope}: ${error}`);
      assert.doesNotMatch(status(state), /applied and saved/i, `${scope}: no false success`);
      setLanguage("zh-CN");
      assert.equal(status(state), chinese, `${scope}: ${error}`);
    }
  }
  for (const [scope, status] of cases.filter(([scope]) => scope !== "taskbar")) {
    const state = { ...initialState(), [`${scope}Status`]: "recovered",
      [`${scope}LoadStatus`]: scope === "calendar" ? "recovered-backup" : "recovered" };
    setLanguage("en");
    assert.match(status(state), /restored from backup/i, scope);
    setLanguage("zh-CN");
    assert.match(status(state), /备份/, scope);
  }
  setLanguage("en");
  const enPrompt = taskbarTransparencyPromptCopy();
  assert.doesNotMatch(enPrompt.title + enPrompt.body + enPrompt.confirm + enPrompt.close, /[\u3400-\u9fff]/u);
  assert.match(enPrompt.body, /transparency/i);
  setLanguage("zh-CN");
  assert.equal(taskbarTransparencyPromptCopy().body, "请先关闭「任务栏透明化」，再更改任务栏隐藏设置。");
});

test("running component DOM retains language through pending, error and confirmed updates", {
  skip: !jsdomPath,
}, () => {
  const { JSDOM } = createRequire(import.meta.url)(jsdomPath);
  const dom = new JSDOM("<main></main>", { url: "https://lume.local/", pretendToBeVisual: true });
  const root = dom.window.document.querySelector("main");
  try {
    for (const [scope, page] of Object.entries(componentPages)) {
      const state = initialState(), sync = componentSync[scope];
      state[scope].enabled = true;
      state[scope].running = true;
      state.clock.style = "mond";
      state.calendar.theme = "split";
      state.weather.city = "shanghai";
      const statusKey = scope === "clock" ? "status" : `${scope}Status`;
      const errorKey = scope === "clock" ? "error" : `${scope}Error`;
      const toggleSelector = `[data-action="${scope === "clock" ? "toggle" : `${scope}-toggle`}"]`;
      for (const language of ["en", "zh-CN", "en", "zh-CN"]) {
        const english = language === "en";
        state[statusKey] = "saving";
        state[errorKey] = "";
        const pendingState = structuredClone(state);
        setLanguage(language);
        root.innerHTML = page(state) + pages.card({ id: scope, title: componentTitles[scope][Number(english)], toggle: true }, state);
        const surface = root.firstElementChild, toggle = root.querySelector(`.hd-card ${toggleSelector}`);
        const reset = surface.querySelector(`[data-action="${scope === "clock" ? "reset" : `${scope}-reset`}"]`);
        assert.equal(surface.querySelector(toggleSelector), null, `${scope} 内页没有主开关`);
        assert.equal(root.querySelector(".settings").getAttribute("aria-label"), componentTitles[scope][Number(english)], scope);
        assert.equal(toggle.getAttribute("aria-checked"), "true", scope);
        assert.equal(toggle.disabled, true, scope);
        assert.equal(reset.disabled, true, `${scope} 保存期间重置不可用`);
        sync(root, state);
        assert.deepEqual(state, pendingState, `${scope}: language does not change pending/native state`);
        if (scope === "taskbar") {
          const savingStatus = root.querySelector(".status");
          assert.equal(savingStatus.hidden, false, "taskbar: saving shows progress");
          assert.ok(savingStatus.textContent, "taskbar: saving progress is non-empty");
          if (english) assert.doesNotMatch(savingStatus.textContent, /[\u3400-\u9fff]/u, scope);
          else assert.match(savingStatus.textContent, /[\u3400-\u9fff]/u, scope);
        } else {
          assert.equal(root.querySelector(".status").textContent, "", `${scope}: saving is silent`);
          assert.equal(root.querySelector(".status").hidden, true, `${scope}: no saving status occupies the footer`);
        }

        state[statusKey] = "error";
        state[errorKey] = "runtime";
        sync(root, state);
        const status = root.querySelector(".status");
        assert.equal(status.getAttribute("role"), "alert", scope);
        assert.equal(status.hidden, false, scope);
        assert.ok(status.textContent, scope);
        if (english) assert.doesNotMatch(status.textContent, /[\u3400-\u9fff]/u, scope);
        else assert.match(status.textContent, /[\u3400-\u9fff]/u, scope);
        assert.equal(toggle.disabled, false, scope);
        assert.equal(reset.disabled, false, `${scope} 错误后恢复重置`);

        state[statusKey] = scope === "taskbar" ? "applied" : "saved";
        state[errorKey] = "";
        const confirmedState = structuredClone(state);
        sync(root, state);
        assert.equal(root.firstElementChild, surface, `${scope}: snapshots do not replace the page`);
        assert.equal(root.querySelector(toggleSelector), toggle, `${scope}: snapshots retain controls`);
        assert.equal(toggle.getAttribute("aria-checked"), "true", scope);
        assert.equal(toggle.disabled, false, scope);
        assert.equal(surface.querySelector('[data-action$="reset"]'), reset, `${scope} 保留内页控件节点`);
        assert.equal(reset.disabled, false, `${scope} 确认后重置可用`);
        assert.deepEqual(state, confirmedState, scope);
        for (const control of root.querySelectorAll('[role="combobox"]')) {
          const selected = control.nextElementSibling.querySelector('[aria-selected="true"]');
          assert.ok(selected, `${scope}: selected option is retained`);
          assert.equal(control.querySelector("span").textContent,
            selected.firstChild.textContent, `${scope}: trigger and menu keep the same language`);
        }
        if (scope === "weather") assert.ok(root.querySelector("#weather-location-mode"));
        if (scope === "clock") assert.equal(root.querySelector("#clock-style span").textContent, english ? "Style 2" : "样式二");
        if (scope === "calendar") assert.equal(root.querySelector("#calendar-theme span").textContent, english ? "Style 2" : "样式二");
        const material = root.querySelector(`#${scope}-material span`);
        if (material) {
          const labels = {
            none: english ? "No material" : "无材质",
            "frosted-glass": english ? "Frosted glass" : "磨砂玻璃",
            "liquid-glass": english ? "Liquid glass" : "液态玻璃",
            acrylic: english ? "Acrylic" : "亚克力材质",
          };
          assert.equal(material.textContent, labels[state[scope].material], scope);
        }
      }
    }
  } finally {
    dom.window.close();
  }
});

test("real app language callbacks rerender every component and roll back failed saves", {
  skip: !jsdomPath,
}, async () => {
  const { JSDOM, VirtualConsole } = createRequire(import.meta.url)(jsdomPath);
  const { installStartupBrowserApis } = await import("./startup-dom.mjs");
  const failures = [], virtualConsole = new VirtualConsole();
  virtualConsole.on("jsdomError", error => failures.push(error.message));
  const dom = new JSDOM('<div id="app"><header id="titlebar"></header><main id="content"></main><div id="notice" hidden></div></div>',
    { url: "https://lume.local/", pretendToBeVisual: true, virtualConsole });
  const originalGlobals = Object.fromEntries(["window", "document", "matchMedia"].map(key =>
    [key, Object.getOwnPropertyDescriptor(globalThis, key)]));
  globalThis.window = dom.window;
  globalThis.document = dom.window.document;
  globalThis.matchMedia = () => ({ matches: true });
  const { document, Event } = dom.window;
  const finishStartup = installStartupBrowserApis(dom.window);
  const listeners = new Set(), commands = [];
  let revision = 1;
  const snapshot = (language = "zh-CN", error = "") => ({
    version: 1, type: "app-settings-state", revision: revision++, language,
    performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'}, autostart: false, busy: false, error,
    update: { status: "idle", version: "", progress: 0 },
  });
  const receive = message => listeners.forEach(listener => listener({ data: message }));
  dom.window.chrome = { webview: {
    addEventListener(_, listener) { listeners.add(listener); },
    removeEventListener(_, listener) { listeners.delete(listener); },
    postMessage(command) {
      commands.push(command);
      if (command === "v1|ready") queueMicrotask(() => receive(snapshot()));
    },
  } };
  const find = selector => {
    const element = document.querySelector(selector);
    assert.ok(element, selector);
    return element;
  };
  try {
    await import("../app.js");
    await finishStartup(commands, true);
    await Promise.resolve();
    for (const scope of Object.keys(componentPages)) {
      receive({ version: 1, type: "navigate", page: scope });
      for (const language of ["en", "zh-CN"]) {
        receive(snapshot(language));
        assert.equal(getLanguage(), language, scope);
        assert.equal(document.documentElement.lang, language, scope);
        assert.equal(find(".settings").getAttribute("aria-label"), componentTitles[scope][Number(language === "en")], scope);
        assert.equal(find(".settings").dataset.settingsScope, scope, "language keeps the current component route");
      }
    }
    receive({ version: 1, type: "navigate", page: "clock" });
    find("[data-titlebar-settings]").click();
    const settingsRoot = find(".application-settings"), languageControl = find('[data-setting="language"]');
    const changeLanguage = language => {
      languageControl.value = language;
      languageControl.dispatchEvent(new Event("change", { bubbles: true }));
    };
    changeLanguage("en");
    assert.equal(getLanguage(), "en", "pending selection immediately sets the display language");
    assert.equal(find(".application-settings"), settingsRoot, "settings handles its own DOM without app remounting");
    receive(snapshot("zh-CN", "preferences-save"));
    assert.equal(getLanguage(), "zh-CN", "failed save rolls all page translations back");
    assert.equal(languageControl.value, "zh-CN");
    changeLanguage("en");
    receive(snapshot("en"));
    find("[data-settings-back]").click();
    assert.equal(find(".settings").getAttribute("aria-label"), "Clock", "return renders the retained component in English");
    receive({ version: 1, type: "settings", saved: false, error: "runtime",
      clock: { enabled: true, style: "mond", running: false, scale: 100, x: 10, y: 20,
        alpha: 255, color: 0xffffff, locked: false, customColor: false } });
    assert.match(find('[data-settings-scope="clock"] .status').textContent, /Could not start the desktop clock/);
    assert.equal(find("#clock-style span").textContent, "Style 2");
    receive(snapshot("zh-CN"));
    assert.equal(find(".settings").getAttribute("aria-label"), "时间");
    assert.match(find('[data-settings-scope="clock"] .status').textContent, /桌面时钟启动失败/);
    assert.equal(find("#clock-style span").textContent, "样式二");
    assert.deepEqual(commands.filter(command => typeof command === "string" && command !== "v1|performance|resource-snapshot" &&
      /^v1\|(clock|calendar|performance|almanac|weather|organizer|icons|taskbar)\|/.test(command)), [],
    "switching language never sends component settings or restart commands");
    assert.deepEqual(failures, []);
  } finally {
    dom.window.dispatchEvent(new Event("beforeunload"));
    dom.window.close();
    for (const [key, descriptor] of Object.entries(originalGlobals)) {
      if (descriptor) Object.defineProperty(globalThis, key, descriptor);
      else delete globalThis[key];
    }
  }
});

let feedbackAppId = 0;
const flushFeedback = async () => {
  for (let index = 0; index < 8; index++) await Promise.resolve();
};

async function withFeedbackApp(exercise, { startupFailure = false } = {}) {
  setLanguage("zh-CN");
  const { JSDOM, VirtualConsole } = createRequire(import.meta.url)(jsdomPath);
  const { installStartupBrowserApis } = await import("./startup-dom.mjs");
  const failures = [], virtualConsole = new VirtualConsole();
  virtualConsole.on("jsdomError", error => failures.push(error.message));
  const dom = new JSDOM('<div id="app"><header id="titlebar"></header><main id="content"></main><div id="notice" hidden></div></div>',
    { url: "https://lume.local/", pretendToBeVisual: true, virtualConsole });
  const originals = Object.fromEntries(["window", "document", "matchMedia"].map(key =>
    [key, Object.getOwnPropertyDescriptor(globalThis, key)]));
  globalThis.window = dom.window;
  globalThis.document = dom.window.document;
  globalThis.matchMedia = () => ({ matches: true });
  const { document, Event } = dom.window;
  const finishStartup = installStartupBrowserApis(dom.window);
  let rejectFonts, offline = false, revision = 1;
  if (startupFailure) document.fonts.ready = new Promise((_, reject) => { rejectFonts = reject; });
  dom.window.Range.prototype.getBoundingClientRect = () => ({ width: 160 });
  const listeners = new Set(), commands = [];
  const receive = message => {
    assert.equal(validHostMessage(message), true, `valid test snapshot: ${message.type}`);
    listeners.forEach(listener => listener({ data: message }));
  };
  const language = value => receive({
    version: 1, type: "app-settings-state", revision: revision++, language: value,
    performanceSettings: { fullscreenBehavior: "pause", focusBehavior: "ignore", batteryBehavior: "ignore", powerSaverBehavior: "ignore", remoteDesktopBehavior: "pause", restartAfterLockScreen: false, displayPausePolicy: "per-display", algorithm: "grid" },
    autostart: false, busy: false, error: "",
    update: { status: "idle", version: "", progress: 0 },
  });
  dom.window.chrome = { webview: {
    addEventListener(_, listener) { listeners.add(listener); },
    removeEventListener(_, listener) { listeners.delete(listener); },
    postMessage(command) {
      if (offline) throw Error("host disconnected");
      commands.push(command);
      if (command === "v1|ready") queueMicrotask(() => language("zh-CN"));
    },
  } };
  const find = selector => {
    assert.deepEqual(failures, [], "page handlers must not throw before checking their rendered feedback");
    const element = document.querySelector(selector);
    assert.ok(element, selector);
    return element;
  };
  try {
    await import(`../app.js?localization-feedback=${feedbackAppId++}`);
    if (!startupFailure) await finishStartup(commands, true);
    await exercise({
      document, Event, receive, commands, find, language,
      offline: value => { offline = value; },
      failStartup: async () => { rejectFonts(Error("missing local resource")); await flushFeedback(); },
    });
    assert.deepEqual(failures, []);
  } finally {
    dom.window.dispatchEvent(new Event("beforeunload"));
    dom.window.close();
    for (const [key, descriptor] of Object.entries(originals)) {
      if (descriptor) Object.defineProperty(globalThis, key, descriptor);
      else delete globalThis[key];
    }
  }
}

test("startup resource failures use the active language and never report ready", {
  skip: !jsdomPath,
}, async () => {
  for (const value of ["en", "zh-CN"]) {
    await withFeedbackApp(async ({ language, failStartup, find, commands }) => {
      language(value);
      await failStartup();
      assert.equal(find("#notice").hidden, false);
      assert.equal(find("#notice").textContent, value === "en"
        ? "Could not load home page resources. Check the UI resources in the installation package."
        : "首页资源加载失败，请检查安装包内的界面资源。");
      assert.equal(commands.includes("v1|ready"), false);
    }, { startupFailure: true });
  }
});
