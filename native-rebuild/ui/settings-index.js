// Only built-in labels belong here. Never index host snapshots, task text,
// file paths or device names. A target describes navigation, never a command.
import {englishItems, modules, widgets} from './catalog.js';
import {localizeChinese} from './localization.js';
import {expandedWidgets} from './expanded-widgets.js';
import {instanceScopes} from './settings-frame.js';
import {groups, frostRows, acrylicRows} from './glass-settings.js';
import {cornerComponents} from './glass-settings-protocol.js';
import {escapeHTML} from './dom.js';

const pair = (zh, en) => [zh, en];
const names = {
  overview: ['总览', 'Overview'], dock: ['Dock 与启动台', 'Dock & Launchpad'],
  controlCenter: ['控制中心', 'Control Center'], dynamicIsland: ['灵动岛', 'Dynamic Island'],
  notifications: ['通知与提醒', 'Notifications & alerts'], beauty: ['桌面与任务栏', 'Desktop & taskbar'],
  widgets: ['桌面组件', 'Desktop widgets'], applicationSettings: ['通用设置', 'Settings'],
};
export const navigationLabels = names;
const desktop = modules.filter(item => item.toggle && !item.hidden);
const library = widgets.filter(item => !item.hidden);
const title = item => [item.title, englishItems[item.id][0]];
const action = key => `[data-action="${key}"]`;
const notify = key => `[data-island-notification-key="${key}"]`;
const entries = [];
// Spelling on the existing controls, including older names users may type.
const controlAliases = {
  'dock.positionMode': '水平位置|垂直位置|Horizontal position|Vertical position',
  'dock.bottomOffset': '距底部上移|Raise from bottom',
  'dock.runningPreview': '显示方式|Display style',
  'dock.launchpadEnabled': '启用应用|Enable Apps',
  'dock.categoriesEnabled': '应用分类|App categories',
  'dock.summonEnabled': 'Dock 栏唤出|Summon Dock',
  'dock.summonShortcutCode': '唤出快捷键|Summon shortcut',
  'dock.clearShortcut': '清除快捷键|Clear shortcut',
  'dock.material': '材质设置|Material settings',
  'dock.reflectionTransparency': '透明度比例',
  'dock.showImeIndicator': '输入法指示|IME indicator',
  'dock.showClock': '时间与通知中心|Clock & notifications',
  'dock.showStatusCapsule': '状态胶囊总开关|Status capsule',
  'dock.showStatusUsage': 'AI 额度环|AI usage ring',
  'dock.showStatusBatteryPercent': '电量百分比|Battery percentage',
  'dock.showImeBadge': '输入法标识|IME badge',
  'dock.showStatusDate': '日期|Date',
  'dock.showClockBadge': '通知中心未读提示|Unread notification dot',
  'dock.showTrayBadge': '后台应用提醒点|Background app alert dot',
  'dynamicIsland.animationSpeed': '展开 / 收缩速度|Expand / collapse speed|非常慢|非常快|Very slow|Very fast',
  'dynamicIsland.bounce': '弹动幅度|Bounce amount|轻微|常规|弹动|Subtle|Bouncy',
  'dynamicIsland.shape': '灵动岛形态|标准形态|胶囊形态|Island shape',
  'dynamicIsland.screen': '显示策略|Display policy',
  'dynamicIsland.hover': '展开模式|点击展开|悬停展开|Expansion mode',
  'dynamicIsland.autoHide': '空闲时隐藏|Hide when idle',
  'dynamicIsland.autoPopupEnabled': 'Pop up on playback',
  'dynamicIsland.messagesQQ': 'QQ 通知|QQ notifications',
  'dynamicIsland.messagesWeChat': '微信提醒|WeChat alerts',
  'dynamicIsland.messagePreview': '显示消息摘要|Show message preview',
  'dynamicIsland.waterIntervalMinutes': '提醒间隔|Reminder interval',
  'dynamicIsland.waterGoal': '每日目标|Daily goal',
  'dynamicIsland.standIntervalMinutes': '提醒间隔|Reminder interval',
  'dynamicIsland.sleepTime': '就寝时间',
  'dynamicIsland.sleepLeadMinutes': '提前提醒|Remind before',
  'dynamicIsland.offWorkTime': 'End-of-work time',
  'dynamicIsland.offWorkStyle': '提醒样式|Reminder style',
  'dynamicIsland.temperatureDropDegrees': '降温幅度',
  'dynamicIsland.batteryFullEnabled': '充电完成提醒|Fully charged alert',
  'dynamicIsland.batteryConnectEnabled': '外设连接弹窗|Device connect popup',
  'taskbar.transparentTaskbar': 'Taskbar transparency',
  'taskbar.hideBehavior': '隐藏行为|Hiding behavior',
  'icons.enableAutoHide': '自动隐藏空闲桌面图标|Auto-hide idle desktop icons',
  'icons.showIconsOnAnyInput': '任意输入时恢复图标|Restore icons on any input',
  'calendar.theme': '日历样式|Calendar style',
  'calendar.panelColor': '组件颜色|Component color',
  'calendar.highlightColor': '强调颜色|Accent color',
  'deviceBattery.brandColors': '品牌配色',
  'deviceBattery.pollInterval': '轮询间隔|Refresh interval',
  'deviceBattery.showDisconnected': '显示已断开设备',
  'deviceBattery.autoDetectUnknown': '尝试探测未知 HID 设备|Probe unknown HID devices',
  'spectrum.barWidth': '线条宽度',
  'spectrum.barGap': '线条间隔|Bar spacing',
  'pomodoro.rounds': '长休息前的专注次数|Focus sessions before a long break',
  'moments.shuffle': '随机顺序',
  'moments.interval': '每张照片停留|Time per photo',
  'organizer.showNames': '图标名称|Icon names',
  'organizer.collectNew': '自动收纳新图标',
  'applicationSettings.autostart': '开机启动|Start with Windows',
  'applicationSettings.data': '用户数据目录|User data folder',
  'applicationSettings.launchpadHotkey': '全局快捷键|Quick Launchpad|Global shortcuts',
  'applicationSettings.fullscreenBehavior': '自动降耗与沉浸场景|全屏应用 / 游戏在前台时|Power & Fullscreen throttling',
  'applicationSettings.batteryBehavior': '笔记本使用电池供电时|When running on battery',
  'applicationSettings.powerSaverBehavior': 'Windows 省电模式开启时|Battery Saver',
  'applicationSettings.remoteDesktopBehavior': '远程桌面会话期间',
  'applicationSettings.checkUpdate': '在线更新',
};
const locales = ([zh, en]) => ({'zh-CN': zh, 'zh-TW': localizeChinese(zh, 'zh-TW'), en, 'en-US': en});

