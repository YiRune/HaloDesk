import test, {afterEach} from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {readFileSync} from 'node:fs';
import {initialState} from '../state.js';
import {validHostMessage} from '../bridge.js';
import {setLanguage} from '../localization.js';
import {clockPage} from '../clock.js';
import {calendarPage} from '../calendar.js';
import {weatherPage} from '../weather.js';
import {almanacPage} from '../almanac.js';
import {performancePage} from '../performance.js';
import {organizerPage} from '../organizer.js';
import {desktopIconsPage} from '../desktop-icons.js';
import {taskbarPage} from '../taskbar.js';
import {installStartupBrowserApis} from './startup-dom.mjs';

const components=[
  ['clock',clockPage,['clock-style']],
  ['calendar',calendarPage,['calendar-theme','calendar-material','calendar-panelColor','calendar-textColor','calendar-highlightColor']],
  ['weather',weatherPage,['weather-material']],
  ['almanac',almanacPage,['almanac-material']],
  ['performance',performancePage,['performance-material']],
  ['organizer',organizerPage,['organizer-title','organizer-material','organizer-icon-scale','organizer-icon-spacing','organizer-show-names']],
  ['icons',desktopIconsPage,['icons-autoHide','icons-delay','icons-restoreOnInput']],
  ['taskbar',taskbarPage,['taskbar-transparent','taskbar-autoHide']],
];
const action=scope=>scope==='clock'?'toggle':`${scope}-toggle`;
const reset=scope=>scope==='clock'?'reset':`${scope}-reset`;
const selector=key=>`[id="${key}"], [data-action="${key}"]`;
const jsdomPath=process.env.LUME_JSDOM_PATH;
afterEach(()=>setLanguage('zh-CN'));

for(const [scope,page,controls] of components) {
  test(`${scope}：设置和详情移除主开关，但保留参数、子开关、重置和导航`,()=>{
    for(const language of ['zh-CN','en']) {
      setLanguage(language);
      for(const enabled of [false,true]) {
        for(const status of ['idle','loading','saving','error','unavailable','saved']) {
          const state=initialState();
          state[scope].enabled=enabled;
          state[scope==='clock'?'status':`${scope}Status`]=status;
          state[scope==='clock'?'error':`${scope}Error`]=status==='error'?'runtime':'';
          for(const tab of ['settings','details']) {
            const html=page(state,tab);
            assert.equal(html.includes(`data-action="${action(scope)}"`),false,
              `${language}/${status}/${tab} 不应出现主开关`);
            assert.doesNotMatch(html,/>启用组件<|>启用功能<|>Enable widget<|>Enable feature</);
            assert.ok(html.includes(`data-settings-scope="${scope}"`));
            for(const key of ['data-action="back"','class="status '])
              assert.ok(html.includes(key),`${scope} 保留 ${key}`);
            if(tab==='settings') {
              assert.ok(html.includes('data-action="toggle-settings-info"'),`${scope} 保留说明按钮`);
              assert.ok(html.includes('data-settings-info'),`${scope} 保留说明面板`);
              for(const control of controls)
                assert.match(html,new RegExp(`(?:id|data-action)="${control}"`),`${scope} 保留 ${control}`);
              assert.ok(html.includes(`data-action="${reset(scope)}"`),`${scope} 保留重置`);
            } else assert.ok(html.includes('<p>'),`${scope} 保留详情说明`);
          }
        }
      }
    }
  });
}

function hostMessage(scope,enabled,{error='',revision=0,applied=false}={}) {
  const preferences={...initialState()[scope],enabled};
  if(scope!=='clock')preferences.running=enabled&&!error;
  const common={version:1,error,loadStatus:'loaded',result:applied?'applied':'snapshot',saved:applied&&!error};
  if(scope==='clock')return {version:1,type:'settings',clock:preferences,error,saved:!error};
  if(scope==='calendar')return {...common,type:'calendar-settings',calendar:preferences,materialStatus:'inactive'};
  if(scope==='taskbar')return {version:1,type:'taskbar-state',...preferences,error,loadStatus:'loaded',revision};
  if(scope==='icons')return {...common,type:'icons-state',...preferences,desktops:preferences.running?1:0};
  if(scope==='organizer')preferences.collections=preferences.collections.map(item=>({
    ...item,enabled,running:preferences.running,
  }));
  const multi=['weather','almanac','performance'].includes(scope)?{instance:1,instances:1}:{};
  const weather=scope==='weather'?{loading:false,weatherError:'',cacheWriteFailed:false,hasWeather:false,systemLocation:'unknown'}:{};
  return {...common,type:`${scope}-state`,...preferences,materialStatus:'inactive',...multi,...weather};
}

