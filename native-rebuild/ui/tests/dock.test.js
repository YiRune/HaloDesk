import test from 'node:test';
import assert from 'node:assert/strict';
import {validHostMessage,createBridge} from '../bridge.js';
import {initialState,reduce} from '../state.js';
import {modules,localizedItem} from '../catalog.js';
import {catalog,card,home,search} from '../pages.js';
import {setLanguage} from '../localization.js';
import {dockPage,dockStatus,validDockState,validDockSummonShortcut,dockSummonShortcutFromEvent,dockSummonShortcutDefault} from '../dock.js';

const snapshot=(fields={})=>({version:1,type:'dock-state',enabled:false,running:false,material:'liquid-glass',reflection:false,systemTray:false,
  summonEnabled:false,summonShortcutCode:0,summonHotkeyRegistered:false,iconScale:100,
  position:50,bottomOffset:0,iconSpacing:10,
  pinned:0,added:0,materialStatus:'inactive',loadStatus:'fresh',error:'',result:'snapshot',saved:false,...fields});

test('Dock native icon cache fields must not prevent close acknowledgements reaching the settings page',()=>{
  const message=snapshot({missingIcons:0,iconCachePaths:12,loadStatus:'loaded',result:'applied',saved:true});
  assert.equal(validDockState(message),true);assert.equal(validHostMessage(message),true);
  const pending=reduce(initialState(),{type:'request',scope:'dock',key:'enabled',value:false});
  const settled=reduce(pending,{type:'host',message});
  assert.notEqual(settled.dockStatus,'saving');assert.equal(settled.dock.enabled,false);
  for(const fields of [{missingIcons:-1},{missingIcons:'0'},{iconCachePaths:257},{iconCachePaths:1.5}])
    assert.equal(validDockState({...message,...fields}),false);
});

test('Dock state with launchpad window fields still reaches the settings page',()=>{
  // The native session reports these; rejecting them left the Dock toggle grey and unusable.
  const message=snapshot({enabled:true,running:true,launchpadScale:100,launchpadIconScale:100,launchpadMaximized:true,launchpadRemoved:3,loadStatus:'loaded',result:'applied',saved:true});
  assert.equal(validDockState(message),true);assert.equal(validHostMessage(message),true);
  const settled=reduce(initialState(),{type:'host',message});
  assert.equal(settled.dock.enabled,true);
  for(const fields of [{launchpadMaximized:'true'},{launchpadRemoved:-1},{launchpadRemoved:1.5}])
    assert.equal(validDockState({...message,...fields}),false);
});

test('Dock keeps its toggle and the removed menu bar has no entry',()=>{
  const index=modules.findIndex(item=>item.id==='dock');
  assert.ok(index>=0,'dock entry exists');
  assert.equal(modules[index+1].id,'dynamicIsland');
  assert.equal(modules[index].title,'Dock栏美化');assert.equal(modules[index].toggle,true);
  const state={...initialState(),dock:{...initialState().dock,enabled:true},dockStatus:'idle'};
  assert.match(card(modules[index],state),/aria-checked="true"[^>]*data-action="dock-toggle"/);
  assert.equal(modules.some(item=>item.id==='menuBar'),false);
  assert.match(catalog(state,false),/data-open="dock"/);
  for(const language of ['zh-CN','en']) {
    setLanguage(language);
    for(const html of [home(state),catalog(state,false),search({...state,query:''}),search({...state,query:'菜单栏'})])
      assert.doesNotMatch(html,/data-open="menuBar"|data-action="menuBar-toggle"/);
  }
  try {setLanguage('en');assert.equal(localizedItem(modules[index]).title,'Dock');}
  finally {setLanguage('zh-CN');}
});

test('removed menu bar cannot be opened by local or native navigation',()=>{
  const state=initialState();
  assert.equal(reduce(state,{type:'navigate',view:'menuBar'}),state);
  assert.equal(validHostMessage({version:1,type:'navigate',page:'menuBar'}),false);
});

test('dock-state messages are validated strictly',()=>{
  assert.ok(validDockState(snapshot()));
  assert.ok(validHostMessage(snapshot({enabled:true,running:true,pinned:3,added:2})));
  assert.ok(!validDockState(snapshot({material:'glass'})));
  assert.ok(!validDockState(snapshot({pinned:-1})));
  assert.ok(!validDockState(snapshot({error:'other'})));
  const popup=snapshot({enabled:true,running:true,error:'collection-popup',loadStatus:'loaded'});
  assert.ok(validHostMessage(popup),'a failed group popup must not hide the Dock state');
  const shown=reduce(initialState(),{type:'host',message:popup});
  assert.equal(shown.dock.enabled,true);assert.match(dockStatus(shown),/收纳组/);
  assert.ok(!validDockState({...snapshot(),extra:true}));
  assert.ok(!validDockState(snapshot({saved:true,result:'snapshot'})));
  assert.ok(validDockState(snapshot({saved:true,result:'applied',loadStatus:'loaded'})));
});

test('Dock pairs screen labels with models from the host and clears stale names',()=>{
  const fields={screen:2,screenCount:2};
  const message=snapshot({...fields,screenNames:['Dell','BenQ <PD> & "2"']});
  assert.ok(validHostMessage(message));
  const state=reduce(initialState(),{type:'host',message});
  const markup=dockPage(state,'settings');
  assert.match(markup,/data-dock-screen="1"[^>]*title="屏幕 1 · Dell"/);
  assert.match(markup,/data-settings-screen-name>屏幕 2 · BenQ &lt;PD&gt; &amp; &quot;2&quot;<\/p>/);
  assert.doesNotMatch(markup,/<PD>/);
  for(const screenNames of [['Dell'],[42,'BenQ'],['Dell','x'.repeat(129)],null])
    assert.equal(validHostMessage(snapshot({...fields,screenNames})),false);
  const old=reduce(state,{type:'host',message:snapshot(fields)});
  assert.doesNotMatch(dockPage(old,'settings'),/Dell|BenQ/);
});

