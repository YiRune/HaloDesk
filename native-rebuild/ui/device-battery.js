import {escapeHTML as h, toggle} from './dom.js';
import {settingsFrame, settingsGroup, settingsSelect, syncSettingsSelect, settingsReset} from './settings-frame.js';
import {settingsWidgetSize, syncWidgetSize} from './settings-range.js';
import {glassSettingsSection} from './glass-settings.js';
import {t} from './localization.js';

const materials = () => [
  ['liquid-glass', t('液态玻璃', 'Liquid glass')],
  ['frosted-glass', t('磨砂玻璃', 'Frosted glass')],
  ['acrylic', t('亚克力材质', 'Acrylic')],
  ['none', t('无材质', 'No material')],
];
const styles = () => [
  ['1', t('样式一 · 详细列表', 'Style 1 · Detailed list')],
  ['2', t('样式二 · 环形网格', 'Style 2 · Ring grid')],
  ['3', t('样式三 · 紧凑横条', 'Style 3 · Compact strip')],
];
const pollIntervals = () => [
  ['30', t('30 秒', '30 s')],
  ['60', t('1 分钟', '1 min')],
  ['120', t('2 分钟', '2 min')],
  ['300', t('5 分钟', '5 min')],
];
const defaultWidthForStyle = style => style === '2' ? 260 : style === '3' ? 380 : 360;

const kindLabel = kind => ({
  laptop: t('本机', 'Laptop'),
  mouse: t('鼠标', 'Mouse'),
  headset: t('耳机', 'Headset'),
  keyboard: t('键盘', 'Keyboard'),
  gamepad: t('手柄', 'Gamepad'),
  phone: t('手机', 'Phone'),
  microphone: t('麦克风', 'Mic'),
  speaker: t('音箱', 'Speaker'),
  other: t('外设', 'Device'),
}[kind] || t('外设', 'Device'));

function formatReading(d) {
  if (!d.connected) return t('已断开', 'Disconnected');
  if (!d.isSystemBattery && d.charging && !d.full) return t('充电中', 'Charging');
  const hasPct = d.percent >= 0 && d.percent <= 100;
  if (!hasPct && !d.levelText) {
    if (d.full) return t('已充满', 'Full');
    if (d.charging) return t('充电中', 'Charging');
  }
  const pct = hasPct ? `${d.percent}%` : (d.levelText || '--');
  const flags = [];
  if (d.asleep) flags.push(t('休眠', 'Sleeping'));
  if (d.full) flags.push(t('已满', 'Full'));
  else if (d.charging) flags.push(t('充电中', 'Charging'));
  return flags.length ? `${pct} · ${flags.join(' · ')}` : pct;
}

function renderDevicesMarkup(devices, initialPollDone, disabled) {
  if (!devices || !devices.length) {
    const emptyText = initialPollDone
      ? t('暂未发现支持电量读取的设备。连接无线鼠标、键盘、耳机或手柄后会自动出现。',
          'No battery-reporting devices found yet. Connect a wireless mouse, keyboard, headset, or controller.')
      : t('正在扫描无线设备与本机电池…', 'Scanning wireless devices and system battery…');
    return `<p class="db-empty">${h(emptyText)}</p>`;
  }
  return `<div class="db-device-list">${devices.map(d => {
    const renamed = d.name !== d.originalName;
    const subParts = [kindLabel(d.kind)];
    if (d.via) subParts.push(d.via);
    if (d.detail) subParts.push(d.detail);
    return `<div class="db-device-row${d.hidden ? ' is-hidden' : ''}" data-db-row="${h(d.key)}">
      <div class="db-device-main">
        <div class="db-device-title-line">
          <input type="text" class="db-alias-input" maxlength="64" value="${h(d.name)}"
            data-db-alias-key="${h(d.key)}" data-db-original="${h(d.originalName)}"
            aria-label="${h(t('自定义设备名称', 'Custom device name'))}"${disabled ? ' disabled' : ''}>
          <span class="db-device-reading${!d.charging && d.connected && d.percent >= 0 && d.percent <= 20 ? ' is-low' : ''}">${h(formatReading(d))}</span>
        </div>
        <div class="db-device-meta">
          <span>${h(subParts.join(' · '))}</span>
          <div class="db-device-actions">
            ${renamed ? `<button type="button" class="db-chip-btn" data-db-reset-name="${h(d.key)}"${disabled ? ' disabled' : ''}>${t('恢复原名', 'Reset name')}</button>` : ''}
            <button type="button" class="db-chip-btn" data-db-toggle-hide="${h(d.key)}" data-db-hidden="${d.hidden ? 'true' : 'false'}"${disabled ? ' disabled' : ''}>${d.hidden ? t('恢复显示', 'Show') : t('隐藏', 'Hide')}</button>
          </div>
        </div>
      </div>
    </div>`;
  }).join('')}</div>`;
}