async function withApp(scope,id,exercise) {
    const {JSDOM,VirtualConsole}=createRequire(import.meta.url)(jsdomPath);
    const errors=[],virtualConsole=new VirtualConsole();
    virtualConsole.on('jsdomError',error=>errors.push(error.message));
    const dom=new JSDOM('<div id="app"><header id="titlebar"></header><main id="content"></main><div id="notice" hidden></div></div>',
      {url:'https://lume.local/',pretendToBeVisual:true,virtualConsole});
    const originals=Object.fromEntries(['window','document','matchMedia','fetch'].map(key=>
      [key,Object.getOwnPropertyDescriptor(globalThis,key)]));
    globalThis.window=dom.window;
    globalThis.document=dom.window.document;
    globalThis.matchMedia=()=>({matches:true});
    if(scope==='weather'){
      const locationsJson=readFileSync(new URL('../assets/weather/locations.json',import.meta.url),'utf8');
      globalThis.fetch=async url=>{
        if(String(url).endsWith('/assets/weather/locations.json'))
          return {ok:true,json:async()=>JSON.parse(locationsJson)};
        throw new Error(`Unexpected fetch in jsdom test: ${url}`);
      };
    }
    const finishStartup=installStartupBrowserApis(dom.window);
    const callbacks=new Set(),commands=[];
    dom.window.chrome={webview:{
      addEventListener:(_,fn)=>callbacks.add(fn),removeEventListener:(_,fn)=>callbacks.delete(fn),
      postMessage:command=>commands.push(command),
    }};
    const receive=message=>{
      assert.equal(validHostMessage(message),true,`${scope} 使用合法宿主消息`);
      callbacks.forEach(fn=>fn({data:message}));
    };
    const find=query=>{
      assert.deepEqual(errors,[],'页面事件不得抛出异常');
      const element=dom.window.document.querySelector(query);
      assert.ok(element,`${scope} 缺少 ${query}`);return element;
    };
    const click=query=>find(query).click();
    const cardToggle=()=>find(`.hd-card [data-action="${action(scope)}"]`);
    try {
      await import(`../app.js?component-settings-controls=${scope}-${id}`);
      await finishStartup(commands);
      await exercise({dom,receive,commands,find,click,cardToggle});
      assert.deepEqual(errors,[]);
    } finally {
      dom.window.dispatchEvent(new dom.window.Event('beforeunload'));
      assert.equal(callbacks.size,0,'卸载页面解除宿主订阅');
      dom.window.close();
      for(const [key,descriptor] of Object.entries(originals)) {
        if(descriptor)Object.defineProperty(globalThis,key,descriptor);
        else delete globalThis[key];
      }
    }
}

