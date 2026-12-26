import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { isWindowDragTarget } from "../window-interaction.js";
import { home, catalog, library, search } from "../pages.js";
import { initialState } from "../state.js";
import { settingsFrame } from "../settings-frame.js";

// Like dom-integration.mjs, reuse an external development dependency, never a
// shipped one. Set LUME_JSDOM_PATH to the absolute path to jsdom/lib/api.js.
const jsdomPath = process.env.LUME_JSDOM_PATH;
const JSDOM = jsdomPath ? createRequire(import.meta.url)(jsdomPath).JSDOM : null;
const indexHtml = readFileSync(new URL("../index.html", import.meta.url), "utf8");
const domTest = (name, run) => test(name, {
  skip: !JSDOM && "Set LUME_JSDOM_PATH to run the real DOM hit tests",
}, run);

function mount(t, markup) {
  const dom = new JSDOM(indexHtml, { url: "https://lume.local/" });
  const previousElement = Object.getOwnPropertyDescriptor(globalThis, "Element");
  globalThis.Element = dom.window.Element;
  t.after(() => {
    if (previousElement) Object.defineProperty(globalThis, "Element", previousElement);
    else delete globalThis.Element;
    dom.window.close();
  });
  const root = dom.window.document.querySelector("#content");
  root.innerHTML = markup;
  return { window: dom.window, document: dom.window.document, root };
}

function expectTargets(root, selectors, expected) {
  for (const selector of selectors) {
    const targets = root.querySelectorAll(selector);
    assert.ok(targets.length, `Fixture must contain ${selector}`);
    for (const target of targets) {
      assert.equal(isWindowDragTarget(target), expected, target.outerHTML);
    }
  }
}

test("non-DOM values cannot start a window drag", () => {
  for (const target of [
    null, undefined, 0, "HomeRoot", {}, { closest: () => null },
    { ownerDocument: { defaultView: {} } },
    { ownerDocument: { defaultView: { Element: {} } } },
  ]) {
    assert.equal(isWindowDragTarget(target), false);
  }
});

domTest("overview header, sidebar and empty content are drag surfaces while cards and nav buttons are not", (t) => {
  const { root } = mount(t, home(initialState()));
  assert.equal(isWindowDragTarget(root), true);
  expectTargets(root, [
    ".hd-topbar", ".hd-topbar__title", ".hd-sidebar", ".hd-brand",
    ".hd-content", ".hd-status-strip", ".hd-section",
  ], true);
  expectTargets(root, [
    ".hd-nav__item", ".ModuleSearch", ".SearchInput", ".hd-card",
    ".hd-card__open", ".switch",
  ], false);
});

for (const widgets of [false, true]) {
  domTest(`${widgets ? "widget" : "module"} catalog margins drag but cards and controls do not`, (t) => {
    const { root } = mount(t, catalog(initialState(), widgets));
    expectTargets(root, [
      ".hd-topbar", ".hd-sidebar", ".hd-content",
    ], true);
    expectTargets(root, [
      ".hd-card", ".hd-card__open", ".hd-nav__item", ".ModuleSearch",
    ], false);
  });
}

domTest("retired library route renders catalog with draggable chrome and protected cards", (t) => {
  const { root } = mount(t, library(initialState()));
  expectTargets(root, [".hd-topbar", ".hd-sidebar", ".hd-content"], true);
  expectTargets(root, [".hd-card", ".hd-card__open", ".ModuleSearch"], false);
});

domTest("search margins and header gaps drag without claiming results or the search field", (t) => {
  const { root } = mount(t, search({ ...initialState(), query: "任务栏" }));
  expectTargets(root, [".hd-topbar", ".hd-sidebar", ".hd-content"], true);
  expectTargets(root, [".ModuleSearch", ".SearchInput", ".hd-card", ".hd-back-chip"], false);
});

domTest("settings pages do not become draggable through their scrollable padding or card", (t) => {
  const { root } = mount(t, settingsFrame({
    title: "Settings", description: "Description", tab: "settings",
    body: '<div class="HomeRoot">Editable setting</div>',
  }));
  expectTargets(root, [
    ".settings", ".settings-card", ".settings-body", ".HomeRoot",
    ".settings-side-nav__back", ".hd-info-pill",
  ], false);
  // settings-side-nav / hd-subbar is intentionally in dragHeaderSelector.
  expectTargets(root, [".settings-side-nav"], true);
});

domTest("an allowed ancestor never implicitly permits unknown content or text", (t) => {
  const { root, document } = mount(t, `<div class="HomeRoot">
    <div id="unknown">Content</div><h2>Title</h2><span>Text</span>
    <svg><path></path></svg><img alt="Content"><video></video>
  </div>`);
  expectTargets(root, ["#unknown", "h2", "span", "svg", "path", "img", "video"], false);
  assert.equal(isWindowDragTarget(document.body), false);
  assert.equal(isWindowDragTarget(document.documentElement), false);
  assert.equal(isWindowDragTarget(document), false);
  assert.equal(isWindowDragTarget(root.querySelector("#unknown").firstChild), false);
});