test('dock state reducer tracks saving, results and errors',()=>{
  let state=reduce(initialState(),{type:'request',scope:'dock',key:'enabled',value:true});
  assert.equal(state.dockStatus,'saving');
  state=reduce(state,{type:'host',message:snapshot({enabled:true,running:true,pinned:2,result:'applied',saved:true,loadStatus:'loaded'})});
  assert.equal(state.dockStatus,'saved');assert.deepEqual(state.dock,{screen:1,screenCount:1,enabled:true,running:true,material:'liquid-glass',reflection:false,reflectionRatio:50,reflectionTransparency:50,showRunning:true,runningPreview:false,showStartMenu:true,startMenuAction:'smooth',bounce:1,launchpadEnabled:true,categoriesEnabled:false,categories:[],edge:'bottom',systemTray:false,showNotificationArea:true,nativeSystemPanel:false,nativeSystemTray:false,embedTrayInControlCenter:true,minimizeToDock:true,showStatusCapsule:true,showStatusUsage:true,showStatusNetwork:true,showStatusVolume:true,showStatusBattery:true,showStatusBatteryPercent:true,showImeIndicator:true,showImeBadge:true,showTrayBadge:true,showClock:true,showStatusDate:true,showClockBadge:true,topmost:false,summonEnabled:false,summonMode:'shortcut',summonShortcutCode:0,summonHotkeyRegistered:false,iconScale:100,position:50,positionMode:'center',positionOffset:0,bottomOffset:0,iconSpacing:10,launchpadScale:100,launchpadIconScale:100,launchpadTheme:'dark',pinned:2,added:0});
  state=reduce(state,{type:'host',message:snapshot({error:'limit'})});
  assert.equal(state.dockStatus,'error');assert.match(dockStatus(state),/上限/);
  assert.equal(reduce(initialState(),{type:'unavailable',scope:'all'}).dockStatus,'unavailable');
});

test('Dock running-area state defaults on for old snapshots and accepts only explicit booleans',()=>{
  assert.equal(initialState().dock.showRunning,true);
  assert.equal(validHostMessage(snapshot()),true,'an older host may omit the new field');
  assert.equal(reduce(initialState(),{type:'host',message:snapshot()}).dock.showRunning,true);
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const showRunning of [true,false]){
    assert.equal(validDockState(snapshot({showRunning})),true);
    assert.equal(validHostMessage(snapshot({showRunning})),true);
    assert.equal(reduce(initialState(),{type:'host',message:snapshot({showRunning})}).dock.showRunning,showRunning);
    assert.equal(bridge.send('dock','showRunning',showRunning),true);
  }
  for(const value of [undefined,null,'true','false',0,1,{},[]]){
    assert.equal(validDockState(snapshot({showRunning:value})),false,'a present field must be boolean');
    assert.equal(validHostMessage(snapshot({showRunning:value})),false);
    assert.equal(bridge.send('dock','showRunning',value),false);
  }
  assert.equal(bridge.send('dock','showRunning'),false);
  assert.equal(bridge.send('dock','showRunning',false,'extra'),false);
  assert.deepEqual(sent,['v1|dock|showRunning|true','v1|dock|showRunning|false']);
});

test('Dock system tray uses independent confirmed settings and a boolean wire command',()=>{
  const oldHost=reduce(initialState(),{type:'host',message:snapshot()});
  assert.equal(oldHost.dock.showNotificationArea,true);
  const pending=reduce(oldHost,{type:'request',scope:'dock',key:'showNotificationArea',value:false});
  assert.equal(pending.dock.showNotificationArea,true);
  const result=snapshot({systemTray:true,showNotificationArea:false,result:'applied',saved:true,loadStatus:'loaded'});
  assert.equal(validHostMessage(result),true);
  assert.equal(validHostMessage(snapshot({showNotificationArea:'false'})),false);
  const state=reduce(pending,{type:'host',message:result});
  assert.equal(state.dockStatus,'saved');
  assert.equal(state.dock.showNotificationArea,false);
  assert.equal(state.dock.systemTray,true);
  try {
    for(const [language,label] of [['zh-CN','后台应用'],['en','Background apps']]){
      setLanguage(language);
      const markup=dockPage(state,'settings');
      const switchFor=action=>markup.match(new RegExp(`<button[^>]*data-action="${action}"[^>]*>`))?.[0]||'';
      assert.match(switchFor('dock-show-notification-area'),new RegExp(`aria-label="${label}"`));
      assert.match(switchFor('dock-show-notification-area'),/aria-checked="false"/);
      assert.match(switchFor('dock-system-tray'),/aria-checked="true"/);
    }
  } finally {setLanguage('zh-CN');}
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  assert.equal(bridge.send('dock','showNotificationArea',true),true);
  assert.equal(bridge.send('dock','showNotificationArea',false),true);
  assert.equal(bridge.send('dock','showNotificationArea','false'),false);
  assert.deepEqual(sent,['v1|dock|showNotificationArea|true','v1|dock|showNotificationArea|false']);
});