// Field rows use the original key, two labels, selector, aliases, then optional
// prerequisite selector. Selectors are always constants owned by the UI.
function register(view, pillar, group, rows, tab = 'settings', section = '') {
  const path = locales(names[pillar].map((name, i) => name + ' › ' + group[i]));
  for (const [key, zh, en, selector, aliases = '', prerequisite, extra = {}] of rows) {
    const id = view + '.' + key;
    const keywords = [aliases, controlAliases[id]].filter(Boolean).flatMap(text => text.split('|'));
    if (key === 'reset') keywords.push('恢复默认设置', '恢复当前样式的默认设置', 'Restore defaults');
    if (key === 'color') keywords.push('组件颜色', 'Component color');
    if (key === 'topmost') keywords.push('Display layer');
    entries.push({
      id, label: locales([zh, en]), path, keywords, prerequisite,
      target: {view, tab, section, anchor: id, selector, pillar, ...extra},
    });
  }
}

register('dock', 'dock', ['布局与显示', 'Layout and display'], [
  ['iconScale', '图标大小', 'Icon size', '#dock-icon-scale', '缩放|scale'],
  ['iconSpacing', '图标间距', 'Icon spacing', '#dock-icon-spacing'],
  ['edge', 'Dock栏位置', 'Dock position', '#dock-edge', '四边|edge'],
  ['positionMode', '对齐方式', 'Alignment', '[data-dock-position]', '居中|偏移|center'],
  ['positionOffset', '偏移量', 'Offset', '#dock-position-offset', '', '[data-dock-position]'],
  ['bottomOffset', '距边距离', 'Distance from edge', '#dock-bottom-offset', '底部距离|边距'],
  ['screen', '显示策略', 'Display policy', '[data-dock-screen]', '屏幕|多屏|screen|monitor'],
  ['topmost', '显示层级', 'Window layer', '[data-dock-layer]', '智能隐藏|桌面层|smart hide'],
  ['showRunning', '运行区', 'Running apps', action('dock-show-running'), '运行中的应用'],
  ['runningPreview', '运行区显示方式', 'Running app previews', '[data-dock-running-preview]', '预览|图标', action('dock-show-running')],
]);
register('dock', 'dock', ['开始与启动台', 'Start and Launchpad'], [
  ['showStartMenu', '显示开始按钮', 'Show Start button', action('dock-show-start-menu'), '开始菜单|start menu'],
  ['startMenuAction', '开始按钮行为', 'Start button action', '[data-dock-start-action]', '单按 Win|Smooth 开始|系统开始', action('dock-show-start-menu')],
  ['launchpadEnabled', '应用启动台', 'Launchpad', action('dock-launchpad-enabled'), '启动台|应用面板|桌面文件夹'],
  ['categoriesEnabled', '应用分类', 'App categories', action('dock-categories-enabled'), '自定义分类|分类标签|启动台分类|categories|app categories'],
  ['launchpadTheme', '应用主题', 'Apps theme', '[data-dock-launchpad-theme]', '透明|深色|transparent', action('dock-launchpad-enabled')],
  ['launchpadScale', '应用面板大小', 'Apps size', '#dock-launchpad-scale', '启动台大小', action('dock-launchpad-enabled')],
  ['launchpadIconScale', '应用图标大小', 'Apps icon size', '#dock-launchpad-icon-scale', '', action('dock-launchpad-enabled')],
]);
register('dock', 'dock', ['唤出与动效', 'Summon and motion'], [
  ['summonEnabled', '启用唤出', 'Enable summon', action('dock-summon-enabled')],
  ['summonShortcutCode', 'Dock 唤出快捷键', 'Summon Dock shortcut', '#dock-summon-key', '录制|热键|hotkey', action('dock-summon-enabled')],
  ['clearShortcut', '清除唤出快捷键', 'Clear summon shortcut', action('dock-summon-clear'), '', action('dock-summon-enabled')],
  ['minimizeAnimation', 'Windows 窗口动画', 'Windows window animations', action('minimizeAnimation'), '原生|最小化|最大化|minimize|maximize'],
  ['minimizeToDock', '最小化到 Dock', 'Minimize to Dock', action('minimizeToDock'), '动画|收向 Dock|收回|还原|最大化|图标|原生|restore|maximize|window animation'],
  ['bounce', '动画弹性', 'Animation bounce', '[data-dock-bounce]', 'Smooth 弹窗'],
]);
register('dock', 'dock', ['外观', 'Appearance'], [
  ['material', 'Dock 材质', 'Dock material', '[data-dock-material]', '玻璃|磨砂|亚克力|glass|acrylic'],
  ['reflection', '图标倒影', 'Icon reflection', action('dock-reflection'), 'Dock 反射'],
  ['reflectionRatio', '倒影比例', 'Reflection ratio', '#dock-reflection-ratio', '', action('dock-reflection')],
  ['reflectionTransparency', '倒影透明度', 'Reflection transparency', '#dock-reflection-transparency', '', action('dock-reflection')],
  ['reset', '恢复 Dock 默认值', 'Reset Dock', action('dock-reset')],
]);
register('dock', 'controlCenter', ['面板与托盘', 'Panel and tray'], [
  ['systemTray', '控制中心入口', 'Control Center', action('dock-system-tray'), '控制中心|Smooth|勿扰|专注|蓝牙|AI 用量|do not disturb|focus'],
  ['showNotificationArea', '后台应用', 'Background apps', action('dock-show-notification-area'), '^|隐藏 ^|箭头|托盘|chevron'],
  ['nativeSystemPanel', '使用 Windows 原生控制中心', 'Use Windows Quick Settings', action('nativeSystemPanel'), 'Win+A|快速设置'],
  ['nativeSystemTray', '使用 Windows 原生系统托盘', 'Use Windows system tray', action('nativeSystemTray'), '托盘|tray'],
  ['embedTrayInControlCenter', '控制中心内嵌系统托盘', 'Embed System Tray in Control Center', action('embedTrayInControlCenter'), '内嵌|^|托盘排序|隐藏 ^|embedded tray'],
]);
register('dock', 'controlCenter', ['状态胶囊', 'Status capsule'], [
  ['showStatusCapsule', '状态胶囊总开关', 'Status capsule', action('showStatusCapsule'), '状态胶囊|隐藏胶囊|capsule'],
  ['showStatusUsage', 'AI 额度环', 'AI usage ring', action('showStatusUsage'), '反重力|Antigravity|额度|usage', action('showStatusCapsule')],
  ['showStatusNetwork', '状态栏网络', 'Status network', action('dock-show-status-network'), 'Wi-Fi|以太网|Ethernet', action('showStatusCapsule')],
  ['showStatusVolume', '状态栏音量', 'Status volume', action('dock-show-status-volume'), '滚轮调节|wheel', action('showStatusCapsule')],
  ['showStatusBattery', '状态栏电池', 'Status battery', action('dock-show-status-battery'), '电量|本机电量|电池图标', action('showStatusCapsule')],
  ['showStatusBatteryPercent', '电量百分比', 'Battery percentage', action('showStatusBatteryPercent'), '百分比|percent', action('dock-show-status-battery')],
  ['showImeIndicator', '输入法指示器', 'Input method', action('dock-show-ime-indicator'), 'IME', action('showStatusCapsule')],
  ['showImeBadge', '输入法标识', 'IME badge', action('showImeBadge'), '拼|五|徽章|badge', action('dock-show-ime-indicator')],
  ['showClock', '时间', 'Time', action('dock-show-clock'), '通知中心|历史|notification history', action('showStatusCapsule')],
  ['showStatusDate', '日期', 'Date', action('showStatusDate'), '星期|周几|date', action('showStatusCapsule')],
  ['showClockBadge', '通知中心未读提示', 'Unread notification dot', action('showClockBadge'), '未读|红点|通知点|badge', action('showStatusCapsule')],
  ['showTrayBadge', '后台应用提醒点', 'Background app alert dot', action('showTrayBadge'), '托盘红点|提醒点|attention', action('showStatusCapsule')],
]);

