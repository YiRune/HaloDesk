// Version What's New guide modal — shown once on the first open after each feature update.
// Rule: List only new features & experience upgrades (omit bug fixes).
// For future feature releases, bump WHATS_NEW_VERSION and keep only the new release's entries.
import { escapeHTML as h } from "./dom.js";
import { t } from "./localization.js";
import { HALODESK_LOGO, hdIcon } from "./halodesk-icons.js";

export const WHATS_NEW_VERSION = "2.4.0";
const STORAGE_KEY = "halodesk.seenWhatsNewVersion";

const RELEASES = [
  {
    version: "v2.4.0",
    badge: () => t("新版本", "New"),
    title: () => t("托盘、窗口分组与任务栏体验升级", "Smoother tray, grouped windows, and taskbar controls"),
    items: [
      {
        icon: "taskbar",
        title: () => t("托盘与控制中心分开选", "Separate tray & Quick Settings"),
        desc: () => t(
          "在 Dock 设置中可分别选择 Windows 原生托盘或控制中心，四种组合自由搭配。系统托盘对齐展开箭头，切换时自动沿用旧设置。",
          "Pick Windows native tray and Quick Settings independently in Dock settings across four combinations. The native tray aligns to the chevron and keeps your prior choice."
        ),
      },
      {
        icon: "dock",
        title: () => t("Dock 整组收放窗口", "Group window toggle"),
        desc: () => t(
          "当前台窗口属于本组且全部已还原时，点一下图标即可整组最小化；在后台或仍有最小化窗口时一键全部前移并还原。悬停预览和滚轮仍按单窗操作。",
          "Click an icon to minimize the whole group when it is active and restored, or bring all windows back together. Hover previews and wheel actions stay per-window."
        ),
      },
      {
        icon: "organizer",
        title: () => t("收纳补图与应用页预取", "Faster icons & app pages"),
        desc: () => t(
          "图标收纳冷启动补图更及时，启动器应用页会按你的保存顺序预取首页和下一页，打开和翻页都更顺手。",
          "Icon organizer refreshes missing icons faster on cold start, and the app launcher prefetches the first and next pages in your saved order."
        ),
      },
      {
        icon: "dynamicIsland",
        title: () => t("任务栏切换提醒更清晰", "Clearer taskbar prompts"),
        desc: () => t(
          "透明化开启时切换隐藏方式会先弹出提醒并保留原设置，不会误保存；成功发出操作后会显示当前正在执行的步骤。",
          "Changing hiding while transparency is on shows a prompt without saving over your choice, and displays the step currently in progress after a change is sent."
        ),
      },
      {
        icon: "shield",
        title: () => t("快捷唤醒后台 QQ", "Quick QQ wake"),
        desc: () => t(
          "从灵动岛或 Dock 固定区点一下即可直接唤起已登录在后台的 QQ 主窗口，无需先展开系统托盘。",
          "Click QQ from the Dynamic Island or pinned Dock to bring its main window forward directly without opening the system tray."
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
