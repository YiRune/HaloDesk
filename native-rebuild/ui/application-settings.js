import { titlebarBackIcon } from "./dom.js";
import { syncSettingsControlBusy, syncSettingsPending } from "./settings-frame.js";
import { validApplicationSettingsState } from "./settings-account-protocol.js";
import { settingsRange } from "./settings-range.js";
import { mountInterfaceScaleControl } from "./interface-scale-control.js";
import { localizeChinese } from "./localization.js";

const HALODESK_LOGO = '<svg viewBox="0 0 512 512" aria-hidden="true"><path fill="none" stroke="currentColor" stroke-width="48.6" stroke-linecap="round" d="M 413.58 160.38 A 184.32 184.32 0 0 1 160.38 413.58 M 98.42 351.62 A 184.32 184.32 0 0 1 351.62 98.42"/><rect x="165.10" y="165.10" width="181.80" height="181.80" rx="25.1" ry="25.1" transform="rotate(45 256 256)" fill="currentColor"/></svg>';

export { validApplicationSettingsState as isApplicationSettingsSnapshot };

const sections = ["general", "about"];
const defaultPerformanceSettings = {
  fullscreenBehavior: "pause",
  focusBehavior: "ignore",
  batteryBehavior: "ignore",
  powerSaverBehavior: "ignore",
  remoteDesktopBehavior: "pause",
  restartAfterLockScreen: false,
  displayPausePolicy: "per-display",
  algorithm: "grid",
};
const text = {
  "zh-CN": {
    settings: "设置",
    categories: "设置分类",
    back: "返回",
    general: "通用",
    about: "关于",
    language: "语言",
    interfaceScale: "界面缩放",
    interfaceScaleRatio: "缩放比例",
    autostartLabel: "开机自启（仅启动桌面美化组件）",
    autostartDescription: "写入当前用户注册表启动项（HKCU\\...\\Run\\HaloDesk），开机仅静默加载美化组件，不启动设置客户端。",
    autostartHighPriorityLabel: "开机自启（高优先级已开启）",
    autostartHighPriorityDescription: "已注册系统登录即启计划任务（HaloDesk Startup），输完密码进桌面立即静默加载组件，无系统延迟。",
    enableHighPriority: "高优先级",
    disableHighPriority: "移除高优先级",
    highPriorityError: "高优先级自启操作未完成（可能已取消管理员授权）。",
    dataFolder: "用户数据目录",
    dataFolderDescription: "更改后，完全退出 HaloDesk 再启动即可迁移设置、待办等数据。",
    dataFolderPending: "完全退出 HaloDesk 再启动后，设置、待办等数据将迁移到：{path}",
    dataFolderCancel: "重新选择当前目录可取消迁移。",
    "data-directory-invalid": "请选择有效文件夹，不能选择磁盘根目录或与当前目录互相包含的文件夹。",
    "data-directory-unwritable": "无法写入所选目录，请选择有写入权限的文件夹。",
    "data-directory-unavailable": "原数据目录暂时不可用，本次使用备用目录。请检查原目录所在的磁盘，完全退出后再启动。",
    "data-directory-conflict": "目标目录已有同名数据，请选择空文件夹。",
    "data-directory-save": "无法保存目录更改，请重试。",
    "data-move": "数据迁移失败，仍在使用原目录。请重新选择文件夹。",
    changeFolder: "更改…",
    version: "版本",
    aboutSubtitle: "轻量本地桌面美化工作台（开源、零账号、零弹窗、零后台推送）",
    loading: "正在读取设置...",
    save: "保存失败，已恢复此前设置，请重试。",
    startupError: "开机启动设置保存失败，请重试。",
    startupRollback: "开机启动设置恢复失败，请重试。",
    startupConflict: "检测到其他安装目录或未知启动项，未作更改。",
    unavailable: "宿主未连接，设置未保存。",
    unsupported: "此操作暂不可用。",
    failure: "操作失败，请重试。",
    readError: "设置读取失败，请重试。",
  },
  en: {
    settings: "Settings",
    categories: "Settings categories",
    back: "Back",
    general: "General",
    about: "About",
    language: "Language",
    interfaceScale: "Interface scale",
    interfaceScaleRatio: "Scale",
    autostartLabel: "Start with Windows (desktop widgets only)",
    autostartDescription: "Writes a per-user registry Run entry (HKCU\\...\\Run\\HaloDesk) that silently restores desktop components without opening the settings window.",
    autostartHighPriorityLabel: "Start with Windows (High Priority)",
    autostartHighPriorityDescription: "Registered a Windows logon scheduled task (HaloDesk Startup) to load desktop widgets immediately upon sign-in without Explorer startup delay.",
    enableHighPriority: "High priority",
    disableHighPriority: "Remove high priority",
    highPriorityError: "High-priority startup change did not complete (UAC prompt may have been cancelled).",
    dataFolder: "User data folder",
    dataFolderDescription: "After changing the folder, fully quit and restart HaloDesk to move your settings, tasks and related data.",
    dataFolderPending: "Once you fully quit and restart HaloDesk, your settings, tasks and related data will move to: {path}",
    dataFolderCancel: "Select the current folder again to cancel the move.",
    "data-directory-invalid": "Choose a valid folder other than a drive root, a parent of the current folder or a folder inside it.",
    "data-directory-unwritable": "HaloDesk cannot write to this folder. Choose a folder with write access.",
    "data-directory-unavailable": "Your configured data folder is temporarily unavailable. Using a fallback folder for this session.",
    "data-directory-conflict": "The destination already contains data with the same name. Choose an empty folder.",
    "data-directory-save": "Could not save the folder change. Please try again.",
    "data-move": "The move failed. Still using the original folder. Please choose a folder again.",
    changeFolder: "Change…",
    version: "Version",
    aboutSubtitle: "Lightweight local Windows desktop suite (open-source, no login, no popups, no cloud feeds)",
    loading: "Loading settings...",
    save: "Could not save. Your previous settings have been restored.",
    startupError: "Could not save the startup setting. Please try again.",
    startupRollback: "Could not restore the startup setting.",
    startupConflict: "A startup entry belongs to another installation or is unrecognized. It has not been changed.",
    unavailable: "The host is disconnected. Settings were not saved.",
    unsupported: "This operation is currently unavailable.",
    failure: "The operation failed. Please try again.",
    readError: "Could not read the settings. Please try again.",
  },
};
text["zh-TW"] = Object.fromEntries(
  Object.entries(text["zh-CN"]).map(([key, value]) => [key, typeof value === "string" ? localizeChinese(value, "zh-TW") : value]),
);
const errorKeys = {
  save: "save",
  storage: "save",
  language: "save",
  "preferences-save": "save",
  "preferences-read": "readError",
  "preferences-load": "readError",
  "preferences-invalid": "readError",
  "preferences-version": "readError",
  "not-restored": "readError",
  autostart: "startupError",
  startup: "startupError",
  "autostart-read": "startupError",
  "autostart-write": "startupError",
  "autostart-command": "startupError",
  "autostart-rollback": "startupRollback",
  "autostart-conflict": "startupConflict",
  "startup-read": "startupError",
  "startup-write": "startupError",
  "startup-rollback": "startupRollback",
  "high-priority-startup": "highPriorityError",
  unavailable: "unavailable",
  unsupported: "unsupported",
};
const icon = (name, path, width = 512) =>
  `<svg data-icon="${name}" viewBox="0 0 ${width} 512" aria-hidden="true"><path fill="currentColor" d="${path}"/></svg>`;
