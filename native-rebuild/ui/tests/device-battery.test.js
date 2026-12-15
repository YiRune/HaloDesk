import test from 'node:test';
import assert from 'node:assert/strict';
import {createBridge, validHostMessage} from '../bridge.js';
import {initialState, reduce} from '../state.js';
import {widgets} from '../catalog.js';
import {deviceBatteryPage} from '../device-battery.js';
import {setLanguage} from '../localization.js';

const snapshot = (fields = {}) => ({
  version: 1,
  type: 'deviceBattery-state',
  enabled: true,
  running: true,
  locked: false,
  style: '1',
  material: 'frosted-glass',
  materialStatus: 'native-ready',
  pollInterval: 60,
  includeSystemBattery: true,
  showSleeping: true,
  showDisconnected: false,
  brandColors: false,
  autoDetectUnknown: false,
  pauseOnFullscreen: false,
  pauseOnMaximized: false,
  width: 360,
  height: 220,
  initialPollDone: true,
  devices: [
    {
      key: 'logitech:gpw',
      name: 'PRO X SUPERLIGHT',
      originalName: 'PRO X SUPERLIGHT',
      via: '2.4 GHz receiver',
      kind: 'mouse',
      percent: 78,
      charging: false,
      full: false,
      asleep: false,
      connected: true,
      isSystemBattery: false,
      hidden: false,
      detail: '',
      levelText: '',
      brandColor: 0,
      subBatteries: [],
    },
  ],
  loadStatus: 'loaded',
  error: '',
  result: 'snapshot',
  saved: false,
  ...fields,
});

test('deviceBattery widget is registered in catalog and accepts validated bridge commands', () => {
  assert.ok(widgets.some(w => w.id === 'deviceBattery'));
  const sent = [];
  const bridge = createBridge({postMessage: m => sent.push(m)});
  for (const cmd of [
    ['enabled', true],
    ['style', '2'],
    ['material', 'liquid-glass'],
    ['pollInterval', 120],
    ['includeSystemBattery', false],
    ['showSleeping', false],
    ['showDisconnected', true],
    ['brandColors', true],
    ['autoDetectUnknown', true],
    ['pauseOnFullscreen', true],
    ['pauseOnMaximized', true],
    ['scale', 120],
    ['refresh'],
    ['reset'],
  ]) {
    assert.ok(bridge.send('deviceBattery', ...cmd), JSON.stringify(cmd));
  }
  for (const bad of [
    ['style', '4'],
    ['material', 'glass'],
    ['pollInterval', 45],
    ['includeSystemBattery', 1],
    ['scale', 10],
    ['unknown', true],
  ]) {
    assert.equal(bridge.send('deviceBattery', ...bad), false, JSON.stringify(bad));
  }
  assert.ok(bridge.deviceBattery('rename', {key: 'logitech:gpw', alias: 'GPW2'}));
  assert.ok(bridge.deviceBattery('reset-name', {key: 'logitech:gpw'}));
  assert.ok(bridge.deviceBattery('set-hidden', {key: 'logitech:gpw', hidden: true}));
  assert.equal(bridge.deviceBattery('unknown', {}), false);
  assert.equal(sent.length, 17);
});

test('deviceBattery state validates host snapshots and renders device list in Chinese and English', () => {
  assert.ok(validHostMessage(snapshot()));
  assert.equal(validHostMessage(snapshot({style: '9'})), false);
  assert.equal(validHostMessage(snapshot({pollInterval: 15})), false);
  assert.equal(validHostMessage(snapshot({devices: 'bad'})), false);

  let state = reduce(initialState(), {type: 'request', scope: 'deviceBattery', key: 'style', value: '2'});
  assert.equal(state.deviceBatteryStatus, 'saving');
  state = reduce(state, {type: 'host', message: snapshot({style: '2', result: 'applied', saved: true})});
  assert.equal(state.deviceBatteryStatus, 'saved');
  assert.equal(state.deviceBattery.style, '2');
  assert.equal(state.deviceBattery.devices.length, 1);

  try {
    setLanguage('zh-CN');
    const zh = deviceBatteryPage(state, 'settings');
    assert.ok(zh.includes('设备电量'));
    assert.ok(zh.includes('PRO X SUPERLIGHT'));
    assert.ok(zh.includes('78%'));
    assert.ok(zh.includes('data-db-toggle-hide="logitech:gpw"'));
    setLanguage('en');
    const en = deviceBatteryPage(state, 'settings');
    assert.ok(en.includes('Device battery'));
    assert.ok(en.includes('Refresh now'));
  } finally {
    setLanguage('zh-CN');
  }
});
