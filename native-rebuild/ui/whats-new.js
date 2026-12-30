// Version What's New guide modal — shown once on the first open after each feature update.
// Rule: List only new features & experience upgrades (omit bug fixes).
// For future feature releases, bump WHATS_NEW_VERSION and keep only the new release's entries.
import { escapeHTML as h } from "./dom.js";
import { t } from "./localization.js";
import { HALODESK_LOGO, hdIcon } from "./halodesk-icons.js";

export const WHATS_NEW_VERSION = "2.5.1";
const STORAGE_KEY = "halodesk.seenWhatsNewVersion";

const RELEASES = [
  {
    version: "v2.5.1",
    badge: () => t("新版本", "New"),
    title: () => t("全组件 Smooth 材质与零闪烁桌面体验升级", "Smooth materials across every card and flicker-free desktop layering"),
    items: [
      {
        icon: "beauty",
        title: () => t("全组件 Smooth 磨砂玻璃与亚克力升级", "Upgraded Smooth frosted glass and acrylic"),
        desc: () => t(
          "全部 14 个组件与灵动岛同步升级：磨砂玻璃改用 16 次粗 mip 柔焦与烟熏高可读遮罩，更省显卡且纯白背景下白字清晰；亚克力新增高饱和壁纸柔焦、纵向景深渐变与顶部 1px 高光边。",
          "All 14 components and Dynamic Island share the new look: frosted glass uses a lighter 16-tap blur with a smoked contrast veil so white text stays crisp over bright windows, while acrylic adds vibrant wallpaper blur, depth tinting and a subtle top rim."
        ),
      },
      {
        icon: "monitor",
        title: () => t("独立呈现线程，Win+D 稳态不闪", "Dedicated display host for flicker-free Win+D"),
        desc: () => t(
          "全部桌面组件、Dock 与玻璃材质层由独立轻量呈现线程与桌面宿主协同跟随，从应用返回桌面或空桌面按 Win+D 均保持稳定可见，主界面与热键零阻塞。",
          "Desktop widgets, the Dock and glass surfaces now present on a lightweight dedicated display host bound to the desktop layer so Win+D stays steady from apps or an empty desktop without blocking the main UI."
        ),
      },
      {
        icon: "controlCenter",
        title: () => t("Smooth 开始菜单图标缓存秒开", "Instant Start menu icon reopen"),
        desc: () => t(
          "开始菜单新增 96 项有界 LRU 图标缓存与首帧热目录直出，反复打开瞬间显示已缓存图标，不再闪烁重载；应用列表变动时自动更新并清理。",
          "Smooth Start now keeps a bounded 96-icon LRU cache and renders warm catalogs on frame one so reopening Start shows icons immediately without reloading, while still refreshing automatically when apps change."
        ),
      },
      {
        icon: "dock",
        title: () => t("Dock 固定区与运行区高对比分隔线", "High-contrast Dock section divider"),
        desc: () => t(
          "固定区与运行区之间的分隔线升级为双层对比描边，在无材质模式下覆盖纯白网页或浅色窗口时同样一眼清晰。",
          "The divider between pinned and running Dock apps now uses a subtle dual-tone stroke so it stays clear over bright white windows even with No material enabled."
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