test('taskbar transparency blocks hiding changes with a localized prompt until transparency is confirmed off',{skip:!jsdomPath},async()=>{
  await withApp('taskbar','transparency-prompt',async({dom,receive,commands,find,click})=>{
    const msg=(fields={})=>({...hostMessage('taskbar',true,{revision:5}),
      transparentTaskbar:true,autoHideTaskbar:true,hideBehavior:'auto-hide',
      effectStatus:'applied',taskbarType:'xaml',stage:'background-applied',
      hideApplied:true,effectiveAutoHide:true,fullyHidden:false,...fields});
    receive(msg());
    receive({version:1,type:'navigate',page:'taskbar'});
    const autoHide=()=>find('[data-action="taskbar-autoHide"]');
    const transparent=()=>find('[data-action="taskbar-transparent"]');
    const trigger=()=>find('#taskbar-hide-behavior');
    const prompt=()=>dom.window.document.querySelector('[data-taskbar-transparency-prompt]');
    const status=()=>find('.status').textContent;

    // Auto-hide toggle is reachable (not disabled) and opens the modal without sending a request.
    assert.equal(autoHide().disabled,false);
    assert.equal(autoHide().getAttribute('data-blocked-by-transparency'),'true');
    assert.equal(trigger().disabled,false);
    assert.equal(trigger().getAttribute('data-blocked-by-transparency'),'true');
    const beforeBlocked=commands.length;
    autoHide().focus();
    autoHide().click();
    assert.equal(commands.length,beforeBlocked,'blocked auto-hide must not send any command');
    assert.equal(autoHide().getAttribute('aria-checked'),'true','original toggle value is unchanged');
    assert.notEqual(autoHide().getAttribute('aria-busy'),'true','blocked click does not enter saving');
    assert.ok(prompt(),'prompt dialog opens');
    assert.match(prompt().textContent,/请先关闭「任务栏透明化」，再更改任务栏隐藏设置。/);
    assert.equal(dom.window.document.querySelectorAll('[data-taskbar-transparency-prompt]').length,1);
    assert.equal(dom.window.document.activeElement,prompt().querySelector('[data-taskbar-prompt-confirm]'));

    // Duplicate click while open does not stack modals.
    autoHide().click();
    assert.equal(dom.window.document.querySelectorAll('[data-taskbar-transparency-prompt]').length,1);

    // Esc closes the prompt and restores focus to the auto-hide toggle.
    dom.window.dispatchEvent(new dom.window.KeyboardEvent('keydown',{key:'Escape',bubbles:true,cancelable:true}));
    assert.equal(prompt(),null);
    assert.equal(dom.window.document.activeElement,autoHide());

    // Clicking hide-behavior dropdown opens the prompt and keeps the listbox closed.
    trigger().focus();
    trigger().click();
    assert.equal(commands.length,beforeBlocked);
    assert.equal(trigger().nextElementSibling.hidden,true);
    assert.equal(trigger().getAttribute('aria-expanded'),'false');
    assert.equal(trigger().querySelector('span').textContent,'自动隐藏');
    assert.ok(prompt());
    prompt().querySelector('[data-taskbar-prompt-confirm]').click();
    assert.equal(prompt(),null);
    assert.equal(dom.window.document.activeElement,trigger());

    // Keyboard activation (ArrowDown / Enter) on hide-behavior also triggers the prompt.
    trigger().dispatchEvent(new dom.window.KeyboardEvent('keydown',{key:'ArrowDown',bubbles:true,cancelable:true}));
    assert.equal(commands.length,beforeBlocked);
    assert.equal(trigger().nextElementSibling.hidden,true);
    assert.ok(prompt());
    prompt().querySelector('.hd-whats-new__close').click();
    assert.equal(prompt(),null);
    assert.equal(dom.window.document.activeElement,trigger());

    // Resetting while enabled + transparent + auto-hide is also blocked with the same prompt.
    const resetButton=()=>find('[data-action="taskbar-reset"]');
    assert.equal(resetButton().getAttribute('data-blocked-by-transparency'),'true');
    resetButton().focus();
    resetButton().click();
    assert.equal(commands.length,beforeBlocked,'blocked reset must not send any command');
    assert.equal(autoHide().getAttribute('aria-checked'),'true','blocked reset keeps original hiding value');
    assert.ok(prompt(),'reset prompt dialog opens');
    assert.match(prompt().textContent,/请先关闭「任务栏透明化」，再更改任务栏隐藏设置。/);
    dom.window.dispatchEvent(new dom.window.KeyboardEvent('keydown',{key:'Escape',bubbles:true,cancelable:true}));
    assert.equal(prompt(),null);
    assert.equal(dom.window.document.activeElement,resetButton());

    // Turning transparency off shows progress; saving/failed off does not unlock hiding.
    click('[data-action="taskbar-transparent"]');
    assert.equal(commands.at(-1),'v1|taskbar|transparent|false');
    assert.match(status(),/正在关闭任务栏透明化/);
    assert.doesNotMatch(status(),/重新开启隐藏/);
    assert.equal(autoHide().getAttribute('aria-disabled'),'true');
    const afterOffRequest=commands.length;
    autoHide().click();
    assert.equal(commands.length,afterOffRequest,'no duplicate or bypassed hide request while saving');
    receive(msg({revision:6,transparentTaskbar:true,error:'save',effectStatus:'failed'}));
    assert.match(status(),/保存失败/);
    assert.equal(autoHide().getAttribute('data-blocked-by-transparency'),'true','failed off keeps hiding blocked');
    const afterFail=commands.length;
    autoHide().click();
    assert.equal(commands.length,afterFail);
    assert.ok(prompt(),'still blocked after failed transparency off');
    prompt().querySelector('[data-taskbar-prompt-confirm]').click();

    // Once transparency off is confirmed, both hiding behaviors work normally.
    click('[data-action="taskbar-transparent"]');
    assert.equal(commands.at(-1),'v1|taskbar|transparent|false');
    receive(msg({revision:7,transparentTaskbar:false,effectStatus:'inactive',taskbarType:'unknown'}));
    assert.equal(autoHide().getAttribute('data-blocked-by-transparency'),null);
    assert.equal(trigger().getAttribute('data-blocked-by-transparency'),null);
    click('#taskbar-hide-behavior');
    assert.equal(trigger().nextElementSibling.hidden,false);
    click('[data-select-owner="taskbar-hide-behavior"][data-select-value="fully-hidden"]');
    assert.equal(commands.at(-1),'v1|taskbar|hideBehavior|fully-hidden');
    assert.equal(prompt(),null);
    receive(msg({revision:8,transparentTaskbar:false,hideBehavior:'fully-hidden',effectStatus:'inactive',taskbarType:'hidden',fullyHidden:true}));
    click('[data-action="taskbar-autoHide"]');
    assert.equal(commands.at(-1),'v1|taskbar|autoHide|false');
    assert.equal(prompt(),null);
    // Late mismatched settled snapshot must not falsely claim applied.
    receive(msg({revision:9,transparentTaskbar:false,autoHideTaskbar:true,hideBehavior:'fully-hidden',effectStatus:'inactive',taskbarType:'hidden',fullyHidden:true}));
    assert.doesNotMatch(status(),/任务栏设置已应用/);

    // Resetting while transparency is off and hiding is active keeps transparency off and explains why.
    click('[data-action="taskbar-reset"]');
    assert.equal(commands.at(-1),'v1|taskbar|reset');
    assert.equal(transparent().getAttribute('aria-checked'),'false','reset pending does not silently re-enable transparency');
    assert.match(status(),/暂不开启透明化/);
    receive(msg({revision:10,transparentTaskbar:false,autoHideTaskbar:false,hideBehavior:'auto-hide',effectStatus:'inactive',taskbarType:'unknown',hideApplied:false,effectiveAutoHide:false,fullyHidden:false}));
    assert.equal(transparent().getAttribute('aria-checked'),'false');
    assert.match(status(),/任务栏透明化保持关闭/);

    // Resetting again when hiding is already default is not blocked even if transparency is on.
    click('[data-action="taskbar-transparent"]');
    receive(msg({revision:11,transparentTaskbar:true,autoHideTaskbar:false,hideBehavior:'auto-hide',effectStatus:'applied',taskbarType:'xaml',hideApplied:false,effectiveAutoHide:false,fullyHidden:false}));
    assert.equal(resetButton().getAttribute('data-blocked-by-transparency'),null);
    click('[data-action="taskbar-reset"]');
    assert.equal(commands.at(-1),'v1|taskbar|reset');
    assert.equal(prompt(),null);
  });
});