const sectionIcon = {
  general: icon(
    "sliders",
    "M32 64C14.3 64 0 78.3 0 96s14.3 32 32 32l86.7 0c12.3 28.3 40.5 48 73.3 48s61-19.7 73.3-48L480 128c17.7 0 32-14.3 32-32s-14.3-32-32-32L265.3 64C253 35.7 224.8 16 192 16s-61 19.7-73.3 48L32 64zm0 160c-17.7 0-32 14.3-32 32s14.3 32 32 32l246.7 0c12.3 28.3 40.5 48 73.3 48s61-19.7 73.3-48l54.7 0c17.7 0 32-14.3 32-32s-14.3-32-32-32l-54.7 0c-12.3-28.3-40.5-48-73.3-48s-61 19.7-73.3 48L32 224zm0 160c-17.7 0-32 14.3-32 32s14.3 32 32 32l54.7 0c12.3 28.3 40.5 48 73.3 48s61-19.7 73.3-48L480 448c17.7 0 32-14.3 32-32s-14.3-32-32-32l-246.7 0c-12.3-28.3-40.5-48-73.3-48s-61 19.7-73.3 48L32 384z",
  ),
  about: icon(
    "circle-info",
    "M256 512a256 256 0 1 0 0-512 256 256 0 1 0 0 512zM224 160a32 32 0 1 1 64 0 32 32 0 1 1 -64 0zm-8 64l48 0c13.3 0 24 10.7 24 24l0 88 8 0c13.3 0 24 10.7 24 24s-10.7 24-24 24l-80 0c-13.3 0-24-10.7-24-24s10.7-24 24-24l24 0 0-64-24 0c-13.3 0-24-10.7-24-24s10.7-24 24-24z",
  ),
};