const islandHome = (group, rows) => register('dynamicIsland', 'dynamicIsland', group, rows, 'home');
islandHome(['外观与屏幕', 'Appearance and display'], [
  ['sizePercent', '大小', 'Size', '#island-size-percent', '无极|无级|缩放|75%|150%|scale|continuous'],
  ['size', '大小预设', 'Size presets', '[data-island-preference="size"]', '小号|标准|大号'],
  ['shape', '形状', 'Shape', '[data-island-shape]', '胶囊|capsule'],
  ['glowStyle', '卡片光效', 'Card glow', '[data-island-preference="glowStyle"]', '流光|素雅|极光|極光|无光效|無光效|aurora|subtle|none|glow|glowStyle'],
  ['material', '灵动岛材质', 'Island material', '[data-island-preference="material"]', '纯黑|玻璃|磨砂|亚克力|glass|acrylic'],
  ['screen', '显示屏幕', 'Display screen', '[data-island-screen]', '多屏|monitor'],
  ['topmost', '显示层级', 'Window layer', '#dynamicIsland-layer', '桌面层|应用上方|置顶|topmost'],
  ['resetAppearance', '重置外观', 'Reset appearance', action('dynamicIsland-resetAppearance')],
]);
const behavior = ['展开与行为', 'Expansion and behavior'];
register('dynamicIsland', 'dynamicIsland', behavior, [
  ['hover', '展开方式', 'Expand on', '[data-island-expansion]', '点击|悬停|hover|click'],
  ['hoverDelayMs', '悬停延迟', 'Hover delay', '#island-hover-delay', '', '[data-island-expansion]'],
  ['animationSpeed', '动画速度', 'Animation speed', '[data-island-preference="animationSpeed"]', '动效'],
  ['bounce', '动画弹性', 'Animation bounce', '[data-island-preference="bounce"]', '动效'],
  ['autoHide', '自动隐藏', 'Auto hide', action('dynamicIsland-autoHide'), '空闲隐藏|边缘唤出'],
  ['reset', '恢复灵动岛默认值', 'Reset Dynamic Island', action('dynamicIsland-reset')],
]);
const styles = ['唱片|黑胶|现代|vinyl|极光|专辑光效', '天气|中华万年历|almanac', '', 'CPU|内存', '待办', '翻页|像素|数码|简约|进度|大字日期|flip', '纯色样式|violet|Solid color style', '环形|卡片|条形|rings|bars'];
const components = ['组件与样式', 'Widgets and styles'];
expandedWidgets.forEach(([widget, zh, en], index) => {
  islandHome(components, [
    ['expandedLayout.' + widget, zh, en, `[data-island-expanded-toggle="${index}"]`, '展开组件|Expanded widgets|智能堆叠|Smart Stack|排序|移除|reorder'],
  ]);
  if (widget !== 'focus') register('dynamicIsland', 'dynamicIsland', components, [
    ['style.' + widget, zh + '样式', en + ' style', `[data-island-style-widget="${widget}"]`, '组件样式|Widget styles|' + styles[index]],
  ], 'home', widget);
});
register('dynamicIsland', 'notifications', ['键盘与播放', 'Keyboard and playback'], [
  ['capsLockHudEnabled', '大小写提醒', 'Caps Lock alert', action('dynamicIsland-capsLockHudEnabled'), 'caps|大写锁定|大小写|Caps Lock|大寫鎖定|Num Lock|键盘提醒'],
  ['autoPopupEnabled', '播放弹出', 'Playback pop-up', action('dynamicIsland-autoPopupEnabled'), '播放提醒|音乐弹出|音樂彈出|auto popup|playback alert'],
], 'notifications');
function notifications(group, fields) {
  register('dynamicIsland', 'notifications', group, fields.map(([key, zh, en, aliases, parent]) =>
    [key, zh, en, notify(key), aliases, parent && notify(parent), {scope: 'island-notifications'}]), 'notifications');
}
notifications(['系统通知与展示', 'System notifications'], [
  ['systemTakeoverEnabled', '接管全部 Windows 系统通知', 'Take over all Windows notifications', '接管|系统接管|勿扰|专注|全屏|静默|takeover|focus|fullscreen'],
  ['notificationBubbleMode', '通知展示方式', 'Notification presentation', '气泡|智能分流|Smart split|优先灵动岛|优先 Smooth 气泡|Prefer Dynamic Island|Prefer Smooth bubbles|Smooth|Mode 3|模式三|bubble|Dock 隐藏'],
]);
notifications(['消息', 'Messages'], [
  ['messagesQQ', 'QQ 消息', 'QQ messages'], ['messagesWeChat', '微信消息', 'WeChat messages'],
  ['messagePreview', '消息摘要', 'Message preview', '预览|隐私'], ['messageCooldownSeconds', '提醒冷却', 'Alert cooldown'],
]);
notifications(['日常关怀', 'Daily care'], [
  ['waterEnabled', '喝水', 'Drink water'], ['waterIntervalMinutes', '喝水间隔', 'Water interval', '', 'waterEnabled'],
  ['waterGoal', '喝水目标', 'Water goal', '杯数', 'waterEnabled'], ['standEnabled', '久坐', 'Take a break', '站立'],
  ['standIntervalMinutes', '久坐间隔', 'Break interval', '', 'standEnabled'], ['sleepEnabled', '睡眠', 'Bedtime'],
  ['sleepTime', '睡眠时间', 'Bedtime schedule', '', 'sleepEnabled'], ['sleepLeadMinutes', '睡前提醒', 'Bedtime lead time', '提前', 'sleepEnabled'],
  ['offWorkEnabled', '下班', 'End of work'], ['offWorkTime', '下班时间', 'End of work time', '', 'offWorkEnabled'],
  ['offWorkStyle', '下班样式', 'End of work style', 'squidward|章鱼哥', 'offWorkEnabled'],
]);
notifications(['天气', 'Weather'], [
  ['weatherSevere', '恶劣天气', 'Severe weather'], ['weatherRain', '降雨', 'Rain'],
  ['weatherTemperatureDrop', '降温', 'Temperature drop'], ['temperatureDropDegrees', '降温阈值', 'Temperature threshold', '', 'weatherTemperatureDrop'],
]);
notifications(['无线设备', 'Wireless devices'], [
  ['batteryLowEnabled', '低电量预警', 'Low battery alert', '电量'],
  ['batteryLowThreshold', '低电量阈值', 'Low battery threshold', '', 'batteryLowEnabled'],
  ['batteryTieredAlerts', '二次预警', 'Tiered alerts', '10%|5%', 'batteryLowEnabled'],
  ['batteryFullEnabled', '充满提醒', 'Full charge'], ['batteryConnectEnabled', '连接提醒', 'Device connected'],
]);