test('taskbar hiding behavior follows the switch, sends exact commands and preserves confirmation and focus',{skip:!jsdomPath},async()=>{
  await withApp('taskbar','hide-behavior',async({dom,receive,commands,find,click})=>{
    const message=(fields={})=>({...hostMessage('taskbar',true,{revision:1}),transparentTaskbar:false,autoHideTaskbar:true,...fields});
    receive(message({autoHideTaskbar:false}));
    receive({version:1,type:'navigate',page:'taskbar'});
    const row=find('[data-taskbar-hide-behavior]');
    assert.equal(row.hidden,true);
    click('[data-action="taskbar-autoHide"]');
    assert.equal(commands.at(-1),'v1|taskbar|autoHide|true');
    assert.equal(row.hidden,false,'switch immediately shows the setting');
    assert.equal(find('#taskbar-hide-behavior').disabled,true,'pending switch blocks selection');
    receive(message({revision:2}));
    const trigger=find('#taskbar-hide-behavior');
    assert.equal(trigger.disabled,false);
    click('#taskbar-hide-behavior');
    assert.equal(trigger.nextElementSibling.hidden,false);
    click('[data-select-owner="taskbar-hide-behavior"][data-select-value="fully-hidden"]');
    assert.equal(commands.at(-1),'v1|taskbar|hideBehavior|fully-hidden');
    assert.equal(trigger.querySelector('span').textContent,'完全隐藏');
    assert.equal(trigger.getAttribute('aria-disabled'),'true');
    assert.equal(dom.window.document.activeElement,trigger,'selection retains keyboard focus');
    const count=commands.length;
    trigger.click();
    assert.equal(commands.length,count);
    receive(message({revision:2,applying:true,hideBehavior:'fully-hidden'}));
    assert.equal(trigger.getAttribute('aria-disabled'),'true','intermediate snapshot cannot acknowledge the change');
    receive(message({revision:3,hideBehavior:'fully-hidden'}));
    assert.equal(find('#taskbar-hide-behavior'),trigger,'acknowledgement updates without rebuilding controls');
    assert.equal(trigger.getAttribute('aria-disabled'),'false');
    click('[data-action="taskbar-autoHide"]');
    assert.equal(row.hidden,true);
    receive(message({revision:4,hideBehavior:'fully-hidden',autoHideTaskbar:false}));
    click('[data-action="taskbar-autoHide"]');
    receive(message({revision:5,hideBehavior:'fully-hidden'}));
    assert.equal(row.hidden,false);
    assert.equal(trigger.querySelector('span').textContent,'完全隐藏','mode survives toggling hiding off and on');
    click('#taskbar-hide-behavior');
    click('[data-select-owner="taskbar-hide-behavior"][data-select-value="auto-hide"]');
    assert.equal(commands.at(-1),'v1|taskbar|hideBehavior|auto-hide');
    receive(message({revision:6,hideBehavior:'fully-hidden',error:'apply-visibility'}));
    assert.equal(trigger.querySelector('span').textContent,'完全隐藏','failure returns to confirmed behavior');
    assert.match(find('.status').textContent,/完全隐藏失败/);
  });
});

