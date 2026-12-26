import test from 'node:test';
import assert from 'node:assert/strict';
import {createBridge,validHostMessage} from '../bridge.js';
import {initialState,reduce} from '../state.js';
import {card} from '../pages.js';
import {taskbarPage,taskbarStatus,taskbarNotice} from '../taskbar.js';

const taskbarMessage=(fields={})=>({
  version:1,type:'taskbar-state',enabled:false,running:false,transparentTaskbar:true,
  autoHideTaskbar:false,hideBehavior:'auto-hide',applying:false,pendingRecovery:false,taskbars:0,mode:'unavailable',
  error:'',loadStatus:'fresh',revision:0,...fields,
});

test('taskbar commands are exact and reject extra fields, coercion and retired minimize commands',()=>{
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  for(const key of ['enabled','transparent','autoHide'])
    for(const value of [false,true])assert.equal(bridge.send('taskbar',key,value),true);
  for(const value of ['auto-hide','fully-hidden'])assert.equal(bridge.send('taskbar','hideBehavior',value),true);
  assert.equal(bridge.send('taskbar','reset'),true);
  assert.ok(sent.includes('v1|taskbar|transparent|false'));
  assert.equal(sent.at(-1),'v1|taskbar|reset');
  for(const args of [
    ['taskbar','enabled','true'],['taskbar','transparentTaskbar',true],['taskbar','reset',false],
    ['taskbar','hideBehavior',true],['taskbar','hideBehavior','hidden'],['taskbar','hideBehavior','fully-hidden','extra'],
    ['minimize','enabled',true],['minimize','restore',true],['minimize','launch',true],
    ['minimize','multiMonitor',true],['minimize','unhideTaskbar',true],
    ['minimize','durationMs',450],['minimize','unhideDurationMs',450],['minimize','engine','modern'],['minimize','reset'],
  ])assert.equal(bridge.send(...args),false,JSON.stringify(args));
});

test('taskbar state validates the asynchronous schema without saved/result fields',()=>{
  assert.equal(validHostMessage(taskbarMessage()),true);
  assert.equal(validHostMessage({version:1,type:'navigate',page:'taskbar'}),true);
  for(const error of ['load','save','busy','unsupported','missing-payload','payload-integrity','conflict',
    'discover','read-appearance','apply-appearance','read-auto-hide','apply-auto-hide','core-start',
    'core-exited','core-stop','cancelled','recovery','watch','system-effects-disabled','runtime','read-visibility','apply-visibility','framework-install','core-access-denied',
    'core-restart-required','core-attach-timeout','core-effect-unconfirmed','core-failure'])
    assert.equal(validHostMessage(taskbarMessage({error})),true,error);
  for(const fields of [{enabled:1},{applying:'false'},{pendingRecovery:null},{taskbars:-1},{taskbars:1.5},{taskbars:33},
    {revision:-1},{revision:Number.MAX_SAFE_INTEGER+1},{mode:'unknown'},{loadStatus:'recovered'},
    {hideBehavior:'hidden'},{hideBehavior:true},{error:'<script>'},{saved:true},{result:'applied'},{extra:1}])
    assert.equal(validHostMessage(taskbarMessage(fields)),false,JSON.stringify(fields));
  for(const key of Object.keys(taskbarMessage())) {
    const message=taskbarMessage();delete message[key];assert.equal(validHostMessage(message),false,key);
  }
});

test('taskbar access failure reaches the page with the precise error and no success notice',()=>{
  const message=taskbarMessage({enabled:true,error:'core-access-denied',pendingRecovery:true,revision:1});
  assert.equal(validHostMessage(message),true);
  const state=reduce(initialState(),{type:'host',message});
  assert.equal(state.taskbarStatus,'error');
  assert.equal(state.taskbarError,'core-access-denied');
  assert.match(taskbarStatus(state),/0x80070005/);
  assert.match(taskbarStatus(state),/已停止自动重试/);
  assert.doesNotMatch(taskbarStatus(state),/已应用|已恢复|保存成功/);
  assert.equal(taskbarNotice(state,{hasInlineStatus:true}),null);
});