register('taskbar', 'beauty', ['Windows 任务栏', 'Windows taskbar'], [
  ['transparentTaskbar', '任务栏透明', 'Transparent taskbar', action('taskbar-transparent'), '透明化|透明'],
  ['autoHideTaskbar', '自动隐藏任务栏', 'Auto-hide taskbar', action('taskbar-autoHide')],
  ['hideBehavior', '隐藏方式', 'Hide behavior', '#taskbar-hide-behavior', '完全隐藏|系统自动隐藏|fully hidden', action('taskbar-autoHide')],
  ['reset', '恢复任务栏默认值', 'Reset taskbar', action('taskbar-reset')],
]);
register('icons', 'beauty', ['图标隐藏', 'Icon hiding'], [
  ['enableAutoHide', '空闲自动隐藏', 'Hide icons when idle', action('icons-autoHide')],
  ['autoHideDelay', '自动隐藏延迟秒数', 'Auto-hide delay', '#icons-delay', '', action('icons-autoHide')],
  ['showIconsOnAnyInput', '任意输入恢复', 'Restore icons on input', action('icons-restoreOnInput')],
  ['reset', '恢复图标默认值', 'Reset icon hiding', action('icons-reset')],
]);
for (const item of [...desktop, ...library]) {
  const widget = library.includes(item);
  register(widget ? 'widgets' : 'desktopBeauty', widget ? 'widgets' : 'overview', widget ? ['组件开关', 'Widget switches'] : ['核心模块', 'Core modules'], [
    [item.id, ...title(item), action(item.id === 'clock' ? 'toggle' : item.id + '-toggle'),
      '启用|开启|关闭|enable|disable|' + item.title + '开关' + (item.id === 'icons' ? '|双击隐藏|双击桌面|double click' : ''),
      undefined, {widgetFilter: 'all', workspaceTab: 'overview'}],
  ]);
  entries.at(-1).description = locales([item.description, englishItems[item.id][1]]);
}