export function deviceBatteryStatus(state) {
  if (state.deviceBatteryStatus === 'saving') return '';
  if (state.deviceBatteryStatus === 'loading') return t('正在读取设置...', 'Loading settings...');
  if (state.deviceBatteryStatus === 'unavailable') return t('桌面宿主未连接，设备电量设置未保存', 'Desktop host disconnected. Device battery settings were not saved.');
  if (state.deviceBatteryStatus === 'error') return {
    runtime: t('设备电量组件启动失败，请检查安装文件', 'Could not start the device battery widget. Check the installation files.'),
    layer: t('无法把设备电量组件放到桌面层，可能有更高权限的覆盖窗口；请关闭后重试', 'Could not place the device battery widget on the desktop layer. Close higher-privilege overlays and try again.'),
    save: t('设备电量设置保存失败，已恢复此前设置，请重试', 'Could not save device battery settings. Previous settings restored.'),
    rollback: t('设备电量组件恢复失败，请重新启用组件', 'Could not restore the device battery widget. Enable it again.'),
  }[state.deviceBatteryError] || t('设备电量配置读取失败，当前使用默认设置；尚未保存', 'Could not load device battery settings. Using defaults.');
  if (state.deviceBatteryLoadStatus === 'recovered') return t('已从备份恢复设备电量配置，尚未保存到主配置', 'Device battery settings restored from backup.');
  if (state.deviceBatteryMaterialStatus === 'transparent-fallback') return t('当前使用兼容材质', 'Using a compatible material.');
  return '';
}

export function deviceBatteryNotice(state, {previousStatus, hasInlineStatus = false} = {}) {
  if (hasInlineStatus) return null;
  if (['error', 'unavailable', 'recovered'].includes(state.deviceBatteryStatus)) return deviceBatteryStatus(state);
  if (state.deviceBatteryStatus === 'saved' && previousStatus === 'saving') return t('设备电量设置已应用并保存', 'Device battery settings applied and saved');
  return null;
}