test('Dock nativeSystemPanel defaults off, validates booleans, and renders bilingual copy',()=>{
  assert.equal(initialState().dock.nativeSystemPanel,false);
  const oldHost=reduce(initialState(),{type:'host',message:snapshot()});
  assert.equal(oldHost.dock.nativeSystemPanel,false);
  const pending=reduce(oldHost,{type:'request',scope:'dock',key:'nativeSystemPanel',value:true});
  assert.equal(pending.dock.nativeSystemPanel,false);
  const result=snapshot({nativeSystemPanel:true,result:'applied',saved:true,loadStatus:'loaded'});
  assert.equal(validDockState(result),true);
  assert.equal(validHostMessage(result),true);
  assert.equal(validHostMessage(snapshot({nativeSystemPanel:'true'})),false);
  const state=reduce(pending,{type:'host',message:result});
  assert.equal(state.dockStatus,'saved');
  assert.equal(state.dock.nativeSystemPanel,true);
  try {
    for(const [language,label,desc] of [
      ['zh-CN','使用 Windows 原生控制中心',/使用 Windows 原生系统托盘.*Win\+A/],
      ['en','Use Windows Quick Settings',/Use Windows system tray.*Win\+A/],
    ]){
      setLanguage(language);
      const markup=dockPage(state,'settings');
      const switchMarkup=markup.match(/<button[^>]*data-action="nativeSystemPanel"[^>]*>/)?.[0]||'';
      assert.match(switchMarkup,new RegExp(`aria-label="${label}"`));
      assert.match(switchMarkup,/aria-checked="true"/);
      assert.match(markup,desc);
    }
  } finally {setLanguage('zh-CN');}
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  assert.equal(bridge.send('dock','nativeSystemPanel',true),true);
  assert.equal(bridge.send('dock','nativeSystemPanel',false),true);
  assert.equal(bridge.send('dock','nativeSystemPanel','true'),false);
  assert.deepEqual(sent,['v1|dock|nativeSystemPanel|true','v1|dock|nativeSystemPanel|false']);
});

test('tray and control center support all four provider combinations and old hosts',()=>{
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const panel of [false,true]){
    const legacy=reduce(initialState(),{type:'host',message:snapshot({nativeSystemPanel:panel})});
    assert.equal(legacy.dock.nativeSystemTray,panel);
    for(const tray of [false,true]){
      const message=snapshot({nativeSystemTray:tray,nativeSystemPanel:panel});
      assert.equal(validHostMessage(message),true);
      const state=reduce(initialState(),{type:'host',message});
      const markup=dockPage(state,'settings');
      for(const [action,expected] of [['nativeSystemTray',tray],['nativeSystemPanel',panel]]){
        assert.equal(state.dock[action],expected);
        const button=markup.match(new RegExp('<button[^>]*data-action="'+action+'"[^>]*>'))?.[0]||'';
        assert.ok(button.includes('aria-checked="'+expected+'"'));
      }
    }
  }
  assert.equal(validHostMessage(snapshot({nativeSystemTray:'true'})),false);
  assert.equal(bridge.send('dock','nativeSystemTray',true),true);
  assert.equal(bridge.send('dock','nativeSystemTray',false),true);
  assert.equal(bridge.send('dock','nativeSystemTray',1),false);
  assert.deepEqual(sent,['v1|dock|nativeSystemTray|true','v1|dock|nativeSystemTray|false']);
});

test('Dock IME indicator, clock and start button action validate and render in both languages',()=>{
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  assert.equal(bridge.send('dock','showImeIndicator',false),true);
  assert.equal(bridge.send('dock','showClock',false),true);
  assert.equal(bridge.send('dock','showStatusNetwork',false),true);
  assert.equal(bridge.send('dock','showStatusVolume',false),true);
  assert.equal(bridge.send('dock','showStatusBattery',false),true);
  assert.equal(initialState().dock.startMenuAction,'smooth');
  assert.equal(reduce(initialState(),{type:'host',message:snapshot()}).dock.startMenuAction,'smooth');
  assert.equal(bridge.send('dock','startMenuAction','smooth'),true);
  assert.equal(bridge.send('dock','startMenuAction','windows'),true);
  assert.equal(bridge.send('dock','startMenuAction','launchpad'),true);
  assert.equal(bridge.send('dock','startMenuAction','invalid'),false);
  assert.equal(bridge.send('dock','showImeIndicator','false'),false);
  assert.equal(bridge.send('dock','showStatusVolume','false'),false);
  assert.deepEqual(sent,['v1|dock|showImeIndicator|false','v1|dock|showClock|false','v1|dock|showStatusNetwork|false','v1|dock|showStatusVolume|false','v1|dock|showStatusBattery|false','v1|dock|startMenuAction|smooth','v1|dock|startMenuAction|windows','v1|dock|startMenuAction|launchpad']);
  const message=snapshot({showImeIndicator:false,showClock:true,showStatusNetwork:false,showStatusVolume:true,showStatusBattery:false,startMenuAction:'smooth',result:'applied',saved:true,loadStatus:'loaded'});
  assert.equal(validHostMessage(message),true);
  assert.equal(validDockState(snapshot({startMenuAction:'other'})),false);
  assert.equal(validDockState(snapshot({showImeIndicator:1})),false);
  assert.equal(validDockState(snapshot({showClock:'yes'})),false);
  assert.equal(validDockState(snapshot({showStatusNetwork:'no'})),false);
  assert.equal(validDockState(snapshot({showStatusVolume:0})),false);
  assert.equal(validDockState(snapshot({showStatusBattery:null})),false);
  const state=reduce(initialState(),{type:'host',message});
  const hiddenStartState={...state,dock:{...state.dock,showStartMenu:false}};
  try {
    for(const [language,note] of [
      ['zh-CN',/单按 Win 也打开新版开始菜单.*组合键不变/],
      ['en',/Smooth also opens when you press Win alone.*Shortcuts stay the same/],
    ]){
      setLanguage(language);
      const html=dockPage(state,'settings');
      assert.match(html,/data-action="dock-show-ime-indicator"/);
      assert.match(html,/data-action="dock-show-clock"/);
      assert.match(html,/data-action="dock-show-status-network"/);
      assert.match(html,/data-action="dock-show-status-volume"/);
      assert.match(html,/data-action="dock-show-status-battery"/);
      assert.match(html,/data-dock-start-action="smooth" aria-pressed="true"/);
      assert.match(html,/data-dock-start-action="windows" aria-pressed="false"/);
      assert.match(html,/data-dock-start-action="launchpad" aria-pressed="false"/);
      assert.match(html,note);
      const hiddenHtml=dockPage(hiddenStartState,'settings');
      const row=hiddenHtml.match(/<div[^>]*data-dock-start-action-row[^>]*>/)?.[0]||'';
      assert.ok(row && !/\shidden\b/.test(row));
      for(const mode of ['smooth','windows','launchpad']){
        const btn=hiddenHtml.match(new RegExp(`<button[^>]*data-dock-start-action="${mode}"[^>]*>`))?.[0]||'';
        assert.ok(btn && !/\sdisabled\b/.test(btn));
      }
    }
  } finally {setLanguage('zh-CN');}
});

