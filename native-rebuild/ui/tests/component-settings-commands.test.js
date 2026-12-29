import {reduceIslandState} from '../island-state.js';
import test from 'node:test';
import assert from 'node:assert/strict';
import {createComponentSettingsCommands} from '../component-settings-commands.js';
import {initialState} from '../state.js';
import {createBridge} from '../bridge.js';
import {setLanguage} from '../localization.js';

test('island size slider previews input locally and commits only changed valid percentages',()=>{
  const {controller,commands}=fixture();
  const output={},attributes={},style={};
  const slider={...target('island-size-percent',105,'island-size-percent'),
    setAttribute:(key,value)=>{attributes[key]=value;},getAttribute:key=>attributes[key],
    closest:()=>({querySelector:()=>output}),style:{setProperty:(key,value)=>{style[key]=value;}}};
  assert.ok(controller.input(slider));
  assert.equal(output.textContent,'105%');
  assert.equal(attributes['aria-valuetext'],'105%');
  assert.equal(style['--range-progress'],'40%');
  assert.deepEqual(commands,[]);
  assert.ok(controller.change(slider));
  assert.equal(slider.dataset.submitted,'105');
  for(const value of [120,74,151,99.5,NaN]){
    slider.valueAsNumber=value;
    controller.change(slider);
  }
  slider.valueAsNumber=110;slider.disabled=true;controller.change(slider);
  assert.deepEqual(commands,[['dynamicIsland','sizePercent',105]]);
  assert.equal(output.textContent,'120%');
});

test('glow preferences dispatch only changed valid styles and support legacy snapshots',()=>{
  const {state,controller,commands}=fixture();
  assert.equal(state.dynamicIsland.glowStyle,'aurora');
  const snapshot=glow=>reduceIslandState(state,{type:'host',message:{type:'dynamicIsland-state',...glow}}).dynamicIsland.glowStyle;
  assert.equal(snapshot({}),'aurora');
  assert.equal(snapshot({glowStyle:'unknown'}),'aurora');
  state.dynamicIslandStatus='idle';
  for(const value of ['subtle','none','aurora']){
    assert.equal(snapshot({glowStyle:value}),value);
    controller.islandPreference({islandPreference:'glowStyle',value});
    state.dynamicIsland.glowStyle=value;
  }
  for(const value of ['aurora','unknown','',null])controller.islandPreference({islandPreference:'glowStyle',value});
  assert.deepEqual(commands,['subtle','none','aurora'].map(value=>['island','glowStyle',value]));
});

function fixture() {
  const state=initialState(),commands=[],direct=[],notices=[];
  return {state,commands,direct,notices,controller:createComponentSettingsCommands({getState:()=>state,
    request:(...args)=>commands.push(args),send:(...args)=>direct.push(args),showNotice:text=>notices.push(text)})};
}
function target(id,value,kind='') {
  return {id,value:String(value),valueAsNumber:Number(value),dataset:{},
    matches:selector=>kind&&selector.includes(`[data-${kind}]`)};
}

test('component selections keep exact command keys and numeric conversions',()=>{
  const f=fixture();
  const strings={
    'clock-style':['clock','style'],'calendar-theme':['calendar','theme'],'calendar-material':['calendar','material'],
    'performance-material':['performance','material'],'spectrum-style':['spectrum','style'],
    'todayTodo-material':['todayTodo','material'],'almanac-material':['almanac','material'],
    'weather-material':['weather','material'],
    'organizer-material':['organizer','material'],
    'taskbar-hide-behavior':['taskbar','hideBehavior'],
    'dock-material':['dock','material'],'dynamicIsland-size':['dynamicIsland','size'],'dynamicIsland-material':['dynamicIsland','material'],
  };
  for(const [id,prefix] of Object.entries(strings)) {
    assert.equal(f.controller.select(id,'selected'),true);
    assert.deepEqual(f.commands.at(-1),[...prefix,'selected']);
  }
  for(const [id,key] of Object.entries({'dock-icon-scale':'iconScale','dock-position':'position',
    'dock-bottom-offset':'bottomOffset','dock-icon-spacing':'iconSpacing'})) {
    f.controller.select(id,'42');assert.deepEqual(f.commands.at(-1),['dock',key,42]);
  }
  for(const [value,expected] of [['desktop',false],['above',true]]) {
    f.controller.select('dynamicIsland-layer',value);assert.deepEqual(f.commands.at(-1),['dynamicIsland','topmost',expected]);
  }
  const before=f.commands.length;
  assert.equal(f.controller.select('dynamicIsland-layer','unknown'),true);
  assert.equal(f.controller.select('wallpaper-kind','image'),false);
  assert.equal(f.commands.length,before);
  assert.equal(f.controller.select('weather-city','shanghai'),true);
  assert.deepEqual(f.commands.at(-1),['weather','city','shanghai']);
});

