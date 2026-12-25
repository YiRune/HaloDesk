import { titlebarBackIcon } from "./dom.js";
import { syncSettingsControlBusy, syncSettingsPending } from "./settings-frame.js";
import { validApplicationSettingsState } from "./settings-account-protocol.js";
import { localizeChinese } from "./localization.js";
import { HALODESK_LOGO, hdIcon } from "./halodesk-icons.js";
import { openWhatsNew } from "./whats-new.js";

export { validApplicationSettingsState as isApplicationSettingsSnapshot };

const sections = ["general", "performance", "about"];
const DEFAULT_HOTKEYS = {
  launchpadHotkey: "Alt+Space",
  clipboardHotkey: "Ctrl+Shift+V",
  screenshotHotkey: "Alt+A",
};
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
    performance: "性能与快捷键",
    about: "关于",
    language: "语言",
    appearance: "外观主题",
    themeSystem: "跟随系统",
    themeDark: "曜石深色",
    themeLight: "雾白浅色",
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
    backupHeading: "配置备份与恢复",
    backupDescription: "一键导出全部本地设置、组件布局与待办为便携 .zip 备份（自动跳过本机加密剪贴板）；导入恢复前会自动保留原文件备份，重启 HaloDesk 后生效。",
    backupExport: "导出配置 (.zip)",
    backupImport: "导入恢复 (.zip)",
    backupExported: "已导出 {count} 个配置文件。",
    backupImported: "已恢复 {count} 个配置文件，请完全退出并重启 HaloDesk 使全部设置生效。",
    "backup-empty": "当前数据目录中没有可导出的配置文件。",
    "backup-invalid": "所选文件不是有效的 HaloDesk 配置备份包。",
    "backup-corrupt": "备份包校验失败（文件可能已损坏）。",
    "backup-read": "无法读取备份文件，请检查路径与权限。",
    "backup-write": "写入备份或配置失败，请重试。",
    "backup-invalid-path": "备份文件路径无效。",
    perfSceneHeading: "自动降耗与沉浸场景",
    perfSceneDescription: "在全屏游戏、使用电池或系统省电模式时自动暂停非必要动画与后台轮询，降低 CPU/GPU 占用。",
    fullscreenBehavior: "全屏应用 / 游戏在前台时",
    batteryBehavior: "笔记本使用电池供电时",
    powerSaverBehavior: "Windows 省电模式开启时",
    remoteDesktopBehavior: "远程桌面会话期间",
    behaviorPause: "自动降耗（暂停动画与高频轮询）",
    behaviorIgnore: "保持正常运行",
    gameWhitelistHeading: "游戏 / 沉浸白名单",
    gameWhitelistDescription: "针对无边框窗口化游戏或专业软件，加入白名单后只要该程序处于前台即自动进入降耗模式。",
    addGame: "添加程序…",
    removeGame: "移除",
    gameWhitelistEmpty: "暂未添加白名单程序。",
    hotkeysHeading: "全局快捷键",
    hotkeysDescription: "点击按钮后按下组合键即可修改（支持 Ctrl / Alt / Shift / Win 组合，按 Esc 取消）。",
    launchpadHotkey: "启动台快搜",
    hotkeyDisabled: "未设置",
    hotkeyListening: "请按下组合键…",
    hotkeyClear: "清除",
    hotkeyReset: "默认",
    "hotkey-invalid": "快捷键格式无效，请使用修饰键加普通按键（如 Alt+Space）。",
    version: "版本",
    aboutSubtitle: "轻量本地桌面美化工作台（开源、零账号、零弹窗、零后台推送）",
    whatsNewBtn: "查看更新亮点",
    updateHeading: "在线更新",
    updateSafeNote: "从 GitHub Releases 安全下载并校验 SHA-256，更新后完整保留你的全部设置与待办数据。",
    updateCheck: "检查更新",
    updateRecheck: "重新检查",
    updateChecking: "正在检查更新…",
    updateCurrent: "当前已是最新版本（v{version}）",
    updateAvailable: "发现新版本 v{version}",
    updateDownload: "下载并更新",
    updateDownloading: "正在下载 v{version}（{progress}%）",
    updateReady: "v{version} 已校验就绪",
    updateInstall: "立即安装并重启",
    updateInstalling: "正在启动安装程序并自动重启 HaloDesk…",
    updateIncompatible: "检测到 v{version}，但与当前安装渠道不兼容。",
    updateIdle: "点击检查 GitHub 最新版本。",
    updateOffline: "无法连接网络，请检查网络连接或代理设置。",
    updateTimeout: "检查或下载超时，请稍后重试。",
    updateTls: "安全连接校验失败，请检查系统时间或网络代理。",
    updateNetwork: "网络请求失败，请稍后重试。",
    updateChecksum: "安装包 SHA-256 校验失败，已自动丢弃，请重试。",
    updateManifest: "更新清单格式异常或缺少安全校验信息。",
    updateRateLimit: "GitHub API 请求受限，请稍后再试。",
    updateNoRelease: "暂未检测到正式发布版本。",
    updateInstaller: "无法启动更新安装程序，请重试。",
    updateInstallCancelled: "已取消安装，可点击立即安装重新启动。",
    updateCancelled: "已取消更新操作。",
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
    performance: "Performance & Shortcuts",
    about: "About",
    language: "Language",
    appearance: "Appearance",
    themeSystem: "System",
    themeDark: "Obsidian dark",
    themeLight: "Mist light",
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
    backupHeading: "Config Backup & Restore",
    backupDescription: "Export all local preferences, layouts and tasks to a portable .zip archive (excludes machine-encrypted clipboard data). Existing files are backed up before restoring; restart HaloDesk to apply.",
    backupExport: "Export Backup (.zip)",
    backupImport: "Import & Restore (.zip)",
    backupExported: "Exported {count} configuration file(s).",
    backupImported: "Restored {count} file(s). Fully quit and restart HaloDesk to apply all settings.",
    "backup-empty": "No configuration files found to export.",
    "backup-invalid": "The selected file is not a valid HaloDesk configuration backup.",
    "backup-corrupt": "Backup checksum verification failed (archive may be corrupted).",
    "backup-read": "Could not read the backup file. Check path and permissions.",
    "backup-write": "Could not write backup or configuration files. Please try again.",
    "backup-invalid-path": "Invalid backup file path.",
    perfSceneHeading: "Power & Fullscreen Throttling",
    perfSceneDescription: "Automatically pause non-essential animations and polling during fullscreen games, battery power or Windows Battery Saver.",
    fullscreenBehavior: "Fullscreen app / game in foreground",
    batteryBehavior: "When running on battery",
    powerSaverBehavior: "When Windows Battery Saver is on",
    remoteDesktopBehavior: "During Remote Desktop sessions",
    behaviorPause: "Throttle (pause animations & polling)",
    behaviorIgnore: "Keep running normally",
    gameWhitelistHeading: "Game / Focus App Whitelist",
    gameWhitelistDescription: "For borderless-windowed games or creative apps, add the executable so HaloDesk automatically enters low-overhead mode while it is focused.",
    addGame: "Add App…",
    removeGame: "Remove",
    gameWhitelistEmpty: "No whitelisted programs added yet.",
    hotkeysHeading: "Global Shortcuts",
    hotkeysDescription: "Click a shortcut button and press a key combination (Ctrl / Alt / Shift / Win + key, Esc to cancel).",
    launchpadHotkey: "Quick Launchpad",
    hotkeyDisabled: "Disabled",
    hotkeyListening: "Press keys…",
    hotkeyClear: "Clear",
    hotkeyReset: "Reset",
    "hotkey-invalid": "Invalid shortcut format. Use a modifier plus a key (e.g. Alt+Space).",
    version: "Version",
    aboutSubtitle: "Lightweight local Windows desktop suite (open-source, no login, no popups, no cloud feeds)",
    whatsNewBtn: "What's New",
    updateHeading: "Software Update",
    updateSafeNote: "Downloaded from GitHub Releases with SHA-256 verification. All your settings and tasks are preserved across updates.",
    updateCheck: "Check for Updates",
    updateRecheck: "Check Again",
    updateChecking: "Checking for updates…",
    updateCurrent: "You are up to date (v{version})",
    updateAvailable: "Update available: v{version}",
    updateDownload: "Download & Update",
    updateDownloading: "Downloading v{version} ({progress}%)",
    updateReady: "v{version} verified and ready",
    updateInstall: "Install & Restart",
    updateInstalling: "Launching installer and restarting HaloDesk…",
    updateIncompatible: "Version v{version} is incompatible with this installation channel.",
    updateIdle: "Check GitHub Releases for the latest version.",
    updateOffline: "No internet connection. Check your network or proxy settings.",
    updateTimeout: "Update request timed out. Please try again.",
    updateTls: "TLS verification failed. Check your system clock or proxy.",
    updateNetwork: "Network error while checking for updates. Please try again.",
    updateChecksum: "Installer SHA-256 verification failed. The file was discarded.",
    updateManifest: "Invalid release metadata or missing SHA-256 digest.",
    updateRateLimit: "GitHub API rate limit reached. Please try again later.",
    updateNoRelease: "No published release found yet.",
    updateInstaller: "Could not launch the update installer. Please try again.",
    updateInstallCancelled: "Installation cancelled. Click Install to try again.",
    updateCancelled: "Update cancelled.",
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
  "hotkey-invalid": "hotkey-invalid",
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
  "update-offline": "updateOffline",
  "update-timeout": "updateTimeout",
  "update-tls": "updateTls",
  "update-network": "updateNetwork",
  "update-response": "updateNetwork",
  "update-http": "updateNetwork",
  "update-redirect": "updateNetwork",
  "update-too-large": "updateManifest",
  "update-checksum": "updateChecksum",
  "update-manifest": "updateManifest",
  "update-version": "updateManifest",
  "update-incompatible": "updateIncompatible",
  "update-rate-limit": "updateRateLimit",
  "update-no-release": "updateNoRelease",
  "update-cache": "updateInstaller",
  "update-installer": "updateInstaller",
  "update-install-cancelled": "updateInstallCancelled",
  "update-cancelled": "updateCancelled",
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
  performance: icon(
    "bolt",
    "M349.4 44.6c5.9-13.7 1.5-29.7-10.6-38.5s-28.6-8-39.9 1.8l-256 224c-10 8.8-13.6 22.9-8.9 35.3S50.7 288 64 288l111.5 0L98.6 467.4c-5.9 13.7-1.5 29.7 10.6 38.5s28.6 8 39.9-1.8l256-224c10-8.8 13.6-22.9 8.9-35.3s-16.6-20.7-30-20.7l-111.5 0L349.4 44.6z",
    448,
  ),
  about: icon(
    "circle-info",
    "M256 512a256 256 0 1 0 0-512 256 256 0 1 0 0 512zM224 160a32 32 0 1 1 64 0 32 32 0 1 1 -64 0zm-8 64l48 0c13.3 0 24 10.7 24 24l0 88 8 0c13.3 0 24 10.7 24 24s-10.7 24-24 24l-80 0c-13.3 0-24-10.7-24-24s10.7-24 24-24l24 0 0-64-24 0c-13.3 0-24-10.7-24-24s10.7-24 24-24z",
  ),
};