test('Dock animation bounce defaults to gentle (1), validates 0-2, sends numeric commands and renders in both languages',()=>{
  assert.equal(initialState().dock.bounce,1);
  assert.equal(validHostMessage(snapshot()),true,'older host may omit bounce');
  assert.equal(reduce(initialState(),{type:'host',message:snapshot()}).dock.bounce,1);
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const bounce of [0,1,2]){
    assert.equal(validDockState(snapshot({bounce})),true);
    assert.equal(validHostMessage(snapshot({bounce})),true);
    assert.equal(reduce(initialState(),{type:'host',message:snapshot({bounce})}).dock.bounce,bounce);
    assert.equal(bridge.send('dock','bounce',bounce),true);
  }
  for(const value of [-1,3,1.5,'1',true,null,undefined,{},[]]){
    assert.equal(validDockState(snapshot({bounce:value})),false,String(value));
    assert.equal(validHostMessage(snapshot({bounce:value})),false,String(value));
    assert.equal(bridge.send('dock','bounce',value),false,String(value));
  }
  assert.equal(bridge.send('dock','bounce'),false);
  assert.equal(bridge.send('dock','bounce',1,'extra'),false);
  assert.deepEqual(sent,['v1|dock|bounce|0','v1|dock|bounce|1','v1|dock|bounce|2']);
  let state=reduce(initialState(),{type:'host',message:snapshot({bounce:1})});
  state=reduce(state,{type:'request',scope:'dock',key:'bounce',value:0});
  assert.equal(state.dockStatus,'saving');assert.equal(state.dock.bounce,1);
  state=reduce(state,{type:'host',message:snapshot({bounce:1})});
  assert.equal(state.dockStatus,'saving');assert.equal(state.dock.bounce,1,'snapshot does not finalize bounce save');
  state=reduce(state,{type:'host',message:snapshot({bounce:0,result:'applied',saved:true,loadStatus:'loaded'})});
  assert.equal(state.dockStatus,'saved');assert.equal(state.dock.bounce,0);
  try {
    for(const [language,labels,note] of [
      ['zh-CN',['无','小','大'],/开始.*启动台.*收纳.*控制中心.*Smooth/],
      ['en',['None','Low','High'],/Start.*Launchpad.*groups.*Control Center.*Smooth/],
    ]){
      setLanguage(language);
      const html=dockPage(state,'settings');
      assert.match(html,/data-dock-bounce-row/);
      assert.match(html,note);
      for(const [value,label] of labels.entries()){
        const btn=html.match(new RegExp(`<button[^>]*data-dock-bounce="${value}"[^>]*>${label}</button>`))?.[0]||'';
        assert.match(btn,new RegExp(`aria-pressed="${value===0}"`));
      }
      assert.match(dockPage({...state,dockStatus:'saving'},'settings'),/<button[^>]*data-dock-bounce="0"[^>]*disabled/);
      assert.doesNotMatch(dockPage(state,'details'),/data-dock-bounce=/);
    }
  } finally {setLanguage('zh-CN');}
});

test('Dock running-area changes wait for acknowledgement, preserve failures and reset on confirmation',()=>{
  let state=reduce(initialState(),{type:'host',message:snapshot({showRunning:true,reflection:true,systemTray:true})});
  state=reduce(state,{type:'request',scope:'dock',key:'showRunning',value:false});
  assert.equal(state.dockStatus,'saving');assert.equal(state.dock.showRunning,true);
  state=reduce(state,{type:'host',message:snapshot({showRunning:true,reflection:true,systemTray:true})});
  assert.equal(state.dockStatus,'saving');assert.equal(state.dock.showRunning,true,'a snapshot is not a save acknowledgement');
  const saved=snapshot({showRunning:false,reflection:true,systemTray:true,result:'applied',saved:true,loadStatus:'loaded'});
  state=reduce(state,{type:'host',message:saved});
  assert.equal(state.dockStatus,'saved');assert.equal(state.dock.showRunning,false);
  assert.equal(state.dock.reflection,true);assert.equal(state.dock.systemTray,true);
  const reopened=reduce(initialState(),{type:'host',message:{...saved,result:'snapshot',saved:false}});
  assert.equal(reopened.dock.showRunning,false,'the persisted host value wins after reopening');
  state=reduce(reopened,{type:'request',scope:'dock',key:'showRunning',value:true});
  state=reduce(state,{type:'host',message:{...saved,saved:false,error:'save'}});
  assert.equal(state.dockStatus,'error');assert.equal(state.dock.showRunning,false);
  state=reduce(state,{type:'request',scope:'dock',key:'reset'});
  assert.equal(state.dock.showRunning,false,'reset also waits for the host');
  state=reduce(state,{type:'host',message:snapshot({showRunning:true,result:'applied',saved:true,loadStatus:'loaded'})});
  assert.equal(state.dock.showRunning,true);assert.equal(state.dockStatus,'saved');
});

