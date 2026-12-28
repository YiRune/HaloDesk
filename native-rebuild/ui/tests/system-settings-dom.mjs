// 通过 LUME_JSDOM_PATH 或首个参数加载既有 jsdom 依赖，不随产品发布。
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {installStartupBrowserApis} from './startup-dom.mjs';
const {JSDOM}=createRequire(import.meta.url)(process.env.LUME_JSDOM_PATH || process.argv[2]);
const dom=new JSDOM('<div id="app"><header id="titlebar"></header><main id="content"></main><div id="notice" hidden></div></div>',
  {url:'https://lume.local/',pretendToBeVisual:true});
globalThis.window=dom.window;
globalThis.document=dom.window.document;
const finishStartup=installStartupBrowserApis(dom.window);
globalThis.matchMedia=()=>({matches:true});
const callbacks=new Set(),commands=[];
window.chrome={webview:{
  addEventListener:(_,fn)=>callbacks.add(fn),removeEventListener:(_,fn)=>callbacks.delete(fn),
  postMessage:value=>commands.push(value),
}};
const receive=data=>callbacks.forEach(fn=>fn({data}));
const taskbar=(fields={})=>receive({
  version:1,type:'taskbar-state',enabled:false,running:false,transparentTaskbar:true,autoHideTaskbar:true,hideBehavior:'auto-hide',
  applying:false,pendingRecovery:false,taskbars:0,mode:'classic',error:'',loadStatus:'loaded',revision:0,...fields,
});
const find=selector=>{
  const element=document.querySelector(selector);
  assert.ok(element,`Expected settings control ${selector}`);return element;
};
const click=selector=>find(selector).click();
const status=()=>find('.status').textContent;
try {
  await import('../app.js?system-settings-dom');
  await finishStartup(commands);
  taskbar();
  click('.hd-nav [data-workspace="beauty"]');
  const taskbarToggle=find('.hd-card [data-action="taskbar-toggle"]');
  taskbarToggle.focus();taskbarToggle.click();
  assert.equal(commands.at(-1),'v1|taskbar|enabled|true');
  assert.equal(taskbarToggle.getAttribute('aria-checked'),'true','requested position responds in the same event');
  assert.equal(taskbarToggle.getAttribute('aria-busy'),'true');
  assert.equal(taskbarToggle.getAttribute('aria-disabled'),'true');
  assert.equal(document.activeElement,taskbarToggle,'pending must retain the focused switch');
  const count=commands.length;taskbarToggle.click();assert.equal(commands.length,count,'pending switch cannot submit twice');
  taskbar({applying:true,enabled:true});
  assert.equal(taskbarToggle.getAttribute('aria-checked'),'true','applying snapshot preserves immediate feedback');
  assert.equal(document.activeElement,taskbarToggle);
  taskbar();
  assert.equal(taskbarToggle.getAttribute('aria-disabled'),'true','old snapshot does not complete the operation');
  taskbar({revision:1,enabled:true,running:true,effectStatus:'applied',hideApplied:true,effectiveAutoHide:true});
  assert.equal(taskbarToggle.getAttribute('aria-checked'),'true');
  assert.equal(taskbarToggle.getAttribute('aria-disabled'),'false');
  assert.equal(document.activeElement,taskbarToggle);
  click('[data-open="taskbar"]');
  assert.ok(find('[data-settings-scope="taskbar"]'));
  assert.equal(document.querySelector('[data-action="taskbar-toggle"]'),null);
  assert.match(status(),/已应用/);
  const beforeBlocked=commands.length;
  const autoHide=find('[data-action="taskbar-autoHide"]');
  autoHide.focus();autoHide.click();
  assert.equal(commands.length,beforeBlocked,'transparency blocks hiding change without sending command');
  assert.equal(autoHide.getAttribute('aria-checked'),'true');
  assert.ok(document.querySelector('[data-taskbar-transparency-prompt]'));
  window.dispatchEvent(new window.KeyboardEvent('keydown',{key:'Escape',bubbles:true,cancelable:true}));
  assert.equal(document.querySelector('[data-taskbar-transparency-prompt]'),null);
  assert.equal(document.activeElement,autoHide);
  click('[data-action="taskbar-transparent"]');
  assert.equal(commands.at(-1),'v1|taskbar|transparent|false');
  assert.match(status(),/正在关闭任务栏透明化/);
  taskbar({revision:2,enabled:true,running:true,transparentTaskbar:false,effectStatus:'inactive',hideApplied:true,effectiveAutoHide:true});
  click('[data-action="taskbar-autoHide"]');
  assert.equal(commands.at(-1),'v1|taskbar|autoHide|false');
  assert.match(status(),/正在关闭任务栏隐藏/);
  assert.equal(find('.status').hidden,false);
  assert.doesNotMatch(status(),/已应用/);
  assert.equal(find('[data-action="taskbar-autoHide"]').getAttribute('aria-checked'),'false');
  taskbar({revision:3,enabled:true,transparentTaskbar:false,error:'apply-auto-hide',pendingRecovery:true});
  assert.equal(find('[data-action="taskbar-autoHide"]').getAttribute('aria-checked'),'true','failure restores the actual preference');
  assert.match(status(),/自动隐藏/);
  assert.doesNotMatch(status(),/尚未完全恢复/);
  assert.equal(find('.status').getAttribute('role'),'alert');
  assert.doesNotMatch(status(),/已应用|保存成功/);
  click('[data-action="taskbar-transparent"]');
  assert.equal(commands.at(-1),'v1|taskbar|transparent|true');
  taskbar({revision:4,enabled:true,running:true,transparentTaskbar:true,effectStatus:'applied',hideApplied:true,effectiveAutoHide:true});
  const resetBtn=find('[data-action="taskbar-reset"]');
  const beforeResetBlocked=commands.length;
  resetBtn.focus();resetBtn.click();
  assert.equal(commands.length,beforeResetBlocked,'blocked reset must not send command while transparent + hiding');
  assert.ok(document.querySelector('[data-taskbar-transparency-prompt]'));
  window.dispatchEvent(new window.KeyboardEvent('keydown',{key:'Escape',bubbles:true,cancelable:true}));
  assert.equal(document.querySelector('[data-taskbar-transparency-prompt]'),null);
  assert.equal(document.activeElement,resetBtn);
  click('[data-action="taskbar-transparent"]');
  assert.equal(commands.at(-1),'v1|taskbar|transparent|false');
  taskbar({revision:5,enabled:true,running:true,transparentTaskbar:false,effectStatus:'inactive',hideApplied:true,effectiveAutoHide:true});
  click('[data-action="taskbar-reset"]');assert.equal(commands.at(-1),'v1|taskbar|reset');
  assert.match(status(),/暂不开启透明化/);
  assert.equal(find('[data-action="taskbar-transparent"]').getAttribute('aria-checked'),'false');
  taskbar({revision:6,enabled:true,running:true,transparentTaskbar:false,autoHideTaskbar:false,hideBehavior:'auto-hide',effectStatus:'inactive',hideApplied:false,effectiveAutoHide:false});
  assert.match(status(),/任务栏透明化保持关闭/);
  // Resetting when hiding is already default is allowed without blocking.
  click('[data-action="taskbar-reset"]');assert.equal(commands.at(-1),'v1|taskbar|reset');
  taskbar({revision:7,enabled:true,running:true,transparentTaskbar:true,autoHideTaskbar:false,hideBehavior:'auto-hide',effectStatus:'applied',hideApplied:false,effectiveAutoHide:false});
  click('[data-action="toggle-settings-info"]');
  assert.equal(find('[data-settings-info]').hidden,false);
  assert.ok(find('[data-settings-info]').textContent.trim());
  click('[data-action="toggle-settings-info"]');
  assert.equal(find('[data-settings-info]').hidden,true);
  receive({version:1,type:'navigate',page:'taskbar'});
  assert.ok(find('[data-action="taskbar-transparent"]'));
  click('[data-action="back"]');
  assert.ok(find('[data-open="taskbar"]'));
  click('[data-action="taskbar-toggle"]');
  taskbar({revision:8,enabled:false,pendingRecovery:true,error:'recovery'});
  assert.match(find('#notice').textContent,/恢复/);
  assert.doesNotMatch(find('#notice').textContent,/已应用|保存成功/);
  console.log('系统设置 DOM 回归通过：卡片启停、准确命令、异步确认、真实失败、草稿与焦点保留、重复输入阻断和重置返回。');
} finally {
  window.dispatchEvent(new window.Event('beforeunload'));
  assert.equal(callbacks.size,0);
  dom.window.close();
}