test('taskbar effect evidence crosses the bridge without treating core liveness as transparency',()=>{
  const evidence={effectStatus:'applied',taskbarType:'xaml',stage:'background-applied',hresult:0,registeredTaskbars:2,backgrounds:2,appliedTaskbars:2,
    hideApplied:true,effectiveAutoHide:true,fullyHidden:false,autoHideDemand:true};
  assert.equal(validHostMessage(taskbarMessage(evidence)),true);
  for(const fields of [{effectStatus:'running'},{effectStatus:true},{taskbarType:'future'},{taskbarType:1},{stage:7},{stage:'x'.repeat(97)},
    {hresult:2147483648},{hresult:'0x80070005'},{backgrounds:-1},{appliedTaskbars:1.5},{registeredTaskbars:33},
    {hideApplied:'true'},{effectiveAutoHide:0},{fullyHidden:null},{autoHideDemand:1}])
    assert.equal(validHostMessage(taskbarMessage(fields)),false,JSON.stringify(fields));
  let state=reduce(initialState(),{type:'request',scope:'taskbar',key:'enabled',value:true});
  state=reduce(state,{type:'host',message:taskbarMessage({revision:1,loadStatus:'loaded',enabled:true,running:true})});
  assert.notEqual(state.taskbarStatus,'applied','the older live-only message cannot confirm a visible effect');
  assert.match(taskbarStatus(state),/等待背景透明效果确认/);
  assert.doesNotMatch(taskbarStatus(state),/设置已应用/);
  state=reduce(state,{type:'request',scope:'taskbar',key:'transparent',value:true});
  state=reduce(state,{type:'host',message:taskbarMessage({revision:2,loadStatus:'loaded',enabled:true,running:true,...evidence})});
  assert.equal(state.taskbarStatus,'applied');
  assert.equal(state.taskbar.appliedTaskbars,2);
  assert.equal(state.taskbar.effectStatus,'applied');
  assert.equal(state.taskbar.taskbarType,'xaml');
});

test('taskbarType hidden is accepted across bridge and state reducer for fully hidden mode',()=>{
  const evidence={effectStatus:'applied',taskbarType:'hidden',stage:'fully-hidden',hresult:0,registeredTaskbars:1,backgrounds:0,appliedTaskbars:0,
    hideApplied:true,effectiveAutoHide:true,fullyHidden:true,autoHideDemand:false};
  const msg=taskbarMessage({revision:2,loadStatus:'loaded',enabled:true,running:true,transparentTaskbar:false,
    autoHideTaskbar:true,hideBehavior:'fully-hidden',...evidence});
  assert.equal(validHostMessage(msg),true);
  let state=reduce(initialState(),{type:'request',scope:'taskbar',key:'hideBehavior',value:'fully-hidden'});
  state=reduce(state,{type:'host',message:msg});
  assert.equal(state.taskbarStatus,'applied');
  assert.equal(state.taskbar.taskbarType,'hidden');
  assert.equal(state.taskbar.fullyHidden,true);
  assert.equal(state.taskbar.hideApplied,true);
  assert.match(taskbarStatus(state),/任务栏设置已应用/);
  const partial=reduce(initialState(),{type:'host',message:taskbarMessage({revision:3,loadStatus:'loaded',enabled:true,running:true,
    transparentTaskbar:true,autoHideTaskbar:true,hideBehavior:'fully-hidden',effectStatus:'pending',taskbarType:'hidden',
    hideApplied:true,effectiveAutoHide:true,fullyHidden:true})});
  assert.equal(partial.taskbar.taskbarType,'hidden');
  assert.match(taskbarStatus(partial),/完全隐藏已应用/);
  assert.equal(validHostMessage(taskbarMessage({taskbarType:'invalid'})),false);
});

test('taskbar reload, timeout and hiding have independent truthful notices',()=>{
  for(const [error,detail] of [['core-restart-required',/重启 Windows/],['core-attach-timeout',/0x80070102/],['core-failure',/已停止自动重试/]]) {
    const state=reduce(initialState(),{type:'host',message:taskbarMessage({revision:1,enabled:true,running:false,
      loadStatus:'loaded',error,autoHideTaskbar:true,hideApplied:true,effectiveAutoHide:true})});
    assert.equal(state.taskbarStatus,'error');
    assert.match(taskbarStatus(state),detail);
    assert.match(taskbarStatus(state),/隐藏已应用/);
    assert.doesNotMatch(taskbarStatus(state),/任务栏设置已应用/);
  }
  const demand=reduce(initialState(),{type:'host',message:taskbarMessage({revision:1,running:true,
    autoHideDemand:true,hideApplied:true,effectiveAutoHide:true})});
  assert.equal(demand.taskbarStatus,'idle','Dock demand does not look like a service refusing to stop');
  assert.match(taskbarStatus(demand),/Dock 请求的任务栏自动隐藏已应用/);
  let state=reduce(initialState(),{type:'request',scope:'taskbar'});
  state=reduce(state,{type:'host',message:taskbarMessage({revision:1,loadStatus:'loaded',enabled:true,running:true,
    transparentTaskbar:false,autoHideTaskbar:true,hideApplied:false})});
  assert.notEqual(state.taskbarStatus,'applied');
  assert.match(taskbarStatus(state),/等待任务栏隐藏效果确认/);
});