test('Dock running-area switch is localized and follows busy state',()=>{
  const state={...initialState(),dockStatus:'idle'};
  try {
    for(const language of ['zh-CN','en']){
      setLanguage(language);
      const html=dockPage(state,'settings');
      const material=html.indexOf('id="dock-material"'),running=html.indexOf('data-action="dock-show-running"'),reset=html.indexOf('data-action="dock-reset"');
      assert.ok(running>=0&&running<material&&material<reset);
      const control=html.match(/<button[^>]*data-action="dock-show-running"[^>]*>/)?.[0]||'';
      assert.match(control,/aria-checked="true"/);
      assert.match(control,language==='en'?/aria-label="Running apps"/:/aria-label="运行区"/);
      assert.doesNotMatch(html,/Show running apps in the Dock|在 Dock 中显示正在运行的应用|class="setting-help"/);
      for(const dockStatus of ['loading','saving'])
        assert.match(dockPage({...state,dockStatus},'settings'),/<button[^>]*data-action="dock-show-running"[^>]*disabled/);
      assert.match(dockPage({...state,dock:{...state.dock,showRunning:false}},'settings'),/<button[^>]*aria-checked="false"[^>]*data-action="dock-show-running"/);
      assert.doesNotMatch(dockPage(state,'details'),/data-action="dock-show-running"/);
    }
  } finally {setLanguage('zh-CN');}
});

test('Dock settings place control center after running apps and omit launchpad counts',()=>{
  const state={...initialState(),dock:{...initialState().dock,enabled:true,running:true,material:'frosted-glass',pinned:4,added:1},dockStatus:'idle'};
  const settings=dockPage(state,'settings');
  assert.match(settings,/data-settings-scope="dock"/);
  assert.match(settings,/id="dock-material"/);
  assert.equal([...settings.matchAll(/class="settings-group__body"/g)].length,9);
  assert.match(settings,/data-action="dock-reflection"/);
  for(const value of ['liquid-glass','frosted-glass','none'])
    assert.ok(settings.includes(`data-dock-material="${value}" aria-pressed="${value==='frosted-glass'}"`));
  assert.match(settings,/data-action="dock-reset"/);
  assert.doesNotMatch(settings,/data-dock-summary/);
  const runAt=settings.indexOf('data-action="dock-show-running"'),centerAt=settings.indexOf('data-action="dock-system-tray"');
  const summonAt=settings.indexOf('data-action="dock-summon-enabled"');
  assert.ok(runAt>=0&&runAt<summonAt&&summonAt<centerAt,'control center follows the running-area setting');
  assert.match(settings,/class="dock-shortcut-field"/);
  assert.match(settings,/data-dock-summon-shortcut[^>]*>Win \+ Insert<\/button>/);
  assert.match(settings,/data-action="dock-summon-clear"/);
  assert.doesNotMatch(settings,/class="setting-help"|未设置快捷键，不会唤出 Dock|No shortcut set/);
  const dock=dockPage(state);
  for(const id of ['dock-icon-scale','dock-bottom-offset','dock-icon-spacing'])assert.match(dock,new RegExp(`id="${id}"`));
  assert.match(dock,/<h2>图标倒影<\/h2>/);
  assert.match(dock,/data-action="dock-reflection"/);
  assert.match(dock,/id="dock-reflection-ratio"[^>]+value="50"[^>]+disabled/);
  assert.match(dock,/id="dock-reflection-transparency"[^>]+value="50"[^>]+disabled/);
  assert.match(dock,/id="dock-icon-scale"[\s\S]*id="dock-screen-label"[\s\S]*data-action="dock-launchpad-enabled"[\s\S]*id="dock-launchpad-scale"[\s\S]*id="dock-launchpad-icon-scale"[\s\S]*id="dock-material"[\s\S]*data-action="dock-reset"/);
  assert.match(settings,/id="dock-screen-label"[\s\S]*data-action="dock-launchpad-enabled"[\s\S]*id="dock-launchpad-scale"[\s\S]*id="dock-launchpad-icon-scale"[\s\S]*id="dock-material"/);
  assert.equal(dockPage(state,'launchpad'),settings);
  assert.equal(validDockState(snapshot({launchpadEnabled:0})),false);
  assert.equal(reduce(initialState(),{type:'host',message:snapshot({launchpadEnabled:false})}).dock.launchpadEnabled,false);
  const toggle=page=>page.match(/<[^>]*data-action="dock-system-tray"[^>]*>/)?.[0]||'';
  assert.ok(toggle(settings)&&!/aria-checked="true"/.test(toggle(settings)));
  assert.match(toggle(dockPage({...state,dock:{...state.dock,systemTray:true}},'settings')),/aria-checked="true"/);
  assert.match(dockPage(state,'details'),/应用显示桌面上的图标/);
});

test('removed Dock genie animation fields, commands and UI controls stay rejected',()=>{
  const bridge=createBridge({postMessage:()=>{throw new Error('should not send');}});
  for(const key of ['animation','animateRestore','animateLaunch','animateClose']) {
    assert.equal(validDockState(snapshot({[key]:true})),false,key);
    assert.equal(bridge.send('dock',key,true),false,key);
    assert.equal(bridge.send('dock',key,false),false,key);
  }
  assert.equal(validDockState(snapshot({animationDuration:400})),false);
  assert.equal(bridge.send('dock','animationDuration',400),false);
  const state={...initialState(),dockStatus:'idle'};
  try {
    for(const language of ['zh-CN','en']) {
      setLanguage(language);
      const html=dockPage(state,'settings');
      assert.doesNotMatch(html,/dock-animation|dock-animateRestore|dock-animateLaunch|dock-animateClose|神灯|Genie/);
    }
  } finally {setLanguage('zh-CN');}
});