export function deviceBatteryPage(state, tab = 'settings') {
  const description = t('实时显示无线鼠标、键盘、耳机、手柄与本机电池电量，支持 100+ 品牌 2.4G/蓝牙直连读取。',
    'Monitor battery levels for wireless mice, keyboards, headsets, controllers, and this PC across 100+ brands over 2.4 GHz and Bluetooth.');
  const disabled = state.deviceBatteryStatus === 'saving';
  const p = state.deviceBattery;
  const style = p.style || '1';
  const defaultW = defaultWidthForStyle(style);
  const body = tab === 'settings'
    ? settingsGroup(
        `<div class="setting-row"><label for="deviceBattery-style">${t('组件样式', 'Style')}</label>${settingsSelect('deviceBattery-style', t('组件样式', 'Style'), style, styles(), disabled)}</div>` +
        `<div class="setting-row">${settingsWidgetSize('deviceBattery-size', p.width ?? defaultW, defaultW, disabled, 'deviceBattery')}</div>` +
        `<div class="setting-row"><label for="deviceBattery-material">${t('材质设置', 'Material')}</label>${settingsSelect('deviceBattery-material', t('材质设置', 'Material'), p.material, materials(), disabled)}</div>` +
        `<div class="setting-row"><label>${t('品牌配色', 'Brand colors')}</label>${toggle(!!p.brandColors, t('品牌配色', 'Brand colors'), 'deviceBattery-brandColors', disabled)}</div>`,
        t('外观', 'Appearance')) +
      glassSettingsSection('deviceBattery') +
      settingsGroup(
        `<div class="setting-row"><label for="deviceBattery-pollInterval">${t('轮询间隔', 'Refresh interval')}</label>${settingsSelect('deviceBattery-pollInterval', t('轮询间隔', 'Refresh interval'), String(p.pollInterval ?? 60), pollIntervals(), disabled)}</div>` +
        `<div class="setting-row"><label>${t('包含本机电池', 'Include PC battery')}</label>${toggle(p.includeSystemBattery !== false, t('包含本机电池', 'Include PC battery'), 'deviceBattery-includeSystemBattery', disabled)}</div>` +
        `<div class="setting-row"><label>${t('显示休眠设备', 'Show sleeping devices')}</label>${toggle(p.showSleeping !== false, t('显示休眠设备', 'Show sleeping devices'), 'deviceBattery-showSleeping', disabled)}</div>` +
        `<div class="setting-row"><label>${t('显示已断开设备', 'Show disconnected devices')}</label>${toggle(!!p.showDisconnected, t('显示已断开设备', 'Show disconnected devices'), 'deviceBattery-showDisconnected', disabled)}</div>` +
        `<div class="setting-row"><label>${t('全屏时暂停检测', 'Pause polling in fullscreen')}</label>${toggle(!!p.pauseOnFullscreen, t('全屏时暂停检测', 'Pause polling in fullscreen'), 'deviceBattery-pauseOnFullscreen', disabled)}</div>` +
        `<div class="setting-row"><label>${t('窗口最大化时暂停检测', 'Pause polling when maximized')}</label>${toggle(!!p.pauseOnMaximized, t('窗口最大化时暂停检测', 'Pause polling when maximized'), 'deviceBattery-pauseOnMaximized', disabled)}</div>` +
        `<div class="setting-row"><label>${t('尝试探测未知 HID 设备（实验性）', 'Probe unknown HID devices (experimental)')}</label>${toggle(!!p.autoDetectUnknown, t('尝试探测未知 HID 设备', 'Probe unknown HID devices'), 'deviceBattery-autoDetectUnknown', disabled)}</div>`,
        t('监测与显示', 'Monitoring')) +
      settingsGroup(
        `<div class="db-head-row"><span class="db-head-hint">${t('点击名称即可重命名（回车保存）；隐藏后同步不在桌面组件、灵动岛与控制中心弹出提醒。', 'Edit a name and press Enter to rename; hidden devices are muted across widget, island, and alerts.')}</span><button type="button" class="db-refresh-btn" data-action="deviceBattery-refresh"${disabled ? ' disabled' : ''}>${t('立即刷新', 'Refresh now')}</button></div>` +
        `<div data-db-devices>${renderDevicesMarkup(p.devices || [], !!p.initialPollDone, disabled)}</div>`,
        t('已发现设备', 'Discovered devices')) +
      `${settingsReset('deviceBattery-reset', disabled)}`
    : `<div class="settings-details"><h3>${t('功能说明', 'About this widget')}</h3><p>${h(description)}</p><p>${t('后台共享同一套原生低功耗采集服务，同时驱动桌面组件、灵动岛设备电量卡片/实时提醒与控制中心外设电量显示；无需安装雷蛇、罗技等臃肿厂商驱动软件。', 'A single lightweight native backend feeds the desktop widget, Dynamic Island card & alerts, and Control Center without requiring vendor suites.')}</p></div>`;
  return settingsFrame({
    title: t('设备电量', 'Device battery'),
    description,
    tab,
    body,
    status: deviceBatteryStatus(state),
    error: state.deviceBatteryStatus === 'error',
    scope: 'deviceBattery',
  });
}

