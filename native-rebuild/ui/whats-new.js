// Version What's New guide modal — shown once on the first open after each feature update.
// Rule: List only new features & experience upgrades (omit bug fixes).
// For future feature releases, bump WHATS_NEW_VERSION and keep only the new release's entries.
import { escapeHTML as h } from "./dom.js";
import { t } from "./localization.js";
import { HALODESK_LOGO, hdIcon } from "./halodesk-icons.js";

export const WHATS_NEW_VERSION = "2.5.0";
const STORAGE_KEY = "halodesk.seenWhatsNewVersion";

const RELEASES = [
  {
    version: "v2.5.0",
    badge: () => t("新版本", "New"),
    title: () => t("灵动岛、通知与设置体验升级", "A new look for Dynamic Island, notifications and settings"),
    items: [
      {
        icon: "notifications",
        title: () => t("选择通知出现的位置", "Choose where alerts appear"),
        desc: () => t(
          "设置 → 通知与提醒 → 系统通知与展示。默认在本机接管 Windows 通知，按「智能分流」展示，也可选「优先灵动岛」或「优先 Smooth 气泡」。关闭接管即可恢复原来的系统提示音设置。",
          "Settings → Notifications & Reminders → System notifications and display. Local handling is on by default. Keep Smart split or choose Prefer Dynamic Island or Prefer Smooth bubbles. Turn handling off to restore your Windows sound settings."
        ),
      },
      {
        icon: "controlCenter",
        title: () => t("在控制中心首页整理后台应用", "Organize background apps on the home page"),
        desc: () => t(
          "设置 → 控制中心 → 面板与托盘。默认内嵌两行托盘图标，滚轮平滑滚动，拖动排序，保留未读红点并自动隐藏 Dock 的 ^。关闭内嵌可用独立后台页，也可切回 Windows 托盘。两项新开关都保留已保存的关闭选择。",
          "Settings → Control Center → Panel and tray. Two rows of icons appear by default. Scroll with spring motion or drag to reorder. Unread dots remain and the Dock chevron hides. Turn embedding off for a separate page or select Windows tray. Both new switches respect saved opt-outs."
        ),
      },
      {
        icon: "dynamicIsland",
        title: () => t("滚轮翻看智能堆叠", "Scroll through Smart Stack"),
        desc: () => t(
          "设置 → 灵动岛 → 组件与样式。用滚轮翻看自适应双栏卡片。移到屏幕顶缘唤起，移开后连贯收回。专注计时可暂停、继续，也可单独取消。",
          "Settings → Dynamic Island → Widgets and styles. Scroll through adaptive two-column cards. Move to the top edge to reveal the island and away to retract it smoothly. Pause or resume a focus timer, or cancel it with a separate control."
        ),
      },
      {
        icon: "music",
        title: () => t("音乐极光与卡片外观", "Album colors and card styles"),
        desc: () => t(
          "在「组件与样式」选 Modern（默认）或 Vinyl，拖动进度、切换音源，极光随封面变色。在「灵动岛 → 外观与屏幕」选流光（默认）、素雅或无，或拖动尺寸滑杆在 75%–150% 间调整。三档预设为 86%、120%（默认）和 140%。",
          "Under Widgets and styles, choose Modern (default) or Vinyl. Seek, switch sources and watch the glow follow album colors. In Dynamic Island → Appearance and display, choose Aurora (default), Subtle or None. Slide from 75% to 150% or pick 86%, 120% (default) or 140%."
        ),
      },
      {
        icon: "clock",
        title: () => t("从气泡到时钟页", "From bubbles to the clock page"),
        desc: () => t(
          "320 DIP 宽的气泡显示应用图标和圆形发送者头像，连发时计数轻弹。灵动岛和时钟页同步显示来源图标，点开后自动标记已读并清除对应记录。大小写提醒和播放弹出已移至「通知与提醒 → 键盘与播放」。",
          "The 320 DIP bubble shows app icons and round sender photos when available. The count pulses for bursts. The island and clock page show source icons too. Open an alert to mark it read and clear it across views. Find Caps Lock and playback pop-ups in Notifications & Reminders → Keyboard and playback."
        ),
      },
      {
        icon: "taskbar",
        title: () => t("从状态胶囊打开控制中心", "Open Control Center from the status capsule"),
        desc: () => t(
          "设置 → 控制中心 → 状态胶囊。选择要显示的状态项。打开时钟页可拖动播放进度、切换音源。控制中心的页面和列表采用统一的轻量 GPU 弹簧动效。",
          "Settings → Control Center → Status capsule. Choose visible indicators. On the clock page, drag to seek or switch media sources. Pages and lists share lightweight GPU spring animations."
        ),
      },
      {
        icon: "search",
        title: () => t("按 Ctrl+K 搜索 750 多项设置", "Search 750+ settings with Ctrl+K"),
        desc: () => t(
          "任意设置页顶栏均可用简体中文、繁体中文或英文搜索，选择结果直接聚焦控件。八项侧栏单列「控制中心」和「通知与提醒」。托盘说明随 16 种组合实时变化，高级材质参数默认折叠，窄窗自动重排。",
          "Use the top bar on any settings page to search in Simplified Chinese, Traditional Chinese or English. Select a result to focus it. The eight-section sidebar includes Control Center and Notifications & Reminders. Hints explain 16 tray combinations. Advanced material options start collapsed and layouts adapt to narrow windows."
        ),
      },
      {
        icon: "dock",
        title: () => t("电池供电与多屏缩放", "Battery power and mixed-DPI displays"),
        desc: () => t(
          "电池供电和节能模式下，Dock 动画更流畅。跨屏切换时，开始菜单、控制中心、启动台、Dock、灵动岛和桌面组件会按目标屏幕的缩放比例调整。",
          "Dock animations run more smoothly on battery and in Energy Saver. Start, Control Center, Launchpad, the Dock, Dynamic Island and desktop widgets adapt to the target display’s scale as you switch screens."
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