const widgetFields = {
  clock: [
    ['position', '坐标位置', 'Coordinates', action('clock-position')],
    ['center', '居中', 'Center', action('clock-center')],
    ['centerHorizontal', '水平居中', 'Center horizontally', action('clock-centerHorizontal')],
  ],
  calendar: [
    ['theme', '日历主题', 'Calendar theme', '#calendar-theme', '样式|倒数日|待办|剩余|grid|split'],
    ['panelColor', '面板颜色', 'Panel color', action('calendar-panelColor')],
    ['textColor', '文字颜色', 'Text color', action('calendar-textColor')],
    ['highlightColor', '高亮颜色', 'Highlight color', action('calendar-highlightColor')],
  ],
  weather: [
    ['locationMode', '定位方式', 'Location mode', '#weather-location-mode', '自动 IP|手动定位|城市|automatic|manual'],
    ['province', '省份', 'Province', '#weather-province', '全省', '#weather-location-mode'],
    ['prefecture', '城市', 'City', '#weather-prefecture', '全市', '#weather-location-mode'],
    ['district', '区县', 'District', '#weather-district', '', '#weather-location-mode'],
    ['search', '搜索城市', 'Search cities', '#weather-city-search', '城市搜索', '#weather-location-mode'],
    ['retry', '重试定位', 'Retry location', action('weather-location-retry'), '', '#weather-location-mode'],
  ],
  organizer: [
    ['title', '收纳名称', 'Organizer name', '#organizer-title,[data-organizer-title-input]', 'F2|重命名|rename'],
    ['iconScale', '图标大小', 'Icon size', '#organizer-icon-scale'],
    ['iconSpacing', '图标间距', 'Icon spacing', '#organizer-icon-spacing'],
    ['showNames', '显示名称', 'Show names', action('organizer-show-names')],
    ['hoverMagnify', '悬停放大', 'Magnify on hover', action('organizer-hover-magnify')],
    ['collectNew', '收纳新增图标', 'Collect new icons', action('organizer-collect-new'), '自动收纳'],
  ],
  deviceBattery: [
    ['brandColors', '品牌颜色', 'Brand colors'], ['pollInterval', '检测间隔', 'Polling interval', '#deviceBattery-pollInterval', '轮询'],
    ['includeSystemBattery', '包含本机电池', 'Include system battery'],
    ['showSleeping', '显示休眠设备', 'Show sleeping devices'],
    ['showDisconnected', '显示断开设备', 'Show disconnected devices'],
    ['pauseOnFullscreen', '全屏时暂停检测', 'Pause when fullscreen'],
    ['pauseOnMaximized', '最大化时暂停检测', 'Pause when maximized'],
    ['autoDetectUnknown', '自动检测未知设备', 'Detect unknown devices'],
    ['refresh', '立即刷新', 'Refresh now'],
    ['alias', '设备别名', 'Device alias', '[data-db-alias-key]', '重命名|rename', '[data-db-devices]'],
    ['original', '恢复原名', 'Reset name', '[data-db-reset-name]', '', '[data-db-devices]'],
    ['hidden', '隐藏与恢复显示', 'Hide or show device', '[data-db-toggle-hide]', '', '[data-db-devices]'],
  ],
  music: [['enabled', '启用桌面音乐', 'Enable desktop music', '#music-desktop-enabled']],
  spectrum: [
    ['barWidth', '频谱条宽度', 'Bar width', '#spectrum-bar-width'],
    ['barGap', '频谱条间隔', 'Bar gap', '#spectrum-bar-gap'],
  ],
  pomodoro: [
    ['toggleTimer', '开始或暂停计时', 'Start or pause timer', action('pomodoro-timer-toggle')],
    ['skip', '跳过', 'Skip', action('pomodoro-timer-skip')],
    ['restart', '全部重置', 'Restart timer', action('pomodoro-timer-restart'), '统计'],
    ['focus', '专注时长', 'Focus duration', '#pomodoro-focus'],
    ['shortBreak', '短休息', 'Short break', '#pomodoro-shortBreak'],
    ['longBreak', '长休息', 'Long break', '#pomodoro-longBreak'],
    ['rounds', '轮数', 'Rounds', '#pomodoro-rounds'],
    ['autoStart', '自动开始', 'Auto start'], ['sound', '提示音', 'Sound'],
  ],
  moments: [
    ['add', '添加照片或视频', 'Add photos or videos'],
    ['remove', '移除照片或视频', 'Remove photo or video', '[data-action^="moments-remove-"]', '', action('moments-add')],
    ['clear', '全部移除', 'Remove all'], ['shuffle', '随机播放', 'Shuffle'],
    ['interval', '轮播间隔', 'Slideshow interval', '#moments-interval'],
  ],
  countdown: [
    ['edit', '编辑标题和日期', 'Edit title and date'],
    ['preset', '节日预设', 'Holiday preset', '#countdown-preset', '自定义|custom'],
    ['mode', '计数方式', 'Count mode', '#countdown-mode', '正数|倒数|count up'],
    ['date', '自定义日期', 'Custom date', '#countdown-date', '', '#countdown-preset'],
    ['yearly', '每年重复', 'Repeat yearly', action('countdown-yearly'), '', '#countdown-preset'],
    ['accent', '强调色', 'Accent color'],
  ],
};
const styleAliases = {
  clock: '翻页|数码|模拟|时钟|analog|digital|city|mond',
  spectrum: 'pulse|blocks|waves', deviceBattery: '详细|环形|紧凑|rings|compact',
};
for (const item of library) {
  const scope = item.id, view = scope === 'music' ? 'musicDesktop' : scope;
  const rows = (widgetFields[scope] || []).map(([key, zh, en, selector, ...rest]) =>
    [key, zh, en, selector || action(scope + '-' + key), ...rest]);
  if (instanceScopes.includes(scope)) rows.push(['instance', '切换组件实例', 'Switch widget instance',
    '[data-settings-instances] [aria-selected="true"]', '多实例', '.settings-side-nav__title']);
  if (!['music', 'organizer'].includes(scope)) rows.push(['scale', '组件大小', 'Widget size',
    scope === 'clock' ? '#clock-scale' : '#' + scope + '-size', '尺寸|缩放|scale']);
  if (!['music', 'organizer', 'almanac', 'calendar', 'todayTodo'].includes(scope))
    rows.push(['style', '样式', 'Style', '#' + scope + '-style', styleAliases[scope]]);
  if (['performance', 'clock', 'todayTodo', 'spectrum', 'pomodoro', 'countdown'].includes(scope))
    rows.push(['color', '颜色', 'Color', action(scope + '-color')]);
  if (scope !== 'spectrum') rows.push(['material', '材质', 'Material',
    scope === 'music' ? '#music-desktop-material' : '#' + scope + '-material', '液态玻璃|磨砂|亚克力|glass|acrylic']);
  if (scope !== 'music') rows.push(['reset', '恢复默认', 'Reset', action(scope === 'clock' ? 'reset' : scope + '-reset')]);
  register(view, 'widgets', title(item), rows);
}
register('todayTodo', 'widgets', ['待办清单', 'Tasks'], [
  ['board', '待办看板', 'To-do board', '[data-todo-board]', '今天|计划中|已完成|筛选|搜索任务|日历|新建待办|子任务|重复|备注|提醒|today|upcoming|completed|new task'],
], 'todo');