for(const [scope,,controls] of components) {
  test(`${scope}：${scope==='minimize'?'目录隐藏但深链接设置和详情保留':'外部卡片经应用事件链启停、失败重试并返回详情'}`,{skip:!jsdomPath},async()=>{
    await withApp(scope,'card',async({dom,receive,commands,find,click,cardToggle})=>{
      const checkSettings=busy=>{
        assert.ok(find(`[data-settings-scope="${scope}"]`));
        assert.equal(dom.window.document.querySelector(`[data-action="${action(scope)}"]`),null,'内页没有主开关');
        for(const key of [...controls,reset(scope)])assert.equal(find(selector(key)).disabled,busy,key);
      };
      receive(hostMessage(scope,false));
      receive({version:1,type:'navigate',page:scope});
      checkSettings(false);
      click('[data-action="toggle-settings-info"]');
      assert.equal(find('[data-settings-info]').hidden,false,'说明面板可展开');
      assert.equal(dom.window.document.querySelector(`[data-action="${action(scope)}"]`),null);
      assert.ok(find('[data-settings-info]').textContent.trim(),'说明仍有内容');
      click('[data-action="toggle-settings-info"]');
      assert.equal(find('[data-settings-info]').hidden,true,'说明面板可收起');
      checkSettings(false);
      click('[data-action="back"]');
      assert.equal(cardToggle().getAttribute('aria-checked'),'false');
      assert.equal(cardToggle().disabled,false);
      cardToggle().click();
      assert.equal(commands.at(-1),`v1|${scope}|enabled|true`);
      assert.equal(cardToggle().disabled,true,'等待确认时阻止重复启用');
      if(scope==='organizer') {
        assert.equal(cardToggle().getAttribute('aria-checked'),'true','点击后立即移动开关');
        assert.equal(cardToggle().getAttribute('aria-busy'),'true');
        assert.equal(find('[data-organizer-pending]').hidden,false);
        assert.match(find('[data-organizer-pending]').textContent,/正在开启/);
        receive(hostMessage(scope,false));
        assert.equal(cardToggle().getAttribute('aria-checked'),'true','中间快照不能让开关跳回');
      }
      const count=commands.length;
      cardToggle().click();
      assert.equal(commands.length,count);
      receive(hostMessage(scope,false,{error:scope==='taskbar'?'core-start':'runtime',revision:1,applied:true}));
      assert.equal(cardToggle().getAttribute('aria-checked'),'false','启用失败仍显示真实关闭状态');
      assert.equal(cardToggle().disabled,false,'失败后仍可重试');
      if(scope==='organizer')assert.equal(find('[data-organizer-pending]').hidden,true);
      assert.equal(find('#notice').hidden,false);
      assert.doesNotMatch(find('#notice').textContent,/已应用|已保存/);
      click(`[data-open="${scope}"]`);
      checkSettings(false);
      assert.equal(find('.status').getAttribute('role'),'alert');
      assert.equal(find('.status').hidden,false);
      click('[data-action="back"]');
      cardToggle().click();
      assert.equal(commands.at(-1),`v1|${scope}|enabled|true`,'重试确实再次发送启用命令');
      click(`[data-open="${scope}"]`);
      checkSettings(true);
      const surface=find(`[data-settings-scope="${scope}"]`);
      receive(hostMessage(scope,true,{revision:2,applied:true}));
      checkSettings(false);
      assert.equal(find(`[data-settings-scope="${scope}"]`),surface,'确认不重建详情页');
      click('[data-action="back"]');
      assert.equal(cardToggle().getAttribute('aria-checked'),'true');
      cardToggle().click();
      assert.equal(commands.at(-1),`v1|${scope}|enabled|false`);
      assert.equal(cardToggle().disabled,true);
      if(scope==='organizer') {
        assert.equal(cardToggle().getAttribute('aria-checked'),'false');
        assert.match(find('[data-organizer-pending]').textContent,/正在关闭/);
      }
      receive(hostMessage(scope,false,{revision:3,applied:true}));
      assert.equal(cardToggle().getAttribute('aria-checked'),'false');
      assert.equal(cardToggle().disabled,false);
      click(`[data-open="${scope}"]`);
      checkSettings(false);
      assert.deepEqual(commands.filter(command=>typeof command==='string'&&command.startsWith(`v1|${scope}|`)),
        [`v1|${scope}|enabled|true`,`v1|${scope}|enabled|true`,`v1|${scope}|enabled|false`]);
    });
  });
}