test('retired radial, minimize and Dock genie controls cannot issue commands or read missing state',()=>{
  const f=fixture();
  assert.equal(f.controller.select('radial-material','none'),false);
  assert.equal(f.controller.action('radial-toggle'),false);
  assert.equal(f.controller.action('radial-reset'),false);
  assert.equal(f.controller.select('minimize-engine','classic'),false);
  for(const action of ['minimize-toggle','minimize-reset','minimize-restore','minimize-launch','minimize-multiMonitor','minimize-unhideTaskbar',
    'dock-animation','dock-animateRestore','dock-animateLaunch','dock-animateClose']) {
    assert.equal(f.controller.action(action),false,action);
  }
  assert.equal(f.controller.change(target('minimize-durationMs',400)),false);
  assert.equal(f.controller.change(target('minimize-unhideDurationMs',400)),false);
  assert.deepEqual(f.commands,[]);
});

test('component buttons toggle the current confirmed property and preserve special command names',()=>{
  const f=fixture();
  for(const scope of ['clock','calendar','performance','spectrum','todayTodo','almanac','weather',
    'organizer','icons','taskbar','dock']) {
    for(const enabled of [false,true]) {
      f.state[scope].enabled=enabled;
      assert.equal(f.controller.action(scope==='clock'?'toggle':`${scope}-toggle`),true);
      assert.deepEqual(f.commands.at(-1),[scope,'enabled',!enabled]);
    }
    assert.equal(f.controller.action(scope==='clock'?'reset':`${scope}-reset`),true);
    assert.deepEqual(f.commands.at(-1),[scope,'reset']);
  }
  for(const [scope,action,key,property] of [
    ['dock','reflection','reflection','reflection'],['dock','show-running','showRunning','showRunning'],
    ['dock','system-tray','systemTray','systemTray'],
    ['dock','show-notification-area','showNotificationArea','showNotificationArea'],
    ['dock','show-status-network','showStatusNetwork','showStatusNetwork'],
    ['dock','show-status-volume','showStatusVolume','showStatusVolume'],
    ['dock','show-status-battery','showStatusBattery','showStatusBattery'],
    ['dock','show-ime-indicator','showImeIndicator','showImeIndicator'],
    ['dock','show-clock','showClock','showClock'],
    ['icons','autoHide','autoHide','enableAutoHide'],['icons','restoreOnInput','restoreOnInput','showIconsOnAnyInput'],
    ['taskbar','transparent','transparent','transparentTaskbar'],['taskbar','autoHide','autoHide','autoHideTaskbar'],
  ]) for(const value of [true,false]) {
    f.state[scope][property]=value;f.controller.action(`${scope}-${action}`);
    assert.deepEqual(f.commands.at(-1),[scope,key,!value]);
  }
  for(const value of [true,false]) {
    f.state.dock.nativeSystemPanel=value;
    assert.equal(f.controller.action('nativeSystemPanel'),true);
    assert.deepEqual(f.commands.at(-1),['dock','nativeSystemPanel',!value]);
    f.state.dock.embedTrayInControlCenter=value;
    assert.equal(f.controller.action('embedTrayInControlCenter'),true);
    assert.deepEqual(f.commands.at(-1),['dock','embedTrayInControlCenter',!value]);
    f.state.dock.nativeSystemTray=!value;
    assert.equal(f.controller.action('nativeSystemTray'),true);
    assert.deepEqual(f.commands.at(-1),['dock','nativeSystemTray',value]);
  }
  for(const key of ['panelColor','textColor','highlightColor']) {
    f.controller.action(`calendar-${key}`);assert.deepEqual(f.commands.at(-1),['calendar',key]);
  }
  for(const value of [true,false]) {
    f.state.organizer.showNames=!value;
    f.controller.action('organizer-show-names');
    assert.deepEqual(f.commands.at(-1),['organizer','showNames',value]);
  }
  assert.equal(f.controller.action('weather-location-settings'),true);
  assert.deepEqual(f.direct.at(-1),['weather','location-settings']);
  assert.equal(f.controller.action('weather-location-retry'),true);
  assert.deepEqual(f.direct.at(-1),['weather','refresh']);
  for(const key of ['toggle','lock','hideFullscreen','topmost','hover','autoHide','autoPopupEnabled','capsLockHudEnabled']) {
    const property=key==='toggle'?'enabled':key==='lock'?'locked':key;
    f.controller.action(`dynamicIsland-${key}`);assert.deepEqual(f.commands.at(-1),['dynamicIsland',property,!f.state.dynamicIsland[property]]);
  }
  for(const key of ['reset','resetAppearance','expand','collapse','focus','stopFocus']) {
    f.controller.action(`dynamicIsland-${key}`);assert.deepEqual(f.commands.at(-1),['dynamicIsland',key]);
  }
  for(const action of [undefined,'music-toggle','notes-toggle','back','clear','wallpaper-apply'])assert.equal(f.controller.action(action),false);
});