test('Dock settings flatten into a single page with inline info toggle',()=>{
  const state={...initialState(),dockStatus:'idle'};
  try {
    for(const language of ['zh-CN','en']){
      setLanguage(language);
      const html=dockPage(state,'dock');
      assert.match(html,/settings--single/);
      assert.match(html,/data-action="toggle-settings-info"/);
      assert.doesNotMatch(html,/<nav[^>]*role="tablist"/);
      assert.doesNotMatch(html,/data-tab="launchpad"/);
    }
  } finally {setLanguage('zh-CN');}
});
test('Dock summon is opt-in and only accepts safe registered shortcuts',()=>{
  const state=initialState();
  assert.equal(state.dock.summonEnabled,false);
  assert.equal(state.dock.summonMode,'shortcut');
  assert.equal(dockSummonShortcutDefault,2093);
  assert.equal(state.dock.summonShortcutCode,dockSummonShortcutDefault);
  assert.equal(validDockSummonShortcut(dockSummonShortcutDefault),true);
  assert.equal(validDockState(snapshot({summonEnabled:true})),true,'enabled without a key remains inactive');
  const edgeState=snapshot({summonEnabled:true,summonMode:'edge'});
  assert.equal(validDockState(edgeState),true);
  assert.equal(validDockState(snapshot({summonMode:'unsupported'})),false);
  assert.equal(reduce(state,{type:'host',message:edgeState}).dock.summonMode,'edge');
  assert.equal(validDockSummonShortcut(0),true);
  assert.equal(validDockSummonShortcut(800),true,'Ctrl+Alt+Space');
  assert.equal(validDockSummonShortcut(2592),true,'Win+Ctrl+Space');
  assert.equal(validDockSummonShortcut(544),true,'Ctrl+Space is a customizable global shortcut');
  assert.equal(validDockSummonShortcut(814),false,'Ctrl+Alt+Delete is reserved');
  assert.equal(validDockSummonShortcut(371),false,'Alt+F4 is reserved');
  assert.equal(dockSummonShortcutFromEvent({key:' ',keyCode:32,ctrlKey:true,altKey:true}),800);
  assert.equal(dockSummonShortcutFromEvent({key:' ',keyCode:32,ctrlKey:true}),544);
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  assert.equal(bridge.send('dock','summonEnabled',true),true);
  assert.equal(bridge.send('dock','summonMode','edge'),true);
  assert.equal(bridge.send('dock','summonMode','shortcut'),true);
  assert.equal(bridge.send('dock','summonMode','unsupported'),false);
  assert.equal(bridge.send('dock','summonCapture',true),true);
  assert.equal(bridge.send('dock','summonShortcut',800),true);
  assert.equal(bridge.send('dock','summonShortcut',544),true);
  assert.equal(bridge.send('dock','summonShortcut',0),true);
  assert.deepEqual(sent,['v1|dock|summonEnabled|true','v1|dock|summonMode|edge','v1|dock|summonMode|shortcut','v1|dock|summonCapture|true',
    'v1|dock|summonShortcut|800','v1|dock|summonShortcut|544','v1|dock|summonShortcut|0']);
});
test('Dock validates and restores both saved reflection percentages',()=>{
  const message=snapshot({material:'none',reflection:true,reflectionRatio:80,reflectionTransparency:18,iconScale:120});
  assert.equal(validHostMessage(message),true);
  const restored=reduce(initialState(),{type:'host',message}).dock;
  assert.equal(restored.reflectionRatio,80);assert.equal(restored.reflectionTransparency,18);
  for(const fields of [{iconScale:150},{reflection:'yes'},{material:'clear'},{reflectionRatio:101},{reflectionTransparency:-1},{reflectionRatio:'50'}])
    assert.equal(validDockState(snapshot(fields)),false,JSON.stringify(fields));
  const sent=[];const bridge=createBridge({postMessage:value=>sent.push(value)});
  assert.equal(bridge.send('dock','material','none'),true);
  assert.equal(bridge.send('dock','reflection',true),true);
  assert.equal(bridge.send('dock','reflectionRatio',80),true);
  assert.equal(bridge.send('dock','reflectionTransparency',50),true);
  assert.equal(bridge.send('dock','reflectionRatio',101),false);
  assert.equal(bridge.send('dock','reflectionTransparency',-1),false);
  assert.equal(bridge.send('dock','iconScale',120),true);
  assert.equal(bridge.send('dock','iconScale',50),true);
  assert.equal(bridge.send('dock','iconScale',121),false);
  assert.deepEqual(sent,['v1|dock|material|none','v1|dock|reflection|true','v1|dock|reflectionRatio|80','v1|dock|reflectionTransparency|50','v1|dock|iconScale|120','v1|dock|iconScale|50']);
});
test('launchpad size and icon size have independent native commands and numeric inputs',()=>{
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const [key,min,max] of [['launchpadScale',60,140],['launchpadIconScale',50,120]]){
    for(const value of [min,83,100,max]){
      assert.equal(bridge.send('dock',key,value),true);assert.equal(validDockState(snapshot({[key]:value})),true);
      assert.equal(reduce(initialState(),{type:'host',message:snapshot({[key]:value})}).dock[key],value);
    }
    for(const value of [min-1,max+1,'100',90.5]){
      assert.equal(bridge.send('dock',key,value),false);assert.equal(validDockState(snapshot({[key]:value})),false);
    }
  }
  for(const [tab,ids] of [['dock',['dock-icon-scale','dock-bottom-offset','dock-icon-spacing']],
    ['settings',['dock-launchpad-scale','dock-launchpad-icon-scale']]]){
    const html=dockPage({...initialState(),dockStatus:'idle'},tab);
    for(const id of ids)assert.match(html,new RegExp(`id="${id}-number" type="number"`));
  }
});