function general(section, group, rows) {
  register('applicationSettings', 'applicationSettings', group, rows, 'settings', section);
}
general('general', ['通用', 'General'], [
  ['theme', '外观主题', 'Theme', '[data-theme-mode]', '跟随系统|浅色|深色|dark|light|system'],
  ['language', '语言', 'Language', '[data-setting="language"]', '简体中文|繁體中文|English'],
  ['autostart', '开机自启', 'Start at login', '[data-setting="autostart"]', '启动|autostart', '[data-settings-action="disableHighPriorityStartup"]'],
  ['priority', '高优先级启动', 'High priority startup', '[data-settings-action="enableHighPriorityStartup"],[data-settings-action="disableHighPriorityStartup"]', '启用|移除', '[data-setting="autostart"],[data-settings-action="disableHighPriorityStartup"]'],
  ['data', '选择数据目录', 'Data folder', '[data-settings-action="chooseDataDirectory"]', '迁移|取消|路径|move data'],
  ['export', '导出配置备份', 'Export settings backup', '[data-settings-action="exportConfigBackup"]', 'ZIP'],
  ['import', '导入恢复', 'Import backup', '[data-settings-action="importConfigBackup"]', 'ZIP|还原'],
]);
general('performance', ['性能与快捷键', 'Performance & shortcuts'], [
  ['launchpadHotkey', '启动台热键', 'Launchpad hotkey', '[data-hotkey-capture]', '启动台快捷键|热键|启动台快搜|Alt+Space|Launchpad shortcut|录制'],
  ['clear', '清除启动台快捷键', 'Clear Launchpad shortcut', '[data-hotkey-clear]'],
  ['default', '恢复默认快捷键', 'Reset Launchpad shortcut', '[data-hotkey-reset]'],
  ['fullscreenBehavior', '全屏时', 'Fullscreen', '[data-performance-setting="fullscreenBehavior"]', '性能|暂停|节能|降耗'],
  ['batteryBehavior', '使用电池时', 'On battery', '[data-performance-setting="batteryBehavior"]'],
  ['powerSaverBehavior', '节电模式', 'Power saver', '[data-performance-setting="powerSaverBehavior"]'],
  ['remoteDesktopBehavior', '远程桌面', 'Remote desktop', '[data-performance-setting="remoteDesktopBehavior"]'],
  ['gamePrograms', '添加游戏', 'Add game', '[data-settings-action="chooseGame"]', '游戏白名单|game programs'],
  ['removeGame', '移除游戏', 'Remove game', '[data-remove-game]', '', '[data-settings-action="chooseGame"]'],
]);
general('about', ['关于与更新', 'About and updates'], [
  ['version', '版本与致谢', 'Version and credits', '.application-settings__version', '关于|about'],
  ['whatsNew', '查看更新亮点', 'What’s new', '[data-open-whats-new]'],
  ['checkUpdate', '检查更新', 'Check for updates', '[data-update-button]', '下载|安装重启|download|install|restart'],
]);