const fixtureCases=[
  ['icons','desktop_icons_manager_test.cpp',[['enabled',true],['delay',9],['restoreOnInput',false]]],
  ['taskbar','desktop_taskbar_test.cpp',[['enabled',true],['transparent',false],['autoHide',true],['hideBehavior','fully-hidden'],['hideBehavior','auto-hide'],['autoHide',false]]],
  ['almanac','desktop_almanac_test.cpp',[['enabled',true],['material','liquid-glass']]],
  ['performance','desktop_performance_test.cpp',[['enabled',true],['material','liquid-glass']]],
  ['organizer','desktop_organizer_test.cpp',[['enabled',true],['iconScale',73],['material','liquid-glass']]],
  ['weather','desktop_weather_test.cpp',[['enabled',true],['material','liquid-glass'],['city','geo-6571345']]],
];
const flushMutations=async()=>{
  for(let index=0;index<20;index++)await Promise.resolve();
};
for(const [scope,file,requests] of fixtureCases) {
  test(`${scope}：原生夹具脚本在应用 DOM 中仍走卡片和详情，保持命令及重开顺序`,{skip:!jsdomPath},async()=>{
    const source=readFileSync(new URL(`../../tests/unit/${file}`,import.meta.url),'utf8');
    const script=source.match(/options\.readyScript=LR"JS\(([\s\S]*?)\)JS";/)?.[1];
    assert.ok(script,`${file} 保留 WebView 操作脚本`);
    const timers=new Set();
    const startScript=dom=>{
      // Run the WebView driver on a local clock. Some fixtures use an interval
      // to allow navigation to settle, others react to DOM mutations. A wall
      // clock interval here would escape the test and race the simulated ACK.
      const schedule=(tick,delay)=>{
        assert.ok(Number.isFinite(delay) && delay>0);
        timers.add(tick);
        return tick;
      };
      new Function('document','window','MutationObserver','Event','setInterval','clearInterval',script)(
        dom.window.document,dom.window,dom.window.MutationObserver,dom.window.Event,
        schedule,tick=>timers.delete(tick));
      return async()=>{
        await flushMutations();
        for(let frame=0;frame<6 && timers.size;frame++){
          for(const tick of [...timers])tick();
          await flushMutations();
        }
      };
    };
    let preferences=scope==='weather'?{city:'shanghai'}:{},enabled=false;
    const reply=(applied,revision)=>({...hostMessage(scope,enabled,{applied,revision}),...preferences});
    await withApp(scope,'fixture-enable',async({dom,receive,commands,find})=>{
      receive(reply(false,0));
      receive({version:1,type:'navigate',page:scope});
      const writes=()=>commands;
      const before=writes().length;
      const advance=startScript(dom);
      for(const [index,[key,value]] of requests.entries()) {
        await advance();
        assert.equal(writes().length,before+index+1,'夹具应逐项等待宿主确认，不能停在已移除的主开关');
        assert.equal(writes().at(-1),`v1|${scope}|${key}|${value}`,`${file} 第 ${index+1} 条命令`);
        if(key==='enabled') {
          assert.ok(find(`.hd-card [data-action="${action(scope)}"]`),'只能通过外部卡片启用');
          enabled=value;
        } else {
          assert.ok(find(`[data-settings-scope="${scope}"]`),'参数仍通过详情页设置');
          const property={delay:'autoHideDelay',restoreOnInput:'showIconsOnAnyInput',
            transparent:'transparentTaskbar',autoHide:'autoHideTaskbar'}[key] || key;
          preferences[property]=value;
        }
        await advance();
        assert.equal(writes().length,before+index+1,'忙碌时不跳过当前确认');
        receive(reply(true,index+1));
      }
      await advance();
      assert.equal(writes().length,before+requests.length,'确认结束后不得重复提交');
      assert.ok(find(`[data-settings-scope="${scope}"]`),'启用后回到详情页');
    });
    assert.equal(timers.size,0,'页面卸载时停止夹具计时器');
    await withApp(scope,'fixture-reopen',async({dom,receive,commands,find})=>{
      receive(reply(false,requests.length));
      receive({version:1,type:'navigate',page:scope});
      const writes=()=>commands;
      const before=writes().length;
      const advance=startScript(dom);
      await advance();
      if(['icons','taskbar'].includes(scope)) {
        assert.equal(writes().length,before+1);
        assert.equal(writes().at(-1),`v1|${scope}|enabled|false`,'重开管理页仍从卡片关闭服务');
        assert.ok(find(`.hd-card [data-action="${action(scope)}"]`));
        enabled=false;
        receive(reply(true,requests.length+1));
        await advance();
        assert.equal(writes().length,before+1,'关闭确认后不重复提交');
      } else if(scope==='weather') {
        assert.equal(writes().length,before+1);
        assert.equal(writes().at(-1),'v1|weather|style|2','重开天气页在回填区县后切换样式二');
        preferences.style='2';
        receive(reply(true,requests.length+1));
        await advance();
        assert.equal(writes().length,before+1,'样式确认后不重复提交');
      } else assert.equal(writes().length,before,'重开组件页保留已经启用和保存的参数');
      assert.ok(find(`[data-settings-scope="${scope}"]`),'重开操作结束后仍回到详情页');
    });
    assert.equal(timers.size,0,'重开的页面卸载时停止夹具计时器');
  });
}