export function mountApplicationSettings(host, { bridge, onBack = () => {}, onLanguage = () => {} } = {}) {
  const doc = host.ownerDocument;
  const root = doc.createElement("div");
  root.className = "application-settings";
  root.dataset.applicationSettings = "";
  root.innerHTML = `<button type="button" class="settings-side-nav__back settings-side-nav__back--titlebar" data-settings-back>${titlebarBackIcon}</button><aside class="application-settings__nav settings-side-nav"><div class="application-settings__title-row">
    <h1 class="settings-side-nav__title" data-settings-text="settings"></h1></div>
    <nav class="settings-side-nav__links">${sections.map((s) => `<button type="button" data-settings-section="${s}">${sectionIcon[s]}<span class="settings-side-nav__label" data-settings-text="${s}"></span></button>`).join("")}</nav></aside>
    <section class="application-settings__content"><h2 data-settings-heading></h2>
    <div class="application-settings__body"><div class="application-settings__panel" data-settings-panel="general">
    <div class="application-settings__fields"><label class="application-settings__field"><span class="application-settings__label" data-settings-text="language"></span>
    <select data-setting="language"><option value="zh-CN">简体中文</option><option value="zh-TW">繁體中文</option><option value="en">English</option></select></label>
    <div class="application-settings__field">
    <div class="application-settings__switch-row" data-autostart-standard>
    <label class="application-settings__switch-label" for="lume-autostart-switch"><span class="application-settings__label" data-settings-text="autostartLabel"></span></label>
    <div class="application-settings__autostart-actions">
    <input id="lume-autostart-switch" type="checkbox" role="switch" data-setting="autostart">
    <button type="button" class="application-settings__path-button application-settings__priority-button" data-settings-action="enableHighPriorityStartup" data-settings-text="enableHighPriority" hidden></button>
    </div></div>
    <div class="application-settings__switch-row" data-autostart-high-priority hidden>
    <span class="application-settings__label" data-settings-text="autostartHighPriorityLabel"></span>
    <button type="button" class="application-settings__path-button application-settings__priority-button" data-settings-action="disableHighPriorityStartup" data-settings-text="disableHighPriority"></button>
    </div>
    <p class="application-settings__description" data-autostart-description></p></div>
    <div class="application-settings__field" data-interface-scale-control>
    <div class="application-settings__label" data-settings-text="interfaceScale"></div>
    ${settingsRange("application-interface-scale", "缩放比例", 75, 50, 75, "%", true, "app-settings", "interfaceScale")}</div>
    <div class="application-settings__field"><div class="application-settings__label" data-settings-text="dataFolder"></div>
    <div class="application-settings__path-row"><code class="application-settings__path" data-settings-path="data">—</code>
    <button type="button" class="application-settings__path-button" data-settings-action="chooseDataDirectory" data-settings-text="changeFolder"></button></div>
    <p class="application-settings__message error" data-directory-error role="alert" hidden></p>
    <div class="application-settings__description application-settings__directory-note" role="status">
    <div data-directory-notice></div><div data-settings-text="dataFolderCancel" hidden></div></div></div></div></div>
    <div class="application-settings__panel application-settings__about" data-settings-panel="about" hidden>
    <div class="application-settings__brand"><div class="application-settings__logo">${HALODESK_LOGO}</div><div class="application-settings__brand-name">HaloDesk</div>
    <div class="application-settings__version"><span data-settings-text="version"></span> 1.0.2</div>
    <p class="application-settings__description" data-settings-text="aboutSubtitle"></p></div></div></div>
    <p class="application-settings__message" data-settings-message role="status" aria-live="polite"></p></section>`;
  host.replaceChildren(root);
  const $ = (selector) => root.querySelector(selector);
  const panels = [...root.querySelectorAll("[data-settings-panel]")];
  let state = {
    revision: -1,
    language: "zh-CN",
    performanceSettings: { ...defaultPerformanceSettings },
    autostart: true,
    highPriorityStartup: false,
    updateReminders: false,
    busy: false,
    error: "",
    update: { status: "idle", version: "", progress: 0 },
  };
  let confirmed = {
    language: "zh-CN",
    performanceSettings: { ...defaultPerformanceSettings },
    autostart: true,
    updateReminders: false,
    interfaceScale: 75,
  };
  let section = "general";
  let pending = null;
  let localError = "";
  let disposed = false;
  let requested = false;
  let displayLanguage = "zh-CN";
  const scroll = new Map();
  const captureScroll = () => {
    if (!root.isConnected || root.hidden) return;
    panels.forEach((panel) => {
      if (!panel.hidden) scroll.set(panel.dataset.settingsPanel, panel.scrollTop);
    });
  };
  const effective = (key) => (pending?.action === key ? pending.fields.value : confirmed[key]);
  const interfaceScale = mountInterfaceScaleControl($("[data-interface-scale-control]"), {
    onPreview: (value) => {
      try {
        return bridge?.applicationSettings?.("previewInterfaceScale", { value }) === true;
      } catch {
        return false;
      }
    },
    onCommit: (value) => request("interfaceScale", { value }),
  });
  function sync() {
    if (disposed) return;
    syncSettingsPending(root, state.revision >= 0 && (state.busy || !!pending));
    const language = effective("language");
    const t = text[language] || text["zh-CN"];
    root.lang = language;
    root.dataset.settingsSection = section;
    root.querySelector("nav").setAttribute("aria-label", t.categories);
    root.querySelectorAll("[data-settings-text]").forEach((e) => {
      e.textContent = t[e.dataset.settingsText];
    });
    $("[data-settings-heading]").textContent = t[section];
    $("[data-settings-back]").title = t.back;
    $("[data-settings-back]").setAttribute("aria-label", t.back);
    root.querySelectorAll("button[data-settings-section]").forEach((button) => {
      const selected = button.dataset.settingsSection === section;
      button.setAttribute("aria-label", t[button.dataset.settingsSection]);
      button.title = t[button.dataset.settingsSection];
      button.classList.toggle("active", selected);
      if (selected) button.setAttribute("aria-current", "page");
      else button.removeAttribute("aria-current");
    });
    const busy = state.busy || !!pending || state.revision < 0;
    interfaceScale.sync(effective("interfaceScale"), busy, t.interfaceScaleRatio);
    const dataPath = $('[data-settings-path="data"]');
    dataPath.textContent = dataPath.title = state.dataDirectory || "—";
    const target = state.pendingDataDirectory;
    const folderError = $("[data-directory-error]");
    $("[data-directory-notice]").textContent = target
      ? t.dataFolderPending.replace("{path}", () => target)
      : t.dataFolderDescription;
    $('[data-settings-text="dataFolderCancel"]').hidden = !target;
    folderError.hidden = !state.dataDirectoryError;
    folderError.textContent = state.dataDirectoryError ? t[state.dataDirectoryError] || t.failure : "";
    syncSettingsControlBusy($('[data-settings-action="chooseDataDirectory"]'), busy);
    for (const key of ["language", "autostart"]) {
      const control = root.querySelector('[data-setting="' + key + '"]');
      if (key === "language") control.value = effective(key);
      else {
        control.checked = effective(key);
        control.setAttribute("aria-checked", String(effective(key)));
      }
      syncSettingsControlBusy(control, busy);
    }
    const highPriority = Boolean(state.highPriorityStartup);
    const autostartOn = effective("autostart");
    $("[data-autostart-standard]").hidden = highPriority;
    $("[data-autostart-high-priority]").hidden = !highPriority;
    const enableHpBtn = $('[data-settings-action="enableHighPriorityStartup"]');
    const disableHpBtn = $('[data-settings-action="disableHighPriorityStartup"]');
    enableHpBtn.hidden = highPriority || !autostartOn;
    syncSettingsControlBusy(enableHpBtn, busy);
    syncSettingsControlBusy(disableHpBtn, busy);
    $("[data-autostart-description]").textContent = highPriority ? t.autostartHighPriorityDescription : t.autostartDescription;
    const error = localError || state.error;
    const message = $("[data-settings-message]");
    const code = error.toLowerCase().replaceAll("_", "-");
    const errorKey = errorKeys[code] || "failure";
    message.textContent = error ? t[errorKey] : state.revision < 0 ? t.loading : "";
    message.hidden = !message.textContent;
    message.classList.toggle("error", !!error);
    message.setAttribute("role", error ? "alert" : "status");
    if (displayLanguage !== language) {
      displayLanguage = language;
      onLanguage(language);
    }
  }
  function render(nextSection) {
    if (disposed) return null;
    captureScroll();
    section = sections.includes(nextSection) ? nextSection : "general";
    if (root.parentNode !== host) host.replaceChildren(root);
    panels.forEach((panel) => {
      panel.hidden = panel.dataset.settingsPanel !== section;
    });
    const panel = $(`[data-settings-panel="${section}"]`);
    panel.scrollTop = scroll.get(section) || 0;
    sync();
    return root;
  }
  function request(action, fields = {}) {
    if (disposed) return false;
    const snapshot = action === "snapshot";
    const picking = action === "chooseDataDirectory";
    if (!snapshot && (state.revision < 0 || state.busy || pending)) return false;
    if (!snapshot && !picking) {
      pending = { action, fields, revision: state.revision };
      localError = "";
      sync();
    }
    let sent = false;
    try {
      sent = bridge?.applicationSettings?.(action, fields) === true;
    } catch {}
    if (!sent) {
      if (!snapshot && !picking) pending = null;
      localError = "unavailable";
      sync();
    }
    return sent;
  }
  function handleMessage(message) {
    if (disposed) return false;
    if (message?.type === "account-state" || message?.type === "diagnostic-report-state" || message?.type === "diagnostics-state") {
      return true;
    }
    if (!validApplicationSettingsState(message)) return false;
    if (message.revision <= state.revision) return true;
    const showFolderChange =
      state.revision >= 0 &&
      section === "general" &&
      !root.hidden &&
      ((message.pendingDataDirectory && message.pendingDataDirectory !== state.pendingDataDirectory) ||
        (message.dataDirectoryError && message.dataDirectoryError !== state.dataDirectoryError));
    state = { ...message, update: { ...message.update } };
    if (!message.busy) {
      confirmed = {
        language: message.language,
        performanceSettings: { ...message.performanceSettings },
        autostart: message.autostart,
        updateReminders: false,
        interfaceScale: message.interfaceScale ?? 75,
      };
    }
    if (pending && !message.busy && message.revision > pending.revision) pending = null;
    localError = "";
    sync();
    if (showFolderChange) $("[data-directory-notice]").closest(".application-settings__field").scrollIntoView?.({ block: "nearest" });
    return true;
  }
  const onClick = (event) => {
    const button = event.target.closest?.("button");
    if (!button || !root.contains(button) || button.closest("[hidden]")) return;
    if (button.hasAttribute("data-settings-back")) {
      hide();
      onBack();
      return;
    }
    if (button.dataset.settingsSection) {
      render(button.dataset.settingsSection);
      return;
    }
    if (button.dataset.settingsAction && !button.disabled && button.getAttribute("aria-disabled") !== "true") {
      request(button.dataset.settingsAction);
    }
  };
  const onChange = (event) => {
    const key = event.target.dataset.setting;
    if (!["language", "autostart"].includes(key)) return;
    if (event.target.getAttribute("aria-disabled") === "true") {
      sync();
      return;
    }
    const value = key === "language" ? event.target.value : event.target.checked;
    if (key === "language" && !["zh-CN", "zh-TW", "en"].includes(value)) {
      sync();
      return;
    }
    request(key, { value });
  };
  const onScroll = (event) => {
    if (event.target.hasAttribute?.("data-settings-panel")) {
      scroll.set(event.target.dataset.settingsPanel, event.target.scrollTop);
    }
  };
  function hide() {
    if (disposed) return;
    interfaceScale.cancel();
    captureScroll();
    root.hidden = true;
  }
  function requestSnapshot() {
    return request("snapshot");
  }
  root.addEventListener("click", onClick);
  root.addEventListener("change", onChange);
  root.addEventListener("scroll", onScroll, true);
  render();
  return {
    render,
    handleMessage,
    hide,
    requestSnapshot,
    downloadUpdate: () => false,
    installUpdate: () => false,
    logout: () => false,
    show(nextSection = "general") {
      if (disposed) return null;
      render(nextSection);
      root.hidden = false;
      $(`[data-settings-panel="${section}"]`).scrollTop = scroll.get(section) || 0;
      if (!requested) requested = requestSnapshot();
      return root;
    },
    dispose() {
      if (disposed) return;
      interfaceScale.dispose();
      disposed = true;
      root.removeEventListener("click", onClick);
      root.removeEventListener("change", onChange);
      root.removeEventListener("scroll", onScroll, true);
      pending = null;
      scroll.clear();
      root.remove();
    },
  };
}