domTest("preview classes outside the home background cannot opt content into dragging", (t) => {
  const { root } = mount(t, '<div class="preview"><img class="preview-image"></div>');
  expectTargets(root, [".preview", ".preview-image"], false);
});

const blockedRegions = [
  "HomeModuleTabs", "ModuleSearch", "HomeDots", "HomeHoverOverlay",
  "Card", "CardGrid",
  "settings-group", "settings-card", "settings-body", "application-settings__body",
  "lume-titlebar__controls",
];
domTest("interaction regions override allowed classes on both the target and its ancestors", (t) => {
  const { root } = mount(t, blockedRegions.map(name => `
    <div class="${name} HomeRoot"><div class="MarketShell"></div></div>
  `).join(""));
  expectTargets(root, [".HomeRoot", ".MarketShell"], false);
});

const nativeControls = [
  '<button class="HomeRoot" disabled><span class="MarketShell"></span></button>',
  '<a class="HomeRoot" href="#"><span class="MarketShell"></span></a>',
  '<input class="HomeRoot" readonly>',
  '<textarea class="HomeRoot"></textarea>',
  '<select class="HomeRoot"><option>Choice</option></select>',
  '<label class="HomeRoot"><span class="MarketShell"></span></label>',
  '<form class="HomeRoot"><div class="MarketShell"></div></form>',
  '<details class="HomeRoot"><summary class="MarketShell">More</summary></details>',
  '<video class="HomeRoot" controls></video>',
  '<audio class="HomeRoot" controls></audio>',
  '<iframe class="HomeRoot"></iframe>',
];
domTest("native controls and disabled or read-only controls always win over blank-surface classes", (t) => {
  const { root } = mount(t, nativeControls.join(""));
  expectTargets(root, [".HomeRoot", ".MarketShell"], false);
});

const interactiveRoles = [
  "button", "link", "textbox", "checkbox", "switch", "radio", "slider", "spinbutton",
  "combobox", "listbox", "option", "tab", "tablist", "menu", "menubar", "menuitem",
  "menuitemcheckbox", "menuitemradio", "scrollbar", "tree", "treeitem", "grid", "gridcell",
  "dialog",
];
domTest("ARIA widgets including custom scrollbars never start a window drag", (t) => {
  const { root } = mount(t, interactiveRoles.map(role => `
    <div class="HomeRoot" role="${role}"><span class="MarketShell"></span></div>
  `).join(""));
  expectTargets(root, [".HomeRoot", ".MarketShell"], false);
});

domTest("focusable, draggable, resize and explicit no-drag regions cannot opt into window dragging", (t) => {
  const attributes = [
    'tabindex="0"', 'tabindex="-1"', 'draggable="true"',
    "data-no-drag", 'data-no-drag="false"', 'data-resize-edge="right"',
  ];
  const { root } = mount(t, attributes.map(attribute => `
    <div class="HomeRoot" ${attribute}><span class="MarketShell"></span></div>
  `).join(""));
  expectTargets(root, [".HomeRoot", ".MarketShell"], false);
});

for (const value of ["", "true", "TRUE", "plaintext-only"]) {
  domTest(`contenteditable=${JSON.stringify(value)} protects itself and nested editable or noneditable children`, (t) => {
    const { root } = mount(t, `<div class="HomeRoot" contenteditable="${value}">
      <div class="MarketShell"></div>
      <div class="ExperienceRoot" contenteditable="false"></div>
    </div>`);
    expectTargets(root, [".HomeRoot", ".MarketShell", ".ExperienceRoot"], false);
  });
}

domTest("explicit noneditable and nondraggable attributes do not disable a genuine blank surface", (t) => {
  const { root } = mount(t, '<div class="HomeRoot" contenteditable="false" draggable="false"></div>');
  expectTargets(root, [".HomeRoot"], true);
});

for (const overflow of ["overflow: auto", "overflow: scroll", "overflow-y: auto", "overflow-x: scroll"]) {
  domTest(`${overflow} reserves both the native scrollbar target and nested blank surfaces for scrolling`, (t) => {
    const { root } = mount(t, `<div class="HomeRoot" style="${overflow}">
      <div class="MarketShell"></div>
    </div>`);
    expectTargets(root, [".HomeRoot", ".MarketShell"], false);
  });
}

domTest("stylesheet-defined scroll containers also protect descendant blank surfaces", (t) => {
  const { root } = mount(t, `<style>.scroller { overflow-y: scroll; }</style>
    <div class="scroller"><div class="HomeRoot"></div></div>`);
  expectTargets(root, [".HomeRoot"], false);
});

domTest("non-scrollable clipping used by the real page layouts does not disable dragging", (t) => {
  const { root } = mount(t, `<div class="HomeRoot" style="overflow: hidden">
    <div class="MarketShell" style="overflow: clip"></div>
  </div>`);
  expectTargets(root, [".HomeRoot", ".MarketShell"], true);
});

domTest("DOM hit testing uses the target document without requiring a global Element constructor", (t) => {
  const { root } = mount(t, '<div class="HomeRoot"></div>');
  delete globalThis.Element;
  expectTargets(root, [".HomeRoot"], true);
});
