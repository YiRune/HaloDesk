import {escapeHTML as h,toggle} from './dom.js';
import {settingsFrame,settingsGroup,settingsSelect,syncSettingsSelect,syncSettingsControlBusy,settingsReset} from './settings-frame.js';
import {taskbarDisplayedPreferences} from './state.js';
import {taskbarHidingBlockedByTransparency,taskbarResetBlockedByTransparency} from './system-feature-state.js';
import {t} from './localization.js';

const errors=()=>({
  load:t('任务栏配置读取失败，尚未应用设置','Could not load taskbar settings. Settings have not been applied.'),
  save:t('任务栏设置保存失败，尚未确认应用结果','Could not save taskbar settings. Application is not confirmed.'),
  busy:t('任务栏服务正在处理其他请求，请稍后重试','The taskbar service is busy. Please try again later.'),
  unsupported:t('当前系统不支持此任务栏透明效果','Taskbar transparency is not supported on this system.'),
  'missing-payload':t('任务栏透明组件缺失，请检查安装文件','The taskbar transparency component is missing. Check the installation files.'),
  'payload-integrity':t('任务栏透明组件校验失败，请修复安装文件','Taskbar component verification failed. Repair the installation files.'),
  conflict:t('其他任务栏工具正在占用任务栏，请关闭冲突工具后重试','Another tool is controlling the taskbar. Close it and try again.'),
  discover:t('尚未找到 Windows 任务栏，正在等待桌面就绪','Windows taskbar not found. Waiting for the desktop.'),
  'read-appearance':t('无法读取任务栏原始外观，尚未应用透明效果','Could not read the original taskbar appearance. Transparency has not been applied.'),
  'apply-appearance':t('任务栏透明效果应用失败，请重试','Could not apply taskbar transparency. Please try again.'),
  'read-auto-hide':t('无法读取任务栏自动隐藏状态，请重试','Could not read the taskbar auto-hide state. Please try again.'),
  'apply-auto-hide':t('任务栏自动隐藏设置应用失败，请重试','Could not apply taskbar auto-hide. Please try again.'),
  'read-visibility':t('无法读取任务栏原始显示状态，尚未完全隐藏','Could not read the original taskbar visibility. Complete hiding has not been applied.'),
  'apply-visibility':t('任务栏完全隐藏失败，请重试','Could not completely hide the taskbar. Please try again.'),
  'core-start':t('任务栏透明服务启动失败，请检查安装文件','Could not start the taskbar transparency service. Check the installation files.'),
  'framework-install':t('任务栏所需的 Windows 框架安装失败，请重新启用功能；若仍失败，请导出问题反馈报告','Could not install the Windows frameworks required by the taskbar. Enable the feature again; if it still fails, export a diagnostic report.'),
  'core-exited':t('任务栏透明服务意外退出，效果尚未恢复','The taskbar transparency service exited unexpectedly. Appearance has not been restored.'),
  'core-access-denied':t('任务栏透明服务接入系统任务栏时被拒绝访问（0x80070005），已停止自动重试，请导出问题反馈报告','The taskbar transparency service was denied access to the Windows taskbar (0x80070005). Automatic retries have stopped. Export a diagnostic report.'),
  'core-restart-required':t('任务栏接入模块需要重新加载，已停止自动重试。请保存工作后重启 Windows，再启动当前版本的 HaloDesk','The taskbar integration module must be reloaded. Automatic retries have stopped. Save your work and restart Windows, then start the current HaloDesk version.'),
  'core-attach-timeout':t('任务栏接入系统 XAML 超时（0x80070102），已停止自动重试，请导出问题反馈报告','Connecting to the Windows taskbar XAML timed out (0x80070102). Automatic retries have stopped. Export a diagnostic report.'),
  'core-failure':t('任务栏透明服务运行失败，已停止自动重试；请重新启用功能后再试','The taskbar transparency service failed. Automatic retries have stopped; enable the feature again to retry.'),
  'core-effect-unconfirmed':t('任务栏服务正在运行，但尚未确认背景透明效果，请导出问题反馈报告','The taskbar service is running, but background transparency is not confirmed. Export a diagnostic report.'),
  'core-stop':t('任务栏透明服务尚未停止，请再次关闭功能重试','The taskbar transparency service has not stopped. Try disabling it again.'),
  cancelled:t('任务栏操作已取消，尚未确认应用结果','Taskbar operation cancelled. Application is not confirmed.'),
  recovery:t('原任务栏设置尚未完全恢复，请再次关闭功能重试','Original taskbar settings are not fully restored. Try disabling the feature again.'),
  watch:t('任务栏状态监听失败，请重新启用功能','Could not monitor taskbar state. Enable the feature again.'),
  'system-effects-disabled':t('当前运行模式未允许修改系统任务栏','The current mode does not allow changes to the system taskbar.'),
  runtime:t('任务栏服务启动失败，请重新启用功能','Could not start the taskbar service. Enable the feature again.'),
});
export function taskbarStatus(state) {
  if(state.taskbarStatus==='loading')return t('正在读取任务栏设置...','Loading taskbar settings...');
  if(state.taskbarStatus==='unavailable')return t('桌面宿主未连接，任务栏设置未应用','Desktop host disconnected. Taskbar settings have not been applied.');
  if(state.taskbarStatus==='saving') {
    if(state.taskbarPending?.enabled===true)return t('正在启用任务栏美化...','Enabling taskbar appearance...');
    if(state.taskbarPending?.enabled===false)return t('正在关闭任务栏美化并恢复原设置...','Disabling taskbar appearance and restoring original settings...');
    if(state.taskbarPending?.transparentTaskbar===false && state.taskbarPending?.autoHideTaskbar===false && state.taskbarPending?.hideBehavior==='auto-hide')
      return t('正在恢复任务栏隐藏设置，暂不开启透明化...','Resetting taskbar hiding settings; keeping transparency off for now...');
    if(state.taskbarPending?.transparentTaskbar===false)return t('正在关闭任务栏透明化...','Turning off taskbar transparency...');
    if(state.taskbarPending?.transparentTaskbar===true)return t('正在开启任务栏透明化...','Turning on taskbar transparency...');
    if(state.taskbarPending?.autoHideTaskbar===true)return t('正在应用任务栏隐藏...','Applying taskbar hiding...');
    if(state.taskbarPending?.autoHideTaskbar===false)return t('正在关闭任务栏隐藏并等待系统响应...','Turning off taskbar hiding and waiting for Windows...');
    return t('正在应用任务栏设置...','Applying taskbar settings...');
  }
  const messages=errors();
  let message=messages[state.taskbarError] || '';
  const hiding=(state.taskbar.enabled && state.taskbar.autoHideTaskbar) || state.taskbar.autoHideDemand;
  const hideApplied=hiding && state.taskbar.hideApplied && state.taskbar.effectiveAutoHide;
  const hideMessage=state.taskbar.fullyHidden?t('任务栏完全隐藏已应用','Complete taskbar hiding is applied'):
    state.taskbar.autoHideDemand && !state.taskbar.autoHideTaskbar?t('Dock 请求的任务栏自动隐藏已应用','Taskbar auto-hide requested by Dock is applied'):
      t('任务栏自动隐藏已应用','Taskbar auto-hide is applied');
  if(!message && state.taskbarLoadStatus==='failed')message=messages.load;
  // "Not fully restored" only applies when the feature is off. While it is on,
  // show the actual apply failure, including failures awaiting explicit retry.
  if(state.taskbar.pendingRecovery && !state.taskbar.enabled) {
    const recovery=messages.recovery;
    return message && message!==recovery ? `${message}${t('；','; ')}${recovery}` : recovery;
  }
  if(message)return hideApplied?`${message}${t('；','; ')}${hideMessage}`:message;
  if(state.taskbar.enabled && !state.taskbar.running)return t('任务栏服务未运行，尚未应用设置，请重新启用','The taskbar service is not running. Settings have not been applied. Enable it again.');
  if(!state.taskbar.enabled && state.taskbar.running && !state.taskbar.autoHideDemand)return t('任务栏服务尚未停止，请再次关闭功能重试','The taskbar service has not stopped. Try disabling it again.');
  if(state.taskbar.enabled && state.taskbar.transparentTaskbar && state.taskbar.effectStatus!=='applied') {
    const transparent=state.taskbar.effectStatus==='failed'?t('任务栏背景透明效果应用失败，请导出问题反馈报告','Taskbar background transparency failed. Export a diagnostic report.'):
      t('任务栏服务正在运行，正在等待背景透明效果确认','The taskbar service is running. Waiting for background transparency confirmation.');
    return hideApplied?`${transparent}${t('；','; ')}${hideMessage}`:transparent;
  }
  if(hiding && !hideApplied)return t('正在等待任务栏隐藏效果确认','Waiting for taskbar hiding confirmation.');
  if(hideApplied && !state.taskbar.enabled)return hideMessage;
  if(state.taskbarStatus==='applied') {
    if(state.taskbarResetKeptTransparencyOff && state.taskbar.enabled && !state.taskbar.transparentTaskbar)
      return t('已恢复默认隐藏设置；为避免同时重启透明化导致等待超时，任务栏透明化保持关闭，如需透明请手动开启。','Hiding defaults restored. Taskbar transparency stays off to avoid a startup wait; turn it on manually if needed.');
    return state.taskbar.enabled?t('任务栏设置已应用','Taskbar settings applied'):t('已关闭功能，原任务栏设置已恢复','Feature disabled. Original taskbar settings restored.');
  }
  return '';
}
export function taskbarNotice(state,{previousStatus,hasInlineStatus=false}={}) {
  if(hasInlineStatus)return null;
  if(['error','unavailable'].includes(state.taskbarStatus))return taskbarStatus(state);
  if(state.taskbarStatus==='applied' && previousStatus==='saving')return taskbarStatus(state);
  return null;
}
export function taskbarPage(state,tab='settings') {
  const p=taskbarDisplayedPreferences(state),busy=['saving','loading'].includes(state.taskbarStatus);
  const blocked=taskbarHidingBlockedByTransparency(state);
  const resetBlocked=taskbarResetBlockedByTransparency(state);
  const row=(label,action,value)=>`<div class="setting-row"><label>${label}</label>${toggle(value,label,`taskbar-${action}`,busy)}</div>`;
  const body=tab==='settings'?
    settingsGroup(row(t('任务栏透明化','Taskbar transparency'),'transparent',p.transparentTaskbar))+
    settingsGroup(row(t('自动隐藏任务栏（同步系统）','Automatically hide taskbar (synced with Windows)'),'autoHide',p.autoHideTaskbar)+
      `<div class="setting-row" data-taskbar-hide-behavior ${p.autoHideTaskbar?'':'hidden'}><label>${t('隐藏行为','Hiding behavior')}</label>${settingsSelect('taskbar-hide-behavior',t('隐藏行为','Hiding behavior'),p.hideBehavior,hideBehaviorOptions(),busy || !p.autoHideTaskbar)}</div>`)+
    `${settingsReset('taskbar-reset',busy)}`:
    `<p>${t('自动隐藏：直接调用并与 Windows 系统“自动隐藏任务栏”开关双向同步，在系统或 HaloDesk 中任一处切换都会保持一致。完全隐藏：鼠标移到边缘也不显示任务栏，退出 HaloDesk 时自动恢复可见。','Auto-hide calls and stays synced with the native Windows auto-hide taskbar setting so both sides always match. Completely hidden keeps the taskbar hidden at the edge as well and restores visibility when HaloDesk exits.')}</p><p>${t('关闭此功能或退出 Lume 时，会恢复任务栏外观与完全隐藏前的可见性；系统级自动隐藏设置会保留你的当前选择。','Disabling the feature or exiting Lume restores taskbar appearance and visibility from complete hiding; the system auto-hide setting stays as you set it.')}</p><p>${t('恢复默认会关闭自动隐藏并将隐藏行为恢复为自动隐藏，保留当前功能启用状态；若在关闭透明化后重置且会改变隐藏设置，任务栏透明化会保持关闭以避免同时重启等待，其余情况下会开启透明化。','Restoring defaults turns auto-hide off, resets hiding behavior to auto-hide, and keeps the current feature enable state. If transparency is off and resetting changes hiding settings, transparency stays off to avoid a startup wait; otherwise it is turned back on.')}</p>`;
  const html=settingsFrame({title:t('任务栏美化','Taskbar appearance'),description:t('让 Windows 10 和 Windows 11 的任务栏保持透明。','Keep the Windows 10 and Windows 11 taskbar transparent.'),
    tab,body,scope:'taskbar',status:taskbarStatus(state),error:state.taskbarStatus==='error',backLabel:t('返回桌面美化','Back to desktop styles')});
  let result=html;
  if(blocked)result=result
    .replace('data-action="taskbar-autoHide"','data-action="taskbar-autoHide" data-blocked-by-transparency="true"')
    .replace('id="taskbar-hide-behavior"','id="taskbar-hide-behavior" data-blocked-by-transparency="true"');
  if(resetBlocked)result=result
    .replace('data-action="taskbar-reset"','data-action="taskbar-reset" data-blocked-by-transparency="true"');
  return result;
}
const hideBehaviorOptions=()=>[['fully-hidden',t('完全隐藏','Completely hidden')],['auto-hide',t('自动隐藏','Auto-hide')]];
export function syncTaskbarControls(root,state) {
  const busy=['saving','loading'].includes(state.taskbarStatus),p=taskbarDisplayedPreferences(state);
  const blocked=taskbarHidingBlockedByTransparency(state);
  for(const [action,value] of [['toggle',p.enabled],['transparent',p.transparentTaskbar],['autoHide',p.autoHideTaskbar]]) {
    root.querySelectorAll(`[data-action="taskbar-${action}"]`).forEach(button=>{
      button.classList.toggle('checked',value);button.setAttribute('aria-checked',String(value));
      button.setAttribute('aria-busy',String(state.taskbarStatus==='saving'));
      if(action==='autoHide'){
        if(blocked)button.setAttribute('data-blocked-by-transparency','true');
        else button.removeAttribute('data-blocked-by-transparency');
      }
      syncSettingsControlBusy(button,busy);
    });
  }
  const behaviorRow=root.querySelector('[data-taskbar-hide-behavior]');
  if(behaviorRow) {
    behaviorRow.hidden=!p.autoHideTaskbar;
    syncSettingsSelect(root,'taskbar-hide-behavior',p.hideBehavior,hideBehaviorOptions(),busy || !p.autoHideTaskbar,true);
    const trigger=root.querySelector('#taskbar-hide-behavior');
    if(trigger){
      if(blocked){
        trigger.setAttribute('data-blocked-by-transparency','true');
        const list=trigger.nextElementSibling;
        if(list)list.hidden=true;
        trigger.setAttribute('aria-expanded','false');
      } else trigger.removeAttribute('data-blocked-by-transparency');
    }
  }
  const reset=root.querySelector('[data-action="taskbar-reset"]');
  if(reset){
    if(taskbarResetBlockedByTransparency(state))reset.setAttribute('data-blocked-by-transparency','true');
    else reset.removeAttribute('data-blocked-by-transparency');
    syncSettingsControlBusy(reset,busy);
  }
  const status=root.querySelector('[data-settings-scope="taskbar"] .status');
  if(status) {
    status.textContent=taskbarStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.taskbarStatus==='error'?'alert':'status');
    status.classList.toggle('error',state.taskbarStatus==='error');
  }
}

