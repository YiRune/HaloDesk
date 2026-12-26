// Version What's New guide modal — shown once on the first open after each feature update.
// Rule: List only new features & experience upgrades (omit bug fixes).
// For future feature releases, bump WHATS_NEW_VERSION and keep only the new release's entries.
import { escapeHTML as h } from "./dom.js";
import { t } from "./localization.js";
import { HALODESK_LOGO, hdIcon } from "./halodesk-icons.js";

export const WHATS_NEW_VERSION = "2.2.0";
const STORAGE_KEY = "halodesk.seenWhatsNewVersion";

const RELEASES = [
  {
    version: "v2.2.0",
    badge: () => t("本次更新", "Latest"),
    title: () => t("Smooth 桌面面板与交互更新", "Smooth Desktop Panels & Controls"),
    items: [
      {
        icon: "overview",
        title: () => t("Smooth 开始菜单与分类", "Smooth Start & Categories"),
        desc: () =>
          t(
            "单按 Win 搜索应用，点分类标题展开小窗。在这里调整固定项不会改动 Windows。",
            "Press Win to search for apps. Click a category to expand it. Changes to pinned apps stay in HaloDesk."
          ),
      },
      {
        icon: "settings",
        title: () => t("Win+A 控制中心与按钮换位", "Win+A Control Center & Tile Reordering"),
        desc: () =>
          t(
            "按 Win+A 管理网络、蓝牙、音量与亮度。拖动快捷按钮，悬停在分页点上可跨页换位。",
            "Press Win+A to manage Wi-Fi, Bluetooth, audio, and brightness. Drag a tile over a page dot to move it between pages."
          ),
      },
      {
        icon: "clock",
        title: () => t("点时间看日历、通知与媒体", "Clock Flyout for Calendar, Alerts & Media"),
        desc: () =>
          t(
            "点击时间打开月历，滚动切换月份。这里也能查看通知、管理待办和控制音乐。",
            "Click the clock and scroll to change months, check notifications, manage tasks, or control music. Right-click the clock for a shortcut to Windows Notification Center."
          ),
      },
      {
        icon: "taskbar",
        title: () => t("后台应用拖动与悬停提示", "Background Apps Drag & Hover Tips"),
        desc: () =>
          t(
            "打开后台应用，拖动托盘图标即可排序。悬停查看提示，右键打开应用菜单。",
            "Open Background Apps from the status capsule to view tray icons in a grid, drag to reorder them, hover for tooltips, and right-click for app menus."
          ),
      },
      {
        icon: "performance",
        title: () => t("AI 剩余额度环", "AI Usage Rings"),
        desc: () =>
          t(
            "额度环位于输入法与时间之间。点击查看各服务的剩余额度、重置时间或手动刷新。",
            "Check remaining AI quota rings between the IME indicator and clock, and click to view reset times or refresh manually."
          ),
      },
      {
        icon: "beauty",
        title: () => t("动画弹性与 Smooth 材质", "Animation Bounce & Smooth Glass"),
        desc: () =>
          t(
            "在「Dock栏美化 → 显示 → 动画弹性」选择无、小或大，调节弹窗的回弹幅度。",
            "Launchpad, Dock groups, and menus share Smooth glass. Choose None, Low, or High for animation bounce under Dock → Display."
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