test('number submissions honor bounds and restore invalid values',()=>{
  const f=fixture();setLanguage('en');
  try {
    for(const [id,scope,key,min,max,property] of [
      ['icons-delay','icons','delay',3,60,'autoHideDelay'],
    ]) {
      for(const value of [min,max]){assert.equal(f.controller.change(target(id,value)),true);assert.deepEqual(f.commands.at(-1),[scope,key,value]);}
      for(const value of [min-1,max+1,min+.5,NaN,Infinity]) {
        const before=f.commands.length,input=target(id,value);
        f.controller.change(input);assert.equal(f.commands.length,before);
        assert.equal(input.value,String(f.state[scope][property]));assert.match(f.notices.at(-1),/must be an integer between/);
      }
    }
  } finally {setLanguage('zh-CN');}
});

test('range preview changes only local display; submissions keep domain ownership and bridge validation',()=>{
  const f=fixture(),output={textContent:''},attributes={},styles={};
  const range={...target('organizer-icon-scale',125,'organizer-range'),min:'50',max:'200',dataset:{rangeUnit:'%'},
    closest:selector=>selector==='[data-setting-range]'?{querySelector:()=>output}:range,
    setAttribute:(name,value)=>attributes[name]=value,style:{setProperty:(name,value)=>styles[name]=value}};
  assert.equal(f.controller.input(range),true);assert.equal(output.textContent,'125%');
  assert.equal(attributes['aria-valuetext'],'125%');assert.equal(styles['--range-progress'],'50%');assert.deepEqual(f.commands,[]);
  for(const value of [49,50,200,201,125.5]) {
    const before=f.commands.length;range.valueAsNumber=value;f.controller.change(range);
    assert.equal(f.commands.length-before,[50,200].includes(value)?1:0);
  }
  const sent=[],bridge=createBridge({postMessage:command=>sent.push(command)});
  const controller=createComponentSettingsCommands({getState:()=>f.state,request:(...args)=>bridge.send(...args),send:()=>{},showNotice:()=>{}});
  controller.change(target('dock-icon-scale',100,'dock-range'));
  assert.equal(sent.at(-1),'v1|dock|iconScale|100');
  const count=sent.length;
  controller.change(target('dock-icon-scale',10000,'dock-range'));
  controller.select('dock-icon-scale','invalid');
  assert.equal(sent.length,count,'bridge still rejects invalid or out-of-range native payloads');
  const spacing={...target('organizer-icon-spacing',12,'organizer-range'),dataset:{numericKey:'iconSpacing'}};
  for(const value of [0,12,24]){
    spacing.valueAsNumber=value;controller.change(spacing);
    assert.deepEqual(sent.at(-1),`v1|organizer|iconSpacing|${value}`);
  }
  for(const value of [-1,25,12.5]){
    const before=sent.length;spacing.valueAsNumber=value;controller.change(spacing);
    assert.equal(sent.length,before);
  }
  assert.equal(controller.change(target('wallpaper-kind','image')),false);
});