test('Dock layout settings send validated values and keep their state',()=>{
  const sent=[];const bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const [action,value] of [['positionMode','left'],['positionOffset',25],['bottomOffset',80],['iconSpacing',24]])
    assert.equal(bridge.send('dock',action,value),true);
  for(const [action,value] of [['positionMode','top'],['positionOffset',51],['bottomOffset',-20],['iconSpacing',25]])
    assert.equal(bridge.send('dock',action,value),false);
  assert.deepEqual(sent,['v1|dock|positionMode|left','v1|dock|positionOffset|25','v1|dock|bottomOffset|80','v1|dock|iconSpacing|24']);
  const message=snapshot({positionMode:'left',positionOffset:25,bottomOffset:80,iconSpacing:24});
  assert.ok(validDockState(message));
  assert.equal(validDockState(snapshot({position:101})),false);
  assert.equal(validDockState(snapshot({positionMode:'top'})),false);
  assert.equal(validDockState(snapshot({positionOffset:51})),false);
  assert.equal(validDockState(snapshot({iconSpacing:25})),false);
  assert.equal(validDockState(snapshot({position:12,iconSpacing:5,iconScale:105})),true);
  const state=reduce(initialState(),{type:'host',message});
  assert.equal(state.dock.positionMode,'left');assert.equal(state.dock.positionOffset,25);assert.equal(state.dock.bottomOffset,80);assert.equal(state.dock.iconSpacing,24);
  const page=dockPage(state);
  assert.match(page,/<h2>尺寸<\/h2>/);
  assert.match(page,/<h2>位置<\/h2>/);
  assert.match(page,/data-dock-position="center" aria-pressed="false"/);
  assert.match(page,/data-dock-position="left" aria-pressed="true"/);
  assert.match(page,/data-dock-position="right" aria-pressed="false"/);
  assert.ok(page.indexOf('id="dock-icon-scale"')<page.indexOf('id="dock-icon-spacing"'));
  assert.ok(page.indexOf('id="dock-icon-spacing"')<page.indexOf('data-dock-position="center"'));
  assert.ok(page.indexOf('id="dock-position-offset"')<page.indexOf('id="dock-bottom-offset"'));
  assert.match(page,/data-dock-position-offset-row[^>]*>/);
  assert.match(page,/id="dock-bottom-offset"/);
});

test('embedded tray defaults on and available only with both Smooth providers',()=>{
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  const key='embedTrayInControlCenter';
  assert.equal(initialState().dock[key],true);
  assert.equal(reduce(initialState(),{type:'host',message:snapshot()}).dock[key],true);
  assert.equal(reduce(initialState(),{type:'host',message:snapshot({[key]:false})}).dock[key],false);
  for(const value of ['true',null,1]){
    assert.equal(validHostMessage(snapshot({[key]:value})),false);
    assert.equal(bridge.send('dock',key,value),false);
  }
  for(const value of [true,false]) assert.ok(bridge.send('dock',key,value));
  assert.deepEqual(sent,['v1|dock|embedTrayInControlCenter|true','v1|dock|embedTrayInControlCenter|false']);
  try {
    for(const [language,label] of [['zh-CN','控制中心内嵌系统托盘'],['en','Embed System Tray in Control Center']]){
      setLanguage(language);
      for(const nativeSystemPanel of [false,true])for(const nativeSystemTray of [false,true]){
        const message=snapshot({nativeSystemPanel,nativeSystemTray,[key]:true});
        assert.ok(validHostMessage(message));
        const state=reduce(initialState(),{type:'host',message});
        assert.equal(state.dock[key],true);
        const button=dockPage(state,'settings').match(/<button[^>]*data-action="embedTrayInControlCenter"[^>]*>/)[0];
        assert.ok(button.includes(label));
        assert.match(button,/aria-checked="true"/);
        assert.equal(button.includes(' disabled'),nativeSystemPanel||nativeSystemTray);
        const page=dockPage(state,'settings');
        const trayButton=page.match(/<button[^>]*data-action="dock-show-notification-area"[^>]*>/)[0];
        const embedActive=!nativeSystemPanel&&!nativeSystemTray;
        assert.equal(trayButton.includes(' disabled'),embedActive);
        const hint=page.match(/<small data-dock-notification-area-hint[^>]*>/)[0];
        assert.equal(hint.includes(' hidden'),!embedActive);
      }
    }
  } finally {setLanguage('zh-CN');}
});

test('native minimize routing is independent of the Windows setting and fails closed on old hosts',()=>{
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const action of ['minimizeAnimation','minimizeToDock']){
    assert.equal(validHostMessage(snapshot({[action]:true})),true);
    assert.equal(validDockState(snapshot({[action]:1})),false);
    assert.equal(bridge.send('dock',action,true),true);
    assert.equal(bridge.send('dock',action,false),true);
    assert.equal(bridge.send('dock',action,'yes'),false);
    assert.equal(bridge.send('dock',action,true,false),false);
  }
  assert.deepEqual(sent,['v1|dock|minimizeAnimation|true','v1|dock|minimizeAnimation|false',
    'v1|dock|minimizeToDock|true','v1|dock|minimizeToDock|false']);
  const button=(fields,action)=>{
    const view=reduce(initialState(),{type:'host',message:snapshot(fields)});
    const html=dockPage(view,'settings');
    return html.match(new RegExp(`<button[^>]*data-action="${action}"[^>]*>`))?.[0]??'';
  };
  assert.match(button({},'minimizeAnimation'),/ disabled/);
  assert.match(button({},'minimizeToDock'),/ disabled/);
  assert.match(button({minimizeAnimation:false},'minimizeToDock'),/ disabled/);
  assert.doesNotMatch(button({minimizeAnimation:false},'minimizeAnimation'),/ disabled/);
  const active=button({minimizeAnimation:true,minimizeToDock:false},'minimizeToDock');
  assert.doesNotMatch(active,/ disabled/);
  assert.match(active,/aria-checked="false"/);
  assert.match(button({minimizeAnimation:true},'minimizeToDock'),/aria-checked="true"/);
});

