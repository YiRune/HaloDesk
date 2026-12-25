// Version What's New guide modal — shown once on the first open after each feature update.
// Rule: List only new features & experience upgrades (omit bug fixes).
// For future feature releases, bump WHATS_NEW_VERSION and keep only the new release's entries.
import { escapeHTML as h } from "./dom.js";
import { t } from "./localization.js";
import { HALODESK_LOGO, hdIcon } from "./halodesk-icons.js";

export const WHATS_NEW_VERSION = "2.1.1";
const STORAGE_KEY = "halodesk.seenWhatsNewVersion";

const RELEASES = [
  {
    version: "v2.1.1",
    badge: () => t("本次更新", "Latest"),
    title: () => t("桌面交互再升级", "Desktop Interaction Upgrades"),
    items: [
      {
        icon: "organizer",
        title: () => t("收纳盒 F2 原地改名", "Organizer F2 Inline Rename"),
        desc: () => t("在桌面图标收纳盒选中任意文件、文件夹或快捷方式，按 F2 即可直接在原位重命名。", "Press F2 on any selected file, folder, or shortcut in the desktop organizer to rename inline."),
      },
      {
        icon: "dock",
        title: () => t("应用界面置顶与游戏防误触", "Topmost Launchpad & Game Guard"),
        desc: () => t("应用界面与 Dock 保持同级置顶；全屏、最大化窗口及游戏期间自动禁用快捷键唤起。", "Launchpad stays above windows; shortcut activation pauses during fullscreen, maximized windows, and games."),
      },
      {
        icon: "taskbar",
        title: () => t("状态岛互斥快切 & 管理员权限保留", "Fast Tray Switching & Persistent Admin"),
        desc: () => t("系统托盘与控制中心互切自动快速收起另一方；安装与在线自动更新自动保留管理员权限。", "Tray overflow and Quick Settings switch cleanly without overlap; admin elevation persists across updates."),
      },
    ],
  },
  {
    version: "v2.1.0",
    badge: () => t("功能大更新", "Feature Update"),
    title: () => t("高刷流畅、内存瘦身与原生生产力", "240Hz Smoothness, Lean Memory & Productivity"),
    items: [
      {
        icon: "performance",
        title: () => t("240Hz 高刷同步 & 内存显存大幅瘦身", "240Hz Pacing & Major Memory Reduction"),
        desc: () => t("全链路接入 VBlank 高刷帧率同步，按需释放隐藏任务栏核心与缓冲，大幅降低空闲内存与显存占用。", "Unified VBlank frame pacing with on-demand buffer/core release for dramatically lower idle RAM & VRAM."),
      },
      {
        icon: "search",
        title: () => t("Launchpad 即时命令启动器（Alt+Space）", "Launchpad Instant Launcher (Alt+Space)"),
        desc: () => t("支持方向键导航、已开窗口快速切换、纯本地实时计算器与 > 系统快捷命令。", "Keyboard navigation, open-window switching, built-in calculator, and > quick system commands."),
      },
      {
        icon: "dynamicIsland",
        title: () => t("灵动岛专注番茄钟 & 实时状态胶囊", "Island Pomodoro & Live HUD Capsules"),
        desc: () => t("展开态新增 5/15/25/45 分钟番茄钟，支持音量、静音与大小写/数字键实时胶囊提示。", "Expanded Pomodoro presets plus event-driven volume, mute, CapsLock, and NumLock HUD capsules."),
      },
      {
        icon: "settings",
        title: () => t("性能降耗策略与 .zip 配置一键备份", "Power Profiles & .zip Config Backup"),
        desc: () => t("新增游戏白名单、电池/省电自动降耗、全局快捷键自定义，以及本地配置 .zip 一键导出与恢复。", "Game whitelist, battery/power-saver throttling, custom global hotkeys, and one-click .zip backup/restore."),
      },
    ],
  },
  {
    version: "v2.0.0",
    badge: () => t("架构焕新", "Major Release"),
    title: () => t("双主题工作台、悬浮状态胶囊与智能隐藏", "Dual-Theme Studio, Status Capsule & Smart Hide"),
    items: [
      {
        icon: "overview",
        title: () => t("全新双主题设置工作台", "New Dual-Theme Settings Studio"),
        desc: () => t("曜石深色 / 雾白浅色 / 跟随系统三态切换，扁平化单页管理全部桌面美化与组件。", "Obsidian Dark, Mist Light, and System themes with a streamlined flat layout."),
      },
      {
        icon: "dock",
        title: () => t("Dock 悬浮状态胶囊 & 智能自动隐藏", "Floating Status Capsule & Smart Auto-Hide"),
        desc: () => t("集成原生系统托盘、原生控制中心、输入法指示与时钟；窗口遮挡 Dock 时自动隐藏，贴底边随时唤出。", "Native tray, Quick Settings, IME indicator, and clock; auto-hides when overlapped and reveals at the edge."),
      },
      {
        icon: "deviceBattery",
        title: () => t("在线自动更新 & 外设电量扩展", "Auto-Update & Wireless Battery"),
        desc: () => t("支持 GitHub Releases 一键检测与 SHA-256 校验升级，新增名龙星球 MX302 Pro 等无线外设电量显示。", "Built-in GitHub Releases updater with SHA-256 verification and expanded wireless peripheral battery support."),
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
            <p>${h(t("以下是 v2.0.0 以来为你带来的全新功能与体验升级", "Here is what is new since v2.0.0"))}</p>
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