function hotkeyFromEvent(event) {
  const mods = [];
  if (event.ctrlKey) mods.push("Ctrl");
  if (event.altKey) mods.push("Alt");
  if (event.shiftKey) mods.push("Shift");
  if (event.metaKey) mods.push("Win");
  if (!mods.length) return null;
  let key = "";
  const code = event.code || "";
  if (/^Key[A-Z]$/.test(code)) key = code.slice(3);
  else if (/^Digit[0-9]$/.test(code)) key = code.slice(5);
  else if (/^F([1-9]|1[0-2])$/.test(code)) key = code;
  else if (code === "Space" || event.key === " ") key = "Space";
  else if (["Tab", "Insert", "Delete", "Home", "End", "PrintScreen"].includes(code)) key = code;
  else if (typeof event.key === "string" && /^[a-zA-Z0-9]$/.test(event.key)) key = event.key.toUpperCase();
  if (!key) return null;
  const combo = [...mods, key].join("+");
  if (combo === "Ctrl+Alt+Delete" || combo === "Alt+F4") return null;
  return combo;
}

function fileBasename(fullPath) {
  const parts = String(fullPath || "").split(/[\\/]/);
  return parts[parts.length - 1] || fullPath;
}

export function mountApplicationSettings(host, { bridge, theme = null, onBack = () => {}, onLanguage = () => {} } = {}) {
  const doc = host.ownerDocument;
  const root = doc.createElement("div");
  root.className = "application-settings";
  root.dataset.applicationSettings = "";
  root.innerHTML = `<button type="button" class="settings-side-nav__back settings-side-nav__back--titlebar" data-settings-back>${titlebarBackIcon}</button><aside class="application-settings__nav settings-side-nav"><div class="application-settings__title-row">
    <h1 class="settings-side-nav__title" data-settings-text="settings"></h1></div>
    <nav class="settings-side-nav__links">${sections.map((s) => `<button type="button" data-settings-section="${s}">${sectionIcon[s]}<span class="settings-side-nav__label" data-settings-text="${s}"></span></button>`).join("")}</nav></aside>
    <section class="application-settings__content"><h2 data-settings-heading></h2>
    <div class="application-settings__body"><div class="application-settings__panel" data-settings-panel="general">
    <div class="application-settings__fields">
    <div class="application-settings__field" data-theme-control><span class="application-settings__label" data-settings-text="appearance"></span>
    <div class="hd-theme-picker" role="group" aria-label="外观主题">
    <button type="button" class="hd-theme-option" data-theme-mode="system" aria-pressed="false">${hdIcon("monitor")}<span data-settings-text="themeSystem"></span></button>
    <button type="button" class="hd-theme-option" data-theme-mode="dark" aria-pressed="true">${hdIcon("moon")}<span data-settings-text="themeDark"></span></button>
    <button type="button" class="hd-theme-option" data-theme-mode="light" aria-pressed="false">${hdIcon("sun")}<span data-settings-text="themeLight"></span></button>
    </div></div>
    <label class="application-settings__field"><span class="application-settings__label" data-settings-text="language"></span>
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
    <div class="application-settings__field"><div class="application-settings__label" data-settings-text="dataFolder"></div>
    <div class="application-settings__path-row"><code class="application-settings__path" data-settings-path="data">—</code>
    <button type="button" class="application-settings__path-button" data-settings-action="chooseDataDirectory" data-settings-text="changeFolder"></button></div>
    <p class="application-settings__message error" data-directory-error role="alert" hidden></p>
    <div class="application-settings__description application-settings__directory-note" role="status">
    <div data-directory-notice></div><div data-settings-text="dataFolderCancel" hidden></div></div></div>
    <div class="application-settings__field" data-backup-card>
    <div class="application-settings__label" data-settings-text="backupHeading"></div>
    <p class="application-settings__description" data-settings-text="backupDescription"></p>
    <div class="hd-backup-actions">
    <button type="button" class="application-settings__path-button hd-backup-btn--primary" data-settings-action="exportConfigBackup" data-settings-text="backupExport"></button>
    <button type="button" class="application-settings__path-button" data-settings-action="importConfigBackup" data-settings-text="backupImport"></button>
    </div>
    <p class="hd-backup-status" data-backup-status role="status" hidden></p>
    </div></div></div>
    <div class="application-settings__panel" data-settings-panel="performance" hidden>
    <div class="application-settings__fields">
    <div class="application-settings__field">
    <div class="application-settings__label" data-settings-text="hotkeysHeading"></div>
    <p class="application-settings__description" data-settings-text="hotkeysDescription"></p>
    <div class="hd-hotkey-list">
    <div class="hd-hotkey-row">
      <span class="hd-hotkey-row__label" data-settings-text="launchpadHotkey"></span>
      <div class="hd-hotkey-row__controls">
        <button type="button" class="hd-hotkey-btn" data-hotkey-capture="launchpadHotkey"></button>
        <button type="button" class="hd-hotkey-mini" data-hotkey-reset="launchpadHotkey" data-settings-text="hotkeyReset"></button>
        <button type="button" class="hd-hotkey-mini" data-hotkey-clear="launchpadHotkey" data-settings-text="hotkeyClear"></button>
      </div>
    </div>
    </div></div>
    <div class="application-settings__field">
    <div class="application-settings__label" data-settings-text="perfSceneHeading"></div>
    <p class="application-settings__description" data-settings-text="perfSceneDescription"></p>
    <div class="hd-perf-grid">
      <label class="hd-perf-select-row"><span data-settings-text="fullscreenBehavior"></span>
        <select data-performance-setting="fullscreenBehavior"><option value="pause" data-settings-text="behaviorPause"></option><option value="ignore" data-settings-text="behaviorIgnore"></option></select></label>
      <label class="hd-perf-select-row"><span data-settings-text="batteryBehavior"></span>
        <select data-performance-setting="batteryBehavior"><option value="pause" data-settings-text="behaviorPause"></option><option value="ignore" data-settings-text="behaviorIgnore"></option></select></label>
      <label class="hd-perf-select-row"><span data-settings-text="powerSaverBehavior"></span>
        <select data-performance-setting="powerSaverBehavior"><option value="pause" data-settings-text="behaviorPause"></option><option value="ignore" data-settings-text="behaviorIgnore"></option></select></label>
      <label class="hd-perf-select-row"><span data-settings-text="remoteDesktopBehavior"></span>
        <select data-performance-setting="remoteDesktopBehavior"><option value="pause" data-settings-text="behaviorPause"></option><option value="ignore" data-settings-text="behaviorIgnore"></option></select></label>
    </div></div>
    <div class="application-settings__field">
    <div class="hd-whitelist-head">
      <div class="application-settings__label" data-settings-text="gameWhitelistHeading"></div>
      <button type="button" class="application-settings__path-button application-settings__priority-button" data-settings-action="chooseGame" data-settings-text="addGame"></button>
    </div>
    <p class="application-settings__description" data-settings-text="gameWhitelistDescription"></p>
    <div class="hd-game-list" data-game-programs></div>
    </div></div></div>
    <div class="application-settings__panel application-settings__about" data-settings-panel="about" hidden>
    <div class="application-settings__brand"><div class="application-settings__logo">${HALODESK_LOGO}</div><div class="application-settings__brand-name">HaloDesk</div>
    <div class="application-settings__version"><span data-settings-text="version"></span> 2.1.1</div>
    <p class="application-settings__description" data-settings-text="aboutSubtitle"></p>
    <div class="hd-about-pills"><span>AGPL-3.0</span><span>Local-first</span><span>240Hz Ready</span><button type="button" class="hd-about-whats-new-btn" data-open-whats-new data-settings-text="whatsNewBtn"></button></div></div>
    <div class="application-settings__field hd-update-card" data-update-card>
    <div class="hd-update-card__row">
    <div class="hd-update-card__info">
    <span class="application-settings__label" data-settings-text="updateHeading"></span>
    <p class="hd-update-card__status" data-update-status></p>
    </div>
    <button type="button" class="hd-update-card__btn" data-settings-action="checkUpdate" data-update-button></button>
    </div>
    <div class="hd-update-progress" data-update-progress hidden><div class="hd-update-progress__bar" data-update-progress-bar></div></div>
    <p class="application-settings__description hd-update-card__note" data-settings-text="updateSafeNote"></p>
    </div></div></div>
    <p class="application-settings__message" data-settings-message role="status" aria-live="polite"></p></section>`;
  host.replaceChildren(root);
  const $ = (selector) => root.querySelector(selector);
  const panels = [...root.querySelectorAll("[data-settings-panel]")];
  let state = {
    revision: -1,
    language: "zh-CN",
    performanceSettings: { ...defaultPerformanceSettings },
    gamePrograms: [],
    launchpadHotkey: DEFAULT_HOTKEYS.launchpadHotkey,
    clipboardHotkey: DEFAULT_HOTKEYS.clipboardHotkey,
    screenshotHotkey: DEFAULT_HOTKEYS.screenshotHotkey,
    backupStatus: "",
    backupError: "",
    backupFileCount: 0,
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
    launchpadHotkey: DEFAULT_HOTKEYS.launchpadHotkey,
    clipboardHotkey: DEFAULT_HOTKEYS.clipboardHotkey,
    screenshotHotkey: DEFAULT_HOTKEYS.screenshotHotkey,
  };
  let section = "general";
  let pending = null;
  let capturingHotkey = "";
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
  function sync() {
    if (disposed) return;
    syncSettingsPending(root, state.revision >= 0 && (state.busy || !!pending));
    const language = effective("language");
    const t = text[language] || text["zh-CN"];
    root.lang = language;
    root.dataset.settingsSection = section;
    root.querySelector("nav").setAttribute("aria-label", t.categories);
    const themePicker = root.querySelector(".hd-theme-picker");
    if (themePicker) themePicker.setAttribute("aria-label", t.appearance);
    root.querySelectorAll("[data-settings-text]").forEach((e) => {
      if (t[e.dataset.settingsText] !== undefined) e.textContent = t[e.dataset.settingsText];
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
    syncTheme();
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
    syncSettingsControlBusy($('[data-settings-action="exportConfigBackup"]'), busy);
    syncSettingsControlBusy($('[data-settings-action="importConfigBackup"]'), busy);
    const backupEl = $("[data-backup-status]");
    if (backupEl) {
      let backupMsg = "";
      let backupErr = false;
      if (state.backupStatus === "exported") {
        backupMsg = t.backupExported.replace("{count}", String(state.backupFileCount || 0));
      } else if (state.backupStatus === "imported") {
        backupMsg = t.backupImported.replace("{count}", String(state.backupFileCount || 0));
      } else if (state.backupStatus === "error") {
        backupErr = true;
        backupMsg = t[state.backupError] || t.failure;
      }
      backupEl.textContent = backupMsg;
      backupEl.hidden = !backupMsg;
      backupEl.classList.toggle("is-error", backupErr);
      backupEl.classList.toggle("is-success", !backupErr && !!backupMsg);
    }
    for (const key of ["language", "autostart"]) {
      const control = root.querySelector('[data-setting="' + key + '"]');
      if (key === "language") control.value = effective(key);
      else {
        control.checked = effective(key);
        control.setAttribute("aria-checked", String(effective(key)));
      }
      syncSettingsControlBusy(control, busy);
    }
    const perf = effective("performanceSettings") || defaultPerformanceSettings;
    root.querySelectorAll("[data-performance-setting]").forEach((select) => {
      const prop = select.dataset.performanceSetting;
      if (prop in perf) select.value = perf[prop];
      syncSettingsControlBusy(select, busy);
    });
    for (const hkKey of ["launchpadHotkey"]) {
      const btn = root.querySelector(`[data-hotkey-capture="${hkKey}"]`);
      const clearBtn = root.querySelector(`[data-hotkey-clear="${hkKey}"]`);
      const resetBtn = root.querySelector(`[data-hotkey-reset="${hkKey}"]`);
      const val = effective(hkKey) ?? DEFAULT_HOTKEYS[hkKey];
      const listening = capturingHotkey === hkKey;
      if (btn) {
        btn.textContent = listening ? t.hotkeyListening : val || t.hotkeyDisabled;
        btn.classList.toggle("is-capturing", listening);
        btn.classList.toggle("is-empty", !listening && !val);
        syncSettingsControlBusy(btn, busy);
      }
      if (clearBtn) syncSettingsControlBusy(clearBtn, busy || !val);
      if (resetBtn) syncSettingsControlBusy(resetBtn, busy || val === DEFAULT_HOTKEYS[hkKey]);
    }
    const addGameBtn = $('[data-settings-action="chooseGame"]');
    const games = Array.isArray(state.gamePrograms) ? state.gamePrograms : [];
    if (addGameBtn) syncSettingsControlBusy(addGameBtn, busy || games.length >= 16);
    const gameList = $("[data-game-programs]");
    if (gameList) {
      gameList.replaceChildren();
      if (!games.length) {
        const empty = doc.createElement("p");
        empty.className = "hd-game-list__empty";
        empty.textContent = t.gameWhitelistEmpty;
        gameList.appendChild(empty);
      } else {
        games.forEach((program, idx) => {
          const row = doc.createElement("div");
          row.className = "hd-game-row";
          const info = doc.createElement("div");
          info.className = "hd-game-row__info";
          const name = doc.createElement("strong");
          name.className = "hd-game-row__name";
          name.textContent = fileBasename(program);
          const full = doc.createElement("code");
          full.className = "hd-game-row__path";
          full.textContent = program;
          full.title = program;
          info.append(name, full);
          const removeBtn = doc.createElement("button");
          removeBtn.type = "button";
          removeBtn.className = "hd-game-row__remove";
          removeBtn.dataset.removeGame = String(idx);
          removeBtn.textContent = t.removeGame;
          syncSettingsControlBusy(removeBtn, busy);
          row.append(info, removeBtn);
          gameList.appendChild(row);
        });
      }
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
    const upd = state.update || { status: "idle", version: "", progress: 0 };
    const updStatusEl = $("[data-update-status]");
    const updBtn = $("[data-update-button]");
    const updProgress = $("[data-update-progress]");
    const updBar = $("[data-update-progress-bar]");
    if (updStatusEl && updBtn && updProgress && updBar) {
      const fmt = (tpl) => (tpl || "").replace("{version}", upd.version || "2.1.1").replace("{progress}", String(upd.progress ?? 0));
      let statusText = t.updateIdle;
      let btnLabel = t.updateCheck;
      let btnAction = "checkUpdate";
      let btnDisabled = busy;
      let primary = false;
      if (upd.status === "checking") {
        statusText = t.updateChecking;
        btnLabel = t.updateChecking;
        btnDisabled = true;
      } else if (upd.status === "current") {
        statusText = fmt(t.updateCurrent);
        btnLabel = t.updateRecheck;
      } else if (upd.status === "available") {
        statusText = fmt(t.updateAvailable);
        btnLabel = t.updateDownload;
        btnAction = "downloadUpdate";
        primary = true;
      } else if (upd.status === "downloading") {
        statusText = fmt(t.updateDownloading);
        btnLabel = `${upd.progress ?? 0}%`;
        btnAction = "downloadUpdate";
        btnDisabled = true;
      } else if (upd.status === "ready") {
        statusText = fmt(t.updateReady);
        btnLabel = t.updateInstall;
        btnAction = "installUpdate";
        primary = true;
      } else if (upd.status === "installing") {
        statusText = t.updateInstalling;
        btnLabel = t.updateInstall;
        btnAction = "installUpdate";
        btnDisabled = true;
      } else if (upd.status === "incompatible") {
        statusText = fmt(t.updateIncompatible);
        btnLabel = t.updateRecheck;
      } else if (upd.status === "error") {
        const errCode = (state.error || "").toLowerCase().replaceAll("_", "-");
        statusText = t[errorKeys[errCode]] || t.updateNetwork;
        btnLabel = t.updateRecheck;
      }
      updStatusEl.textContent = statusText;
      updStatusEl.classList.toggle("is-available", upd.status === "available" || upd.status === "ready");
      updStatusEl.classList.toggle("is-error", upd.status === "error");
      updBtn.textContent = btnLabel;
      updBtn.dataset.settingsAction = btnAction;
      updBtn.classList.toggle("is-primary", primary);
      syncSettingsControlBusy(updBtn, btnDisabled);
      updProgress.hidden = upd.status !== "downloading";
      updBar.style.width = `${Math.max(0, Math.min(100, Number(upd.progress) || 0))}%`;
    }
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
    capturingHotkey = "";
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
    const immediate = action === "triggerScreenshot";
    const picking = ["chooseDataDirectory", "chooseGame", "exportConfigBackup", "importConfigBackup"].includes(action);
    if (!snapshot && !immediate && (state.revision < 0 || state.busy || pending)) return false;
    if (!snapshot && !picking && !immediate) {
      pending = { action, fields, revision: state.revision };
      localError = "";
      sync();
    }
    let sent = false;
    try {
      sent = bridge?.applicationSettings?.(action, fields) === true;
    } catch {}
    if (!sent) {
      if (!snapshot && !picking && !immediate) pending = null;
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
    state = {
      ...message,
      gamePrograms: Array.isArray(message.gamePrograms) ? [...message.gamePrograms] : [],
      launchpadHotkey: Object.hasOwn(message, "launchpadHotkey") ? message.launchpadHotkey : DEFAULT_HOTKEYS.launchpadHotkey,
      clipboardHotkey: Object.hasOwn(message, "clipboardHotkey") ? message.clipboardHotkey : DEFAULT_HOTKEYS.clipboardHotkey,
      screenshotHotkey: Object.hasOwn(message, "screenshotHotkey") ? message.screenshotHotkey : DEFAULT_HOTKEYS.screenshotHotkey,
      backupStatus: message.backupStatus || "",
      backupError: message.backupError || "",
      backupFileCount: message.backupFileCount || 0,
      update: { ...message.update },
    };
    if (!message.busy) {
      confirmed = {
        language: message.language,
        performanceSettings: { ...message.performanceSettings },
        autostart: message.autostart,
        updateReminders: false,
        launchpadHotkey: state.launchpadHotkey,
        clipboardHotkey: state.clipboardHotkey,
        screenshotHotkey: state.screenshotHotkey,
      };
    }
    if (pending && !message.busy && message.revision > pending.revision) pending = null;
    localError = "";
    sync();
    if (showFolderChange) $("[data-directory-notice]").closest(".application-settings__field").scrollIntoView?.({ block: "nearest" });
    return true;
  }
  function syncTheme() {
    if (disposed) return;
    const current = theme?.getMode?.() || "dark";
    root.querySelectorAll("[data-theme-mode]").forEach((btn) => {
      btn.setAttribute("aria-pressed", String(btn.dataset.themeMode === current));
    });
  }
  const onKeyDown = (event) => {
    if (!capturingHotkey || disposed) return;
    event.preventDefault();
    event.stopPropagation();
    if (event.key === "Escape") {
      capturingHotkey = "";
      sync();
      return;
    }
    if (["Control", "Alt", "Shift", "Meta"].includes(event.key)) return;
    const combo = hotkeyFromEvent(event);
    if (!combo) return;
    const targetAction = capturingHotkey;
    capturingHotkey = "";
    request(targetAction, { value: combo });
  };
  const onClick = (event) => {
    const button = event.target.closest?.("button");
    if (!button || !root.contains(button) || button.closest("[hidden]")) return;
    if (capturingHotkey && button.dataset.hotkeyCapture !== capturingHotkey) {
      capturingHotkey = "";
      sync();
    }
    if (button.dataset.themeMode) {
      theme?.setMode?.(button.dataset.themeMode);
      syncTheme();
      return;
    }
    if (button.hasAttribute("data-settings-back")) {
      hide();
      onBack();
      return;
    }
    if (button.dataset.settingsSection) {
      render(button.dataset.settingsSection);
      return;
    }
    if (button.dataset.hotkeyCapture && !button.disabled && button.getAttribute("aria-disabled") !== "true") {
      capturingHotkey = capturingHotkey === button.dataset.hotkeyCapture ? "" : button.dataset.hotkeyCapture;
      sync();
      return;
    }
    if (button.dataset.hotkeyClear && !button.disabled && button.getAttribute("aria-disabled") !== "true") {
      request(button.dataset.hotkeyClear, { value: "" });
      return;
    }
    if (button.dataset.hotkeyReset && !button.disabled && button.getAttribute("aria-disabled") !== "true") {
      const key = button.dataset.hotkeyReset;
      request(key, { value: DEFAULT_HOTKEYS[key] });
      return;
    }
    if (button.dataset.removeGame !== undefined && !button.disabled && button.getAttribute("aria-disabled") !== "true") {
      const index = Number(button.dataset.removeGame);
      if (Number.isInteger(index) && index >= 0 && index < 16) request("removeGame", { value: index });
      return;
    }
    if (button.hasAttribute("data-open-whats-new")) {
      openWhatsNew();
      return;
    }
    if (button.dataset.settingsAction && !button.disabled && button.getAttribute("aria-disabled") !== "true") {
      request(button.dataset.settingsAction);
    }
  };
  const onChange = (event) => {
    const perfKey = event.target.dataset.performanceSetting;
    if (perfKey) {
      if (event.target.getAttribute("aria-disabled") === "true") { sync(); return; }
      const val = event.target.value;
      if (!["pause", "ignore"].includes(val)) { sync(); return; }
      const next = { ...(confirmed.performanceSettings || defaultPerformanceSettings), [perfKey]: val };
      request("performanceSettings", { value: next });
      return;
    }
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
    capturingHotkey = "";
    captureScroll();
    root.hidden = true;
  }
  function requestSnapshot() {
    return request("snapshot");
  }
  root.addEventListener("click", onClick);
  root.addEventListener("change", onChange);
  root.addEventListener("scroll", onScroll, true);
  doc.addEventListener("keydown", onKeyDown, true);
  render();
  return {
    render,
    handleMessage,
    hide,
    requestSnapshot,
    syncTheme,
    downloadUpdate: () => request("downloadUpdate"),
    installUpdate: () => request("installUpdate"),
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
      disposed = true;
      capturingHotkey = "";
      root.removeEventListener("click", onClick);
      root.removeEventListener("change", onChange);
      root.removeEventListener("scroll", onScroll, true);
      doc.removeEventListener("keydown", onKeyDown, true);
      pending = null;
      scroll.clear();
      root.remove();
    },
  };
}
