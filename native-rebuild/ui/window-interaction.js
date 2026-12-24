const blankSurfaceSelector = [
  "#app",
  "#content",
  ".HomeRoot",
  ".ExperienceRoot",
  ".HomeHero",
  ".HomeHero > .preview",
  ".HomeHero > .preview > .preview-image",
  ".ModuleToolbar",
  ".ModuleToolbar > .toolbar-side",
  ".MarketShell",
  ".DesktopBeautyLayout",
  ".DesktopBeautyLayout > .list-back",
  ".WallpaperLibraryLayout",
  ".WallpaperLibraryLayout > .wallpaper-library-footer",
  ".SearchResultsLayout",
  ".SearchResultsHead",
  ".hd-topbar",
  ".hd-topbar__left",
  ".hd-topbar__title",
  ".hd-topbar__subtitle",
  ".hd-sidebar",
  ".hd-brand",
  ".hd-brand__text",
  ".hd-brand__name",
  ".hd-brand__tag",
  ".hd-content",
  ".hd-hero",
  ".hd-status-strip",
  ".hd-section",
  ".settings-side-nav",
  ".hd-subbar",
  ".hd-subbar__left",
  ".settings-side-nav__title",
  ".settings-side-nav__tabs",
  ".application-settings__nav",
  ".application-settings__title-row",
].join(", ");

const dragHeaderSelector = ".hd-topbar, .settings-side-nav, .hd-subbar, .application-settings__nav, .hd-sidebar";

const excludedSelector = [
  "button",
  "a",
  "input",
  "textarea",
  "select",
  "option",
  "label",
  "form",
  ".ModuleSearch",
  "details",
  "summary",
  "video",
  "audio",
  "iframe",
  "[contenteditable]:not([contenteditable='false' i])",
  "[tabindex]",
  "[draggable='true' i]",
  "[data-no-drag]",
  "[data-resize-edge]",
  ...[
    "button", "link", "textbox", "checkbox", "switch", "radio", "slider",
    "spinbutton", "combobox", "listbox", "option", "tab", "tablist", "menu",
    "menubar", "menuitem", "menuitemcheckbox", "menuitemradio", "scrollbar",
    "tree", "treeitem", "grid", "gridcell", "dialog",
  ].map((role) => `[role~='${role}']`),
  ".lume-titlebar__controls",
  ".HomeModuleTabs",
  ".HomeDots",
  ".HomeHoverOverlay",
  ".wallpaper-grid",
  ".wallpaper-card",
  ".CardGrid",
  ".Card",
  ".settings-group",
  ".settings-card",
  ".settings-body",
  ".application-settings__body",
  ".wallpaper-detail-media",
  ".wallpaper-detail-bar",
  ".wallpaper-info-sidebar",
  ".wallpaper-info-meta",
  ".wallpaper-detail-target-menu",
  ".wallpaper-select",
  ".wallpaper-select-menu",
  ".wallpaper-pagination",
].join(", ");

export function isWindowDragTarget(target) {
  const view = target?.ownerDocument?.defaultView;
  if (typeof view?.Element !== "function" || !(target instanceof view.Element)) return false;
  // Only the surface itself is blank; an arbitrary descendant is not.
  if (!target.matches(blankSurfaceSelector) || target.closest(excludedSelector)) return false;

  // Header/subbar/sidebar drag bars stay draggable regardless of sibling scroll areas.
  if (target.closest(dragHeaderSelector)) return true;

  // Native scrollbar events target their scroll container. Without pointer
  // coordinates, reserve the whole scrolling subtree for its own interaction.
  for (let element = target; element; element = element.parentElement) {
    const style = view.getComputedStyle(element);
    if (/\b(auto|scroll|overlay)\b/.test(`${style.overflow} ${style.overflowX} ${style.overflowY}`)) {
      return false;
    }
  }
  return true;
}

export function isWindowMaximizeBarTarget(target) {
  const view = target?.ownerDocument?.defaultView;
  if (typeof view?.Element !== "function" || !(target instanceof view.Element)) return false;
  if (!target.closest(".hd-topbar, .settings-side-nav, .hd-subbar, .application-settings__nav")) return false;
  return !target.closest(excludedSelector);
}