test('retired minimize state and navigation messages are rejected',()=>{
  const legacy={version:1,type:'minimize-state',enabled:false,running:false,durationMs:450,
    restore:true,launch:false,multiMonitor:false,unhideTaskbar:true,unhideDurationMs:450,
    engine:'modern',x64:false,x86:false,hosts:0,hooks:0,workers:0,entries:0,pendingCleanup:0,systemError:0,
    error:'',loadStatus:'fresh',result:'snapshot',saved:false};
  assert.equal(validHostMessage(legacy),false);
  assert.equal(validHostMessage({version:1,type:'navigate',page:'minimize'}),false);
  const state=initialState();
  assert.equal(Object.hasOwn(state,'minimize'),false);
  assert.equal(Object.hasOwn(state,'minimizeStatus'),false);
  assert.equal(reduce(state,{type:'navigate',view:'minimize'}),state);
  assert.equal(reduce(state,{type:'host',message:legacy}),state);
});

test('pages preserve source controls and report recovery without success notices',()=>{
  const initial=initialState(),taskbarHtml=taskbarPage(initial);
  assert.match(taskbarHtml,/data-settings-scope="taskbar"/);
  assert.match(taskbarHtml,/任务栏透明化/);assert.match(taskbarHtml,/自动隐藏任务栏/);
  for(const fields of [{error:'core-start'},{pendingRecovery:true},{enabled:true}]) {
    const state=reduce(reduce(initial,{type:'request',scope:'taskbar'}),
      {type:'host',message:taskbarMessage({revision:1,loadStatus:'loaded',...fields})});
    assert.doesNotMatch(taskbarStatus(state),/已应用|已保存|保存成功/);
    assert.equal(taskbarNotice(state,{hasInlineStatus:true}),null);
  }
});

test('source defaults and direct taskbar route are represented without optimistic enable',()=>{
  let state=initialState();
  assert.ok(state.taskbar);
  assert.deepEqual([state.taskbar.enabled,state.taskbar.transparentTaskbar,state.taskbar.autoHideTaskbar],[false,true,false]);
  const reset=reduce({...state,taskbar:{...state.taskbar,enabled:true,autoHideTaskbar:true}},
    {type:'request',scope:'taskbar',key:'reset'});
  assert.deepEqual(reset.taskbarPending,{transparentTaskbar:true,autoHideTaskbar:false,hideBehavior:'auto-hide'});
  assert.equal(reset.taskbar.enabled,true,'reset preserves the confirmed enable state');
  assert.equal(reduce(state,{type:'navigate',view:'taskbar'}).view,'taskbar');
  const pending=reduce(state,{type:'request',scope:'taskbar'});
  assert.equal(pending.taskbar.enabled,false);
  assert.equal(pending.taskbarStatus,'saving');
  assert.match(card({id:'taskbar',title:'taskbar',toggle:true},pending),/data-action="taskbar-toggle" disabled/);
  assert.equal(reduce(state,{type:'unavailable',scope:'all'}).taskbarStatus,'unavailable');
});

test('taskbar waits for a newer settled revision and holds confirmed preferences while applying',()=>{
  let state=reduce(initialState(),{type:'host',message:taskbarMessage({revision:3})});
  state=reduce(state,{type:'request',scope:'taskbar'});
  state=reduce(state,{type:'host',message:taskbarMessage({revision:3})});
  assert.equal(state.taskbarStatus,'saving','old snapshot cannot acknowledge a new request');
  state=reduce(state,{type:'host',message:taskbarMessage({revision:3,applying:true,enabled:true})});
  assert.equal(state.taskbarStatus,'saving');
  assert.equal(state.taskbar.enabled,false,'requested preferences are not evidence of application');
  state=reduce(state,{type:'host',message:taskbarMessage({revision:4,enabled:true,running:true,effectStatus:'applied',loadStatus:'loaded'})});
  assert.equal(state.taskbarStatus,'applied');
  assert.equal(state.taskbar.enabled,true);
  const stale=reduce(state,{type:'host',message:taskbarMessage({revision:2,error:'save'})});
  assert.equal(stale,state,'late older snapshots cannot overwrite the current state');
});

test('taskbar startup restore shows the host preferences while it is still applying',()=>{
  let state=reduce(initialState(),{type:'host',message:taskbarMessage({revision:1,applying:true,enabled:true,loadStatus:'loaded'})});
  assert.equal(state.taskbar.enabled,true,'an enabled feature being restored is not shown as off');
  assert.equal(state.taskbarStatus,'saving');
  assert.match(card({id:'taskbar',title:'任务栏透明化',toggle:true},state),/aria-checked="true"/);
  state=reduce(state,{type:'host',message:taskbarMessage({revision:2,enabled:true,running:true,loadStatus:'loaded'})});
  assert.equal(state.taskbarStatus,'idle');
  assert.equal(state.taskbar.enabled,true);
});