// Reuse the same field groups as the material editor. Inactive materials
// route to the component's material picker without changing the selection.
const materials = [
  ...groups(pair).map(([tab, label, fields]) => [tab, label, fields, 'liquid-glass']),
  ['', ['磨砂玻璃', 'Frosted glass'], frostRows(pair), 'frosted-glass'],
  ['', ['亚克力', 'Acrylic'], acrylicRows(pair), 'acrylic'],
];
for (const picker of entries.filter(entry => entry.id.endsWith('.material'))) {
  const {view, pillar, selector, tab} = picker.target;
  const group = view === 'dynamicIsland' ? ['外观与屏幕', 'Appearance and display'] : names[view] ? ['外观', 'Appearance'] :
    title(library.find(item => item.id === (view === 'musicDesktop' ? 'music' : view)));
  const rows = [['glass.reset', '重置当前材质', 'Reset material', '[data-glass-reset]', '', selector]];
  if (cornerComponents.includes(view)) rows.push(['glass.cornerRadius', '圆角', 'Corner radius', '[data-glass-key="cornerRadius"]']);
  register(view, pillar, group, rows, tab);
  for (const [glassTab, category, fields, material] of materials) {
    register(view, pillar, group.map((name, i) => name + ' › ' + category[i]),
      fields.map(([key, label]) => ['glass.' + key, ...label, key === 'blurEdge' ? '[data-glass-toggle]' :
        `[data-glass-key="${key}"],[data-glass-color="${key}"]`, '', selector, {glassTab, material}]), tab);
  }
}
export const settingsIndex = entries;
const byId = new Map(entries.map(entry => [entry.id, entry]));
export const settingById = id => byId.get(id);
export const normalizeSearch = text => String(text ?? '').normalize('NFKC').replaceAll('臺', '台').toLowerCase().replace(/\s+/gu, '');
const values = obj => [...new Set(Object.values(obj).map(normalizeSearch))];
const prepared = entries.map(entry => ({
  entry, labels: values(entry.label), paths: values(entry.path),
  aliases: values(entry.keywords.flatMap(word => [word, localizeChinese(word, 'zh-TW')])),
  descriptions: values(entry.description || {}),
}));
function score({labels, paths, aliases, descriptions}, q) {
  if (labels.includes(q)) return 100;
  if (aliases.includes(q)) return 95;
  if (labels.some(label => label.startsWith(q))) return 90;
  if (labels.some(label => label.includes(q))) return 85;
  if (aliases.some(word => word.includes(q))) return 80;
  if (paths.some(path => path.includes(q))) return 65;
  if (descriptions.some(text => text.includes(q))) return 40;
  return 0;
}

// Match compound phrases like "Dock 反射" and "天气 圆角" across breadcrumbs.
export function searchSettings(query, state = {}, options = {}) {
  const q = normalizeSearch(query);
  if (!q) return [];
  const locale = options.locale || state?.language || 'zh-CN';
  const words = String(query).trim().split(/\s+/u).map(normalizeSearch);
  const results = [];
  for (const row of prepared) {
    const rank = score(row, q) || (words.length > 1 && words.every(word => score(row, word)) ? 60 : 0);
    if (!rank) continue;
    const entry = row.entry;
    results.push({...entry, label: entry.label[locale] || entry.label['zh-CN'], path: entry.path[locale] || entry.path['zh-CN'], rank});
  }
  return results.sort((a, b) => b.rank - a.rank).slice(0, options.limit ?? results.length);
}
export function resultMarkup({label, path}) {
  return `<strong>${escapeHTML(label)}</strong><small>${escapeHTML(path)}</small>`;
}