export function syncDeviceBatteryControls(root, state) {
  const disabled = state.deviceBatteryStatus === 'saving';
  const p = state.deviceBattery;
  root.querySelectorAll('[data-action="deviceBattery-toggle"]').forEach(button => {
    button.classList.toggle('checked', !!p.enabled);
    button.setAttribute('aria-checked', String(!!p.enabled));
    button.disabled = disabled;
  });
  const toggleMap = {
    'deviceBattery-brandColors': !!p.brandColors,
    'deviceBattery-includeSystemBattery': p.includeSystemBattery !== false,
    'deviceBattery-showSleeping': p.showSleeping !== false,
    'deviceBattery-showDisconnected': !!p.showDisconnected,
    'deviceBattery-pauseOnFullscreen': !!p.pauseOnFullscreen,
    'deviceBattery-pauseOnMaximized': !!p.pauseOnMaximized,
    'deviceBattery-autoDetectUnknown': !!p.autoDetectUnknown,
  };
  for (const [action, checked] of Object.entries(toggleMap)) {
    root.querySelectorAll(`[data-action="${action}"]`).forEach(button => {
      button.classList.toggle('checked', checked);
      button.setAttribute('aria-checked', String(checked));
      button.disabled = disabled;
    });
  }
  syncSettingsSelect(root, 'deviceBattery-material', p.material, materials(), disabled);
  syncSettingsSelect(root, 'deviceBattery-style', p.style || '1', styles(), disabled);
  syncSettingsSelect(root, 'deviceBattery-pollInterval', String(p.pollInterval ?? 60), pollIntervals(), disabled);
  const defaultW = defaultWidthForStyle(p.style || '1');
  syncWidgetSize(root, 'deviceBattery-size', p.width ?? defaultW, defaultW, disabled);
  const reset = root.querySelector('[data-action="deviceBattery-reset"]');
  if (reset) reset.disabled = disabled;
  const refresh = root.querySelector('[data-action="deviceBattery-refresh"]');
  if (refresh) refresh.disabled = disabled;

  const listHost = root.querySelector('[data-db-devices]');
  if (listHost && !listHost.contains(document.activeElement?.closest?.('[data-db-alias-key]'))) {
    const nextHtml = renderDevicesMarkup(p.devices || [], !!p.initialPollDone, disabled);
    if (listHost.dataset.snapshot !== nextHtml) {
      listHost.innerHTML = nextHtml;
      listHost.dataset.snapshot = nextHtml;
    }
  }

  const status = root.querySelector('[data-settings-scope="deviceBattery"] .status');
  if (status) {
    status.textContent = deviceBatteryStatus(state);
    status.hidden = !status.textContent;
    status.setAttribute('role', state.deviceBatteryStatus === 'error' ? 'alert' : 'status');
    status.classList.toggle('error', state.deviceBatteryStatus === 'error');
  }
}

export function mountDeviceBatteryControls(root, {send}) {
  const commitAlias = input => {
    const key = input.dataset.dbAliasKey;
    if (!key) return;
    const value = input.value.trim();
    send('rename', {key, alias: value});
  };
  const onClick = event => {
    const resetBtn = event.target.closest('[data-db-reset-name]');
    if (resetBtn && root.contains(resetBtn) && !resetBtn.disabled) {
      send('reset-name', {key: resetBtn.dataset.dbResetName});
      return;
    }
    const hideBtn = event.target.closest('[data-db-toggle-hide]');
    if (hideBtn && root.contains(hideBtn) && !hideBtn.disabled) {
      const hidden = hideBtn.dataset.dbHidden !== 'true';
      send('set-hidden', {key: hideBtn.dataset.dbToggleHide, hidden});
    }
  };
  const onChange = event => {
    const input = event.target.closest('[data-db-alias-key]');
    if (input && root.contains(input)) commitAlias(input);
  };
  const onKeydown = event => {
    const input = event.target.closest('[data-db-alias-key]');
    if (!input || !root.contains(input)) return;
    if (event.key === 'Enter') {
      event.preventDefault();
      input.blur();
    } else if (event.key === 'Escape') {
      input.value = input.dataset.dbOriginal || input.value;
      input.blur();
    }
  };
  root.addEventListener('click', onClick);
  root.addEventListener('change', onChange);
  root.addEventListener('keydown', onKeydown);
  return () => {
    root.removeEventListener('click', onClick);
    root.removeEventListener('change', onChange);
    root.removeEventListener('keydown', onKeydown);
  };
}
