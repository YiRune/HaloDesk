// Version What's New guide modal — shown once on the first open after each feature update.
// Rule: List only new features & experience upgrades (omit bug fixes).
// For future feature releases, bump WHATS_NEW_VERSION and keep only the new release's entries.
import { escapeHTML as h } from "./dom.js";
import { t } from "./localization.js";
import { HALODESK_LOGO, hdIcon } from "./halodesk-icons.js";

export const WHATS_NEW_VERSION = "2.6.0";
const STORAGE_KEY = "halodesk.seenWhatsNewVersion";

const RELEASES = [
  {
    version: "v2.6.0",
    badge: () => t("新版本", "New"),
    title: () => t("游戏快捷唤出、启动台分类、状态胶囊开关与图标联动", "Game Dock shortcut, Launchpad categories, capsule controls and icon feedback"),
    items: [
      {
        icon: "dock",
        title: () => t("支持的游戏中单按 Win 唤出 Dock", "Single-tap Win for Dock in supported games"),
        desc: () => t(
          "在识别到的游戏或全屏窗口场景中，单按左或右 Win 可在对应屏幕唤出或收起可交互 Dock，并保留组合键与启动台热键保护（不保证覆盖独占全屏游戏）。",
          "In detected games or fullscreen windows, tap left or right Win to toggle an interactive Dock on that monitor while keeping shortcuts and Launchpad hotkey protection intact (exclusive fullscreen is not guaranteed)."
        ),
      },
      {
        icon: "controlCenter",
        title: () => t("启动台应用分类与双向拖拽", "Launchpad App categories and drag-and-drop"),
        desc: () => t(
          "「应用分类」默认关闭，首次开启会按本地规则整理已有应用；支持多分类、改名、排序与删除，关闭后保留配置。Dock 固定项与运行项可拖入启动台，菜单也提供应用与分类入口。",
          "App categories are off by default and auto-group existing apps locally when first enabled. Assign multiple categories, rename, reorder or delete groups with changes kept when turned off. Drag pinned or running Dock items into Launchpad and access apps and categories from Dock menus."
        ),
      },
      {
        icon: "settings",
        title: () => t("状态胶囊总开关与分项控制", "Status capsule master and item switches"),
        desc: () => t(
          "状态胶囊支持独立开关 AI 额度环、网络、音量、电池与电量百分比、输入法指示与标识、时间、日期、通知中心未读提示及后台应用提醒点；关闭总开关仅隐藏胶囊，保留分项设置。",
          "Independently toggle the AI usage ring, network, volume, battery and battery percentage, IME indicator and badge, time, date, unread notification dot and background app alert dot. Turning off the master switch hides the capsule while keeping your choices."
        ),
      },
      {
        icon: "beauty",
        title: () => t("原生最小化与还原图标联动", "Native minimize and restore icon feedback"),
        desc: () => t(
          "开启 Windows 窗口动画与「最小化到 Dock」后，支持的窗口会收向对应图标，并伴随轻量有方向的压下或抬起视觉反馈；保留原生落点、命中区域与系统动效开关。",
          "With Windows window animations and Minimize to Dock enabled, supported windows route to their matching icon with subtle directional squash or lift visual feedback while preserving native destinations, hit areas and motion settings."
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