test('both animation settings are searchable under Dock motion, including restore to maximized',async()=>{
  const {settingById}=await import('../settings-index.js');
  for(const key of ['minimizeAnimation','minimizeToDock']){
    const entry=settingById('dock.'+key);
    assert.equal(entry.target.pillar,'dock');
    assert.deepEqual(entry.path,settingById('dock.summonEnabled').path);
    assert.equal(entry.target.selector,`[data-action="${key}"]`);
  }
  assert.ok(settingById('dock.minimizeToDock').keywords.includes('最大化'));
});

test('status capsule switches validate, preserve preferences, and gate children independently of panel providers',()=>{
  const keys=['showStatusCapsule','showStatusUsage','showStatusBatteryPercent','showImeBadge','showTrayBadge','showStatusDate','showClockBadge'];
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  const defaults=initialState().dock;
  for(const key of keys){
    assert.equal(defaults[key],true,key);
    assert.equal(validDockState(snapshot({[key]:false})),true,key);
    assert.equal(validHostMessage(snapshot({[key]:true})),true,key);
    assert.equal(validDockState(snapshot({[key]:'true'})),false,key);
    assert.equal(bridge.send('dock',key,true),true,key);
    assert.equal(bridge.send('dock',key,false),true,key);
    assert.equal(bridge.send('dock',key,1),false,key);
    assert.equal(bridge.send('dock',key,true,'extra'),false,key);
  }
  assert.equal(sent.length,keys.length*2);
  assert.equal(sent[0],'v1|dock|showStatusCapsule|true');
  assert.equal(sent[1],'v1|dock|showStatusCapsule|false');

  // Legacy snapshot without showStatusDate inherits showClock.
  assert.equal(reduce(initialState(),{type:'host',message:snapshot({showClock:false})}).dock.showStatusDate,false);
  assert.equal(reduce(initialState(),{type:'host',message:snapshot({showClock:true})}).dock.showStatusDate,true);
  assert.equal(reduce(initialState(),{type:'host',message:snapshot({showClock:false,showStatusDate:true})}).dock.showStatusDate,true);

  const btn=(html,action)=>html.match(new RegExp(`<button[^>]*data-action="${action}"[^>]*>`))?.[0]||'';
  // Turning off capsule disables all capsule items while keeping stored prefs and leaving panel/tray providers enabled.
  const offCapsule=reduce(initialState(),{type:'host',message:snapshot({
    showStatusCapsule:false,showStatusUsage:true,showStatusBattery:true,showStatusBatteryPercent:true,
    showImeIndicator:true,showImeBadge:true,showClock:true,showStatusDate:true,showClockBadge:true,
    showTrayBadge:true,showNotificationArea:true,nativeSystemPanel:false,nativeSystemTray:false,embedTrayInControlCenter:false,
  })});
  const offHtml=dockPage(offCapsule,'settings');
  for(const action of ['showStatusUsage','dock-show-status-network','dock-show-status-volume','dock-show-status-battery','showStatusBatteryPercent','dock-show-ime-indicator','showImeBadge','dock-show-clock','showStatusDate','showClockBadge','showTrayBadge']){
    assert.equal(btn(offHtml,action).includes(' disabled'),true,action);
    assert.match(btn(offHtml,action),/aria-checked="true"/,action);
  }
  for(const action of ['dock-system-tray','dock-show-notification-area','nativeSystemPanel','nativeSystemTray','embedTrayInControlCenter']){
    assert.equal(btn(offHtml,action).includes(' disabled'),false,action);
  }

  // Child dependencies: battery->percent, ime->badge, (clock||date)->clockBadge, (unembedded&&tray)->trayBadge.
  const partial=reduce(initialState(),{type:'host',message:snapshot({
    showStatusCapsule:true,showStatusBattery:false,showImeIndicator:false,showClock:false,showStatusDate:true,
    showNotificationArea:true,nativeSystemPanel:false,nativeSystemTray:false,embedTrayInControlCenter:true,
  })});
  const partialHtml=dockPage(partial,'settings');
  assert.equal(btn(partialHtml,'showStatusBatteryPercent').includes(' disabled'),true);
  assert.equal(btn(partialHtml,'showImeBadge').includes(' disabled'),true);
  assert.equal(btn(partialHtml,'showStatusDate').includes(' disabled'),false);
  assert.equal(btn(partialHtml,'showClockBadge').includes(' disabled'),false);
  assert.equal(btn(partialHtml,'showTrayBadge').includes(' disabled'),true);

  const noClockOrDate=reduce(initialState(),{type:'host',message:snapshot({
    showStatusCapsule:true,showClock:false,showStatusDate:false,showNotificationArea:true,nativeSystemPanel:true,
  })});
  const noClockHtml=dockPage(noClockOrDate,'settings');
  assert.equal(btn(noClockHtml,'showClockBadge').includes(' disabled'),true);
  assert.equal(btn(noClockHtml,'showTrayBadge').includes(' disabled'),false);

  // Bilingual wording fix: showStatusBattery is battery overall, showStatusBatteryPercent is percentage.
  try {
    setLanguage('zh-CN');
    const zh=dockPage(reduce(initialState(),{type:'host',message:snapshot()}),'settings');
    assert.match(btn(zh,'dock-show-status-battery'),/aria-label="状态栏电池"/);
    assert.match(btn(zh,'showStatusBatteryPercent'),/aria-label="电量百分比"/);
    setLanguage('en');
    const en=dockPage(reduce(initialState(),{type:'host',message:snapshot()}),'settings');
    assert.match(btn(en,'dock-show-status-battery'),/aria-label="Status battery"/);
    assert.match(btn(en,'showStatusBatteryPercent'),/aria-label="Battery percentage"/);
  } finally {setLanguage('zh-CN');}
});
