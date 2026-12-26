// Version What's New guide modal — shown once on the first open after each feature update.
// Rule: List only new features & experience upgrades (omit bug fixes).
// For future feature releases, bump WHATS_NEW_VERSION and keep only the new release's entries.
import { escapeHTML as h } from "./dom.js";
import { t } from "./localization.js";
import { HALODESK_LOGO, hdIcon } from "./halodesk-icons.js";

export const WHATS_NEW_VERSION = "2.3.0";
const STORAGE_KEY = "halodesk.seenWhatsNewVersion";

const RELEASES = [
  {
    version: "v2.3.0",
    badge: () => t("本次更新", "Latest"),
    title: () => t("开始菜单智能搜索与完整右键体验", "Smarter Start Search & Richer Context Menu"),
    items: [
      {
        icon: "overview",
        title: () => t("应用智能搜索与中文拼音检索", "Smart App Search & Pinyin Matching"),
        desc: () =>
          t(
            "开始菜单支持按应用英文名、空格多词、首字母缩写及中文拼音首字母快速查找，并按相关度优先排序。",
            "Search apps by executable name, multi-word keywords, acronyms, or Chinese Pinyin initials with relevance ranking."
          ),
      },
      {
        icon: "taskbar",
        title: () => t("内置本地文件搜索", "Built-in Local File Search"),
        desc: () =>
          t(
            "在开始菜单输入关键词即可同步检索本地文件，结果按「应用」与「文件」两组平铺展示，点击直接打开。",
            "Find local files right from the Start search bar alongside apps, grouped cleanly into Apps and Files sections."
          ),
      },
      {
        icon: "settings",
        title: () => t("开始菜单完整右键菜单", "Full Start Context Menu"),
        desc: () =>
          t(
            "右键应用可直接以管理员身份运行、固定或取消固定到 Dock、打开文件位置、卸载，或点击「更多选项…」在不关闭开始界面的情况下呼出系统原生右键菜单。",
            "Right-click Start apps to run as administrator, pin or unpin from Dock, open file location, uninstall, or open native Shell options without closing Start."
          ),
      },
    ],
  },
];

let activeOverlay = null;
let keyHandler = null;

function markSeen() {
  try {
    window.localStorage?.setItem(STORAGE_KEY, WHATS_NEW_VERSION);
  } catch {}
}

export function hasSeenWhatsNew() {
  try {
    return window.localStorage?.getItem(STORAGE_KEY) === WHATS_NEW_VERSION;
  } catch {
    return false;
  }
}

export function closeWhatsNew(persist = true) {
  if (persist) markSeen();
  if (keyHandler) {
    window.removeEventListener("keydown", keyHandler);
    keyHandler = null;
  }
  if (activeOverlay) {
    activeOverlay.remove();
    activeOverlay = null;
  }
}

export function openWhatsNew() {
  closeWhatsNew(false);
  const overlay = document.createElement("div");
  overlay.className = "hd-whats-new-backdrop";
  overlay.setAttribute("role", "dialog");
  overlay.setAttribute("aria-modal", "true");
  overlay.setAttribute("aria-labelledby", "hd-whats-new-title");

  const sectionsHtml = RELEASES.map(
    (rel) => `
      <section class="hd-whats-new__release">
        <div class="hd-whats-new__release-head">
          <span class="hd-whats-new__ver">${h(rel.version)}</span>
          <span class="hd-whats-new__badge">${h(rel.badge())}</span>
          <h3 class="hd-whats-new__release-title">${h(rel.title())}</h3>
        </div>
        <ul class="hd-whats-new__list">
          ${rel.items
            .map(
              (item) => `
            <li class="hd-whats-new__item">
              <span class="hd-whats-new__item-icon">${hdIcon(item.icon)}</span>
              <div class="hd-whats-new__item-body">
                <strong>${h(item.title())}</strong>
                <p>${h(item.desc())}</p>
              </div>
            </li>`
            )
            .join("")}
        </ul>
      </section>`
  ).join("");

  overlay.innerHTML = `
    <div class="hd-whats-new">
      <header class="hd-whats-new__header">
        <div class="hd-whats-new__brand">
          <span class="hd-whats-new__logo">${HALODESK_LOGO}</span>
          <div>
            <h2 id="hd-whats-new-title">${h(t(`欢迎升级到 HaloDesk ${WHATS_NEW_VERSION}`, `Welcome to HaloDesk ${WHATS_NEW_VERSION}`))}</h2>
            <p>${h(t("启用 Dock 后，试试这些新入口和快捷操作。", "Enable the Dock to try these new shortcuts and controls."))}</p>
          </div>
        </div>
        <button type="button" class="hd-whats-new__close" data-whats-new-close aria-label="${h(t("关闭", "Close"))}">×</button>
      </header>
      <div class="hd-whats-new__body">${sectionsHtml}</div>
      <footer class="hd-whats-new__footer">
        <span class="hd-whats-new__hint">${h(t("之后可在「设置 → 关于」随时再次查看", "Reopen anytime from Settings → About"))}</span>
        <button type="button" class="hd-whats-new__cta" data-whats-new-close>${h(t("开始体验", "Get Started"))}</button>
      </footer>
    </div>
  `;

  overlay.addEventListener("click", (event) => {
    if (event.target === overlay || event.target.closest("[data-whats-new-close]")) {
      closeWhatsNew(true);
    }
  });
  keyHandler = (event) => {
    if (event.key === "Escape") {
      event.preventDefault();
      closeWhatsNew(true);
    }
  };
  window.addEventListener("keydown", keyHandler);
  document.body.appendChild(overlay);
  activeOverlay = overlay;
  overlay.querySelector(".hd-whats-new__cta")?.focus();
}

export function showWhatsNewIfNeeded() {
  if (!hasSeenWhatsNew()) openWhatsNew();
}