let activeTransparencyPrompt=null;
let transparencyPromptKeyHandler=null;
let transparencyPromptRestoreFocus=null;

export function taskbarTransparencyPromptCopy() {
  return {
    title:t('无法更改隐藏设置','Cannot change hiding settings'),
    body:t('请先关闭「任务栏透明化」，再更改任务栏隐藏设置。','Turn off "Taskbar transparency" before changing taskbar hiding settings.'),
    confirm:t('知道了','OK'),
    close:t('关闭','Close'),
  };
}

export function closeTaskbarTransparencyPrompt() {
  if(transparencyPromptKeyHandler){
    window.removeEventListener('keydown',transparencyPromptKeyHandler,true);
    transparencyPromptKeyHandler=null;
  }
  if(activeTransparencyPrompt){
    activeTransparencyPrompt.remove();
    activeTransparencyPrompt=null;
  }
  const target=transparencyPromptRestoreFocus;
  transparencyPromptRestoreFocus=null;
  if(target?.isConnected&&typeof target.focus==='function')target.focus();
}

export function showTaskbarTransparencyPrompt(restoreFocus=null) {
  if(typeof document==='undefined'||!document?.body)return false;
  if(activeTransparencyPrompt?.isConnected)return true;
  const copy=taskbarTransparencyPromptCopy();
  transparencyPromptRestoreFocus=restoreFocus||document.activeElement||null;
  const overlay=document.createElement('div');
  overlay.className='hd-whats-new-backdrop';
  overlay.setAttribute('role','alertdialog');
  overlay.setAttribute('aria-modal','true');
  overlay.setAttribute('aria-labelledby','taskbar-transparency-prompt-title');
  overlay.setAttribute('aria-describedby','taskbar-transparency-prompt-body');
  overlay.setAttribute('data-taskbar-transparency-prompt','');
  overlay.innerHTML=`
    <div class="hd-whats-new" style="max-width:min(440px,100%)">
      <header class="hd-whats-new__header">
        <div>
          <h2 id="taskbar-transparency-prompt-title">${h(copy.title)}</h2>
        </div>
        <button type="button" class="hd-whats-new__close" data-taskbar-prompt-close aria-label="${h(copy.close)}">×</button>
      </header>
      <div class="hd-whats-new__body">
        <p id="taskbar-transparency-prompt-body" style="margin:0;font-size:14px;line-height:1.6">${h(copy.body)}</p>
      </div>
      <footer class="hd-whats-new__footer" style="justify-content:flex-end">
        <button type="button" class="hd-whats-new__cta" data-taskbar-prompt-close data-taskbar-prompt-confirm>${h(copy.confirm)}</button>
      </footer>
    </div>
  `;
  overlay.addEventListener('click',event=>{
    if(event.target===overlay||event.target.closest('[data-taskbar-prompt-close]'))closeTaskbarTransparencyPrompt();
  });
  transparencyPromptKeyHandler=event=>{
    if(event.key==='Escape'){
      event.preventDefault();event.stopPropagation();
      closeTaskbarTransparencyPrompt();
      return;
    }
    if(event.key==='Tab'){
      const buttons=[...overlay.querySelectorAll('[data-taskbar-prompt-close]')];
      if(!buttons.length)return;
      const index=buttons.indexOf(document.activeElement);
      if(index<0||(!event.shiftKey&&index===buttons.length-1)){
        event.preventDefault();buttons[0].focus();
      } else if(event.shiftKey&&index===0){
        event.preventDefault();buttons[buttons.length-1].focus();
      }
    }
  };
  document.body.appendChild(overlay);
  activeTransparencyPrompt=overlay;
  window.addEventListener('keydown',transparencyPromptKeyHandler,true);
  overlay.querySelector('[data-taskbar-prompt-confirm]')?.focus();
  return true;
}