test('taskbar toggles respond immediately while confirmation and failures stay truthful',()=>{
  const settled=reduce(initialState(),{type:'host',message:taskbarMessage({revision:8,loadStatus:'loaded'})});
  let state=reduce(settled,{type:'request',scope:'taskbar',key:'enabled',value:true});
  const assertRequested=()=>{
    assert.equal(state.taskbar.enabled,false,'confirmed state must remain separate from requested state');
    assert.equal(state.taskbarStatus,'saving');
    assert.match(card({id:'taskbar',title:'任务栏透明化',toggle:true},state),/aria-checked="true"[^>]*data-action="taskbar-toggle" disabled/);
    assert.doesNotMatch(taskbarPage(state),/data-action="taskbar-toggle"/);
    assert.match(taskbarPage(state),/data-action="taskbar-transparent" disabled/);
    assert.match(taskbarPage(state),/data-action="taskbar-autoHide" disabled/);
    assert.equal(taskbarStatus(state),'');
    assert.doesNotMatch(taskbarStatus(state),/已应用|已保存/);
  };
  assertRequested();
  state=reduce(state,{type:'host',message:taskbarMessage({revision:8,loadStatus:'loaded'})});
  assertRequested();
  state=reduce(state,{type:'host',message:taskbarMessage({revision:8,applying:true,enabled:true})});
  assertRequested();
  state=reduce(state,{type:'host',message:taskbarMessage({revision:9,error:'core-start',loadStatus:'loaded'})});
  assert.equal(state.taskbarStatus,'error');
  assert.match(card({id:'taskbar',title:'任务栏透明化',toggle:true},state),/aria-checked="false"/);
  assert.match(taskbarStatus(state),/启动失败/);
  state=reduce(settled,{type:'request',scope:'taskbar',key:'enabled',value:true});
  state=reduce(state,{type:'unavailable',scope:'taskbar'});
  assert.match(card({id:'taskbar',title:'任务栏透明化',toggle:true},state),/aria-checked="false"/);
  state=reduce(settled,{type:'request',scope:'taskbar',key:'enabled',value:true});
  state=reduce(state,{type:'host',message:taskbarMessage({revision:9,enabled:true,running:true,loadStatus:'loaded'})});
  state=reduce(state,{type:'request',scope:'taskbar',key:'enabled',value:false});
  assert.match(card({id:'taskbar',title:'任务栏透明化',toggle:true},state),/aria-checked="false"/);
  assert.equal(state.taskbar.enabled,true,'shutdown is not confirmed before the host reply');
  state=reduce(state,{type:'host',message:taskbarMessage({revision:10,loadStatus:'loaded'})});
  assert.equal(state.taskbarStatus,'applied');
  assert.equal(state.taskbar.enabled,false);
});

test('taskbar failures, unfinished recovery and stopped runtime cannot produce success',()=>{
  for(const fields of [
    {error:'save'},{error:'cancelled'},{pendingRecovery:true},{loadStatus:'failed'},
    {enabled:true,running:false},{enabled:false,running:true},
  ]) {
    let state=reduce(initialState(),{type:'request',scope:'taskbar'});
    state=reduce(state,{type:'host',message:taskbarMessage({revision:1,loadStatus:'loaded',...fields})});
    assert.equal(state.taskbarStatus,'error',JSON.stringify(fields));
  }
  let state=reduce(initialState(),{type:'request',scope:'taskbar'});
  state=reduce(state,{type:'host',message:taskbarMessage({applying:true,error:'core-start'})});
  assert.equal(state.taskbarStatus,'saving','operation is still running');
  state=reduce(state,{type:'host',message:taskbarMessage({revision:1,error:'core-start'})});
  assert.equal(state.taskbarStatus,'error');
});

test('taskbar status only mentions restoring when the feature is off',async()=>{
  const {taskbarStatus}=await import('../taskbar.js');
  const base={...initialState(),taskbarStatus:'idle',taskbarLoadStatus:'loaded'};
  const on={...base,taskbarError:'apply-auto-hide',taskbar:{...base.taskbar,enabled:true,running:false,pendingRecovery:true}};
  assert.doesNotMatch(taskbarStatus(on),/尚未完全恢复/);
  assert.match(taskbarStatus(on),/自动隐藏/);
  const off={...base,taskbarError:'',taskbar:{...base.taskbar,enabled:false,running:false,pendingRecovery:true}};
  assert.match(taskbarStatus(off),/尚未完全恢复/);
});
