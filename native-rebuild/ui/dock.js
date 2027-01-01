import {escapeHTML as h,toggle} from './dom.js';
import {settingsFrame,settingsGroup,syncSettingsControlBusy,settingsReset,validScreenNames,settingsScreenName,settingsScreenButtons,syncSettingsScreens} from './settings-frame.js';
import {glassSettingsSection} from './glass-settings.js';
import {t} from './localization.js';
import {settingsRange,syncSettingsRange} from './settings-range.js';
import {dockCategoriesSection,syncDockCategories,validDockCategories,validDockCategoryEditor} from './dock-categories.js';

function validRadialShortcut(code) {
  if(!Number.isSafeInteger(code)||code<1||code>4095)return false;
  const vk=code%256,mods=Math.floor(code/256);
  const key=[8,9,13,19,20,32,44,45,46,144,145,226].includes(vk)||
    (vk>=33&&vk<=40)||(vk>=48&&vk<=57)||(vk>=65&&vk<=90)||
    (vk>=96&&vk<=135)||(vk>=186&&vk<=192)||(vk>=219&&vk<=222);
  return key&&!((vk===9&&(mods&9))||(vk===46&&(mods&3)===3)||(vk===76&&(mods&8)));
}
const stableKeyCodes={Backspace:8,Tab:9,Enter:13,NumpadEnter:13,Pause:19,CapsLock:20,Space:32,
  PageUp:33,PageDown:34,End:35,Home:36,ArrowLeft:37,ArrowUp:38,ArrowRight:39,ArrowDown:40,
  PrintScreen:44,Insert:45,Delete:46,NumLock:144,ScrollLock:145,
  NumpadMultiply:106,NumpadAdd:107,NumpadComma:108,NumpadSubtract:109,NumpadDecimal:110,NumpadDivide:111};
const asciiKeyCodes={' ':32,';':186,':':186,'=':187,'+':187,',':188,'<':188,'-':189,'_':189,
  '.':190,'>':190,'/':191,'?':191,'`':192,'~':192,'[':219,'{':219,'\\':220,'|':220,
  ']':221,'}':221,"'":222,'"':222};
function virtualKey(event) {
  if(Number.isInteger(event.keyCode)&&event.keyCode>0&&event.keyCode<=255)return event.keyCode;
  if(typeof event.key==='string'&&/^[a-z0-9]$/i.test(event.key))return event.key.toUpperCase().charCodeAt(0);
  if(Object.hasOwn(asciiKeyCodes,event.key))return asciiKeyCodes[event.key];
  if(Object.hasOwn(stableKeyCodes,event.key))return stableKeyCodes[event.key];
  if(Object.hasOwn(stableKeyCodes,event.code))return stableKeyCodes[event.code];
  if(/^Numpad[0-9]$/.test(event.code))return 96+Number(event.code.at(-1));
  if(/^F(?:[1-9]|1[0-9]|2[0-4])$/.test(event.code))return 111+Number(event.code.slice(1));
  return null;
}
const invalidKeyEvent=event=>event.isComposing||[229,231].includes(event.keyCode)||
  ['Escape','Process','Unidentified','Dead'].includes(event.key);
function shortcutFromEvent(event) {
  if(invalidKeyEvent(event)||event.repeat)return null;
  const vk=virtualKey(event);
  if(vk===null)return null;
  const mods=(event.altKey?1:0)+(event.ctrlKey?2:0)+(event.shiftKey?4:0)+(event.metaKey?8:0);
  const code=vk+mods*256;
  return validRadialShortcut(code)?code:null;
}
function shortcutLabel(code) {
  const vk=code%256,mods=Math.floor(code/256);
  const labels={8:'Backspace',9:'Tab',13:'Enter',19:'Pause',20:'Caps Lock',32:t('空格','Space'),
    33:'Page Up',34:'Page Down',35:'End',36:'Home',37:'Left',38:'Up',39:'Right',40:'Down',
    44:'Print Screen',45:'Insert',46:'Delete',144:'Num Lock',145:'Scroll Lock',
    106:'Num *',107:'Num +',108:'Num ,',109:'Num -',110:'Num .',111:'Num /',
    186:';',187:'=',188:',',189:'-',190:'.',191:'/',192:'`',219:'[',220:'\\',221:']',222:"'",226:'\\'};
  const key=labels[vk]||((vk>=48&&vk<=57)||(vk>=65&&vk<=90)?String.fromCharCode(vk):
    vk>=96&&vk<=105?`Num ${vk-96}`:vk>=112&&vk<=135?`F${vk-111}`:'');
  return [mods&2?'Ctrl':'',mods&1?'Alt':'',mods&4?'Shift':'',mods&8?'Win':'',key].filter(Boolean).join(' + ');
}

// The control center at the Dock's right end (protocol key "systemTray"), paired with dock::SystemTrayAvailable.
const systemTrayAvailable=true;

const materials=()=>[['liquid-glass',t('液态玻璃','Liquid glass')],['frosted-glass',t('磨砂玻璃','Frosted glass')],['acrylic',t('亚克力材质','Acrylic')],['none',t('无材质','No material')]];
export const dockReflectionDefaults={reflectionRatio:50,reflectionTransparency:50};
export const dockBounceDefault=1;
export const validDockBounce=value=>inRange(value,0,2);
const bounceOptions=()=>[[0,t('无','None')],[1,t('小','Low')],[2,t('大','High')]];
export const dockSummonShortcutDefault=2093;
export const dockSummonModeDefault='shortcut';
export const validDockSummonMode=mode=>mode==='shortcut'||mode==='edge';
export const dockIconScales=Array.from({length:71},(_,index)=>50+index);
export const dockPositions=Array.from({length:101},(_,index)=>index);
export const dockPositionOffsets=Array.from({length:51},(_,index)=>index);
export const dockBottomOffsets=Array.from({length:161},(_,index)=>index);
export const dockIconSpacings=Array.from({length:21},(_,index)=>4+index);
const busy=state=>['loading','saving'].includes(state.dockStatus);
const count=value=>Number.isSafeInteger(value)&&value>=0&&value<=1000;
const rangeControl=(id,label,value,min,max,unit,disabled)=>{
  const key={'dock-icon-scale':'iconScale','dock-bottom-offset':'bottomOffset','dock-icon-spacing':'iconSpacing',
    'dock-reflection-ratio':'reflectionRatio','dock-reflection-transparency':'reflectionTransparency',
    'dock-position-offset':'positionOffset','dock-launchpad-scale':'launchpadScale','dock-launchpad-icon-scale':'launchpadIconScale'}[id];
  return settingsRange(id,label,Number(value),min,max,unit,disabled,'dock',key);
};
const inRange=(value,min,max)=>Number.isInteger(value)&&value>=min&&value<=max;

export function validDockState(message) {
  const keys=['version','type','enabled','running','material','reflection','systemTray',
    'iconScale','position','bottomOffset','iconSpacing','pinned','added',
    'materialStatus','loadStatus','error','result','saved'];
  const optional=['screen','screenCount','screenNames','reflectionRatio','reflectionTransparency','showRunning','runningPreview','showStartMenu','startMenuAction','bounce','launchpadEnabled','categoriesEnabled','categories','categoryEditor','edge','showNotificationArea','nativeSystemPanel','nativeSystemTray','embedTrayInControlCenter','minimizeAnimation','minimizeToDock','showStatusCapsule','showStatusUsage','showStatusNetwork','showStatusVolume','showStatusBattery','showStatusBatteryPercent','showImeIndicator','showImeBadge','showTrayBadge','showClock','showStatusDate','showClockBadge','topmost','summonEnabled','summonMode','summonShortcutCode','summonHotkeyRegistered','visibleItems','layersVisible','missingIcons','iconCachePaths','launchpadScale','launchpadIconScale','launchpadMaximized','launchpadTheme','launchpadRemoved','positionMode','positionOffset'];
  return !!message&&typeof message==='object'&&!Array.isArray(message)&&
    keys.every(key=>Object.hasOwn(message,key))&&Object.keys(message).every(key=>keys.includes(key)||optional.includes(key))&&
    message.version===1&&message.type==='dock-state'&&
    ['enabled','running','saved','reflection','systemTray'].every(key=>typeof message[key]==='boolean')&&
    (!Object.hasOwn(message,'showNotificationArea')||typeof message.showNotificationArea==='boolean')&&
    (!Object.hasOwn(message,'nativeSystemPanel')||typeof message.nativeSystemPanel==='boolean')&&
    (!Object.hasOwn(message,'nativeSystemTray')||typeof message.nativeSystemTray==='boolean')&&
    (!Object.hasOwn(message,'embedTrayInControlCenter')||typeof message.embedTrayInControlCenter==='boolean')&&
    (!Object.hasOwn(message,'minimizeAnimation')||typeof message.minimizeAnimation==='boolean')&&
    (!Object.hasOwn(message,'minimizeToDock')||typeof message.minimizeToDock==='boolean')&&
    (!Object.hasOwn(message,'showStatusCapsule')||typeof message.showStatusCapsule==='boolean')&&
    (!Object.hasOwn(message,'showStatusUsage')||typeof message.showStatusUsage==='boolean')&&
    (!Object.hasOwn(message,'showStatusNetwork')||typeof message.showStatusNetwork==='boolean')&&
    (!Object.hasOwn(message,'showStatusVolume')||typeof message.showStatusVolume==='boolean')&&
    (!Object.hasOwn(message,'showStatusBattery')||typeof message.showStatusBattery==='boolean')&&
    (!Object.hasOwn(message,'showStatusBatteryPercent')||typeof message.showStatusBatteryPercent==='boolean')&&
    (!Object.hasOwn(message,'showImeIndicator')||typeof message.showImeIndicator==='boolean')&&
    (!Object.hasOwn(message,'showImeBadge')||typeof message.showImeBadge==='boolean')&&
    (!Object.hasOwn(message,'showTrayBadge')||typeof message.showTrayBadge==='boolean')&&
    (!Object.hasOwn(message,'showClock')||typeof message.showClock==='boolean')&&
    (!Object.hasOwn(message,'showStatusDate')||typeof message.showStatusDate==='boolean')&&
    (!Object.hasOwn(message,'showClockBadge')||typeof message.showClockBadge==='boolean')&&
    (!Object.hasOwn(message,'startMenuAction')||['smooth','launchpad','windows'].includes(message.startMenuAction))&&
    (!Object.hasOwn(message,'bounce')||validDockBounce(message.bounce))&&
    (!Object.hasOwn(message,'topmost')||typeof message.topmost==='boolean')&&
    (message.screen===undefined||inRange(message.screen,0,64))&&
    (message.screenCount===undefined||inRange(message.screenCount,0,64))&&
    (!Object.hasOwn(message,'screenNames')||validScreenNames(message.screenNames,message.screenCount))&&
    ['reflectionRatio','reflectionTransparency'].every(key=>!Object.hasOwn(message,key)||inRange(message[key],0,100))&&
    (!Object.hasOwn(message,'summonEnabled')||typeof message.summonEnabled==='boolean')&&
    (!Object.hasOwn(message,'summonMode')||validDockSummonMode(message.summonMode))&&
    (!Object.hasOwn(message,'summonHotkeyRegistered')||typeof message.summonHotkeyRegistered==='boolean')&&
    (message.summonShortcutCode===undefined||validDockSummonShortcut(message.summonShortcutCode))&&
    (message.positionMode===undefined||['center','left','right'].includes(message.positionMode))&&
    (message.positionOffset===undefined||inRange(message.positionOffset,0,50))&&
    (!Object.hasOwn(message,'showRunning')||typeof message.showRunning==='boolean')&&
    (!Object.hasOwn(message,'runningPreview')||typeof message.runningPreview==='boolean')&&
    (!Object.hasOwn(message,'launchpadEnabled')||typeof message.launchpadEnabled==='boolean')&&
    (!Object.hasOwn(message,'categoriesEnabled')||typeof message.categoriesEnabled==='boolean')&&
    (!Object.hasOwn(message,'categories')||validDockCategories(message.categories))&&
    (!Object.hasOwn(message,'categoryEditor')||validDockCategoryEditor(message.categoryEditor))&&
    (!Object.hasOwn(message,'showStartMenu')||typeof message.showStartMenu==='boolean')&&
    (!Object.hasOwn(message,'edge')||['top','bottom','left','right'].includes(message.edge))&&
    ['liquid-glass','frosted-glass','acrylic','none'].includes(message.material)&&inRange(message.iconScale,50,120)&&
    (message.launchpadScale===undefined||inRange(message.launchpadScale,60,140))&&
    (message.launchpadIconScale===undefined||inRange(message.launchpadIconScale,50,120))&&
    (message.launchpadMaximized===undefined||typeof message.launchpadMaximized==='boolean')&&
    (message.launchpadTheme===undefined||['dark','transparent'].includes(message.launchpadTheme))&&
    (message.launchpadRemoved===undefined||count(message.launchpadRemoved))&&
    inRange(message.position,0,100)&&inRange(message.bottomOffset,0,160)&&inRange(message.iconSpacing,4,24)&&
    count(message.pinned)&&count(message.added)&&
    (message.visibleItems===undefined||count(message.visibleItems)) &&
    (message.layersVisible===undefined||typeof message.layersVisible==='boolean') &&
    (message.missingIcons===undefined||count(message.missingIcons)) &&
    (message.iconCachePaths===undefined||inRange(message.iconCachePaths,0,256)) &&
    ['inactive','native-ready','native-starting','transparent-fallback'].includes(message.materialStatus)&&
    ['fresh','loaded','recovered','failed'].includes(message.loadStatus)&&
    ['','screen','runtime','save','rollback','launchpad','collection-popup','limit','category','animation'].includes(message.error)&&['snapshot','applied'].includes(message.result)&&
    (!message.saved||(message.result==='applied'&&message.error===''&&message.loadStatus==='loaded'));
}

export function validDockSummonShortcut(code) {
  if(code===0)return true;
  if(!validRadialShortcut(code))return false;
  const modifiers=Math.floor(code/256),control=!!(modifiers&2),alt=!!(modifiers&1),win=!!(modifiers&8);
  const key=code%256;
  return (control||alt||win)&&key!==123&&!(win&&[68,69,76,82].includes(key))&&
    !(win&&key===9)&&!(alt&&key===115)&&!(control&&!!(modifiers&4)&&key===27);
}

export function dockSummonShortcutFromEvent(event) {
  const code=shortcutFromEvent(event);
  return code!==null&&validDockSummonShortcut(code)?code:null;
}

const summonLabel=code=>shortcutLabel(code)||t('点击设置快捷键','Click to set shortcut');
const usesSummonShortcut=dock=>dock.summonEnabled;
const summonConflict=state=>state.dock.enabled&&usesSummonShortcut(state.dock)&&state.dock.summonShortcutCode&&
  !busy(state)&&state.dock.summonHotkeyRegistered===false?t('快捷键不可用，请换一组','Shortcut unavailable. Choose another.') : '';
function summonShortcutRow(state){
  const {summonShortcutCode:code}=state.dock, visible=usesSummonShortcut(state.dock), disabled=busy(state)||!visible;
  const clear=t('清除快捷键','Clear shortcut'),error=summonConflict(state);
  return `<div class="setting-row dock-summon-shortcut-row"${visible?'':' hidden'}><label for="dock-summon-key">${t('唤出快捷键','Summon shortcut')}</label>`+
    `<div class="dock-shortcut-field"><button id="dock-summon-key" class="dock-shortcut-record" type="button" data-dock-summon-shortcut aria-pressed="false" aria-describedby="dock-key-error" ${code?'':'data-empty'} ${disabled?'disabled':''}>${h(summonLabel(code))}</button>`+
    `<button type="button" class="dock-shortcut-clear" data-action="dock-summon-clear" title="${h(clear)}" aria-label="${h(clear)}" ${code?'':'hidden'} ${disabled?'disabled':''}><span aria-hidden="true">×</span></button></div>`+
    `<span id="dock-key-error" class="dock-shortcut-error" data-dock-summon-status role="status" ${error?'':'hidden'}>${h(error)}</span></div>`;
}
export function mountDockSummonShortcut(root,{getState,onShortcut,onCaptureChange}) {
  let active=null,candidate=null;
  const feedback=text=>{
    const status=root.querySelector('[data-dock-summon-status]');
    if(status){status.textContent=text;status.hidden=!text;}
  };
  const cancel=()=>{
    const wasActive=active!==null;
    if(active){active.setAttribute('aria-pressed','false');active.textContent=summonLabel(getState().dock.summonShortcutCode);}
    active=null;candidate=null;feedback(summonConflict(getState()));
    if(wasActive)onCaptureChange?.(false);
  };
  const start=()=>{
    cancel();
    const state=getState();
    const recorder=root.querySelector('[data-dock-summon-shortcut]');
    if(!recorder||busy(state)||!usesSummonShortcut(state.dock))return false;
    recorder.focus();
    if(root.ownerDocument.activeElement!==recorder)return false;
    active=recorder;recorder.setAttribute('aria-pressed','true');
    recorder.textContent=t('按下组合键','Press shortcut');feedback('');
    onCaptureChange?.(true);return true;
  };
  const click=event=>{if(event.target.closest('[data-dock-summon-shortcut]'))start();};
  const keydown=event=>{
    if(!active||event.target!==active||root.ownerDocument.activeElement!==active)return;
    if(busy(getState())){cancel();return;}
    event.preventDefault();event.stopPropagation();
    if(event.key==='Escape'){cancel();return;}
    if(event.repeat||['Alt','Control','Shift','Meta'].includes(event.key))return;
    const code=dockSummonShortcutFromEvent(event);
    candidate=code===null?null:{key:event.code,code};
    feedback(code===null?t('此组合键不可用','This key combination is unavailable'): '');
    active.textContent=code===null?t('按下组合键','Press shortcut'):shortcutLabel(code);
  };
  const keyup=event=>{
    if(!active||event.target!==active||root.ownerDocument.activeElement!==active)return;
    event.preventDefault();event.stopPropagation();
    if(!candidate||candidate.key!==event.code||busy(getState()))return;
    const code=candidate.code;cancel();onShortcut(code);
  };
  const blur=event=>{if(event.target===active)cancel();};
  const composition=event=>{if(event.target===active)cancel();};
  root.addEventListener('click',click);root.addEventListener('keydown',keydown);
  root.addEventListener('keyup',keyup);root.addEventListener('blur',blur,true);
  root.addEventListener('compositionstart',composition);
  root.ownerDocument.defaultView.addEventListener('blur',cancel);
  return {start,cancel,sync(){
    const state=getState(),recorder=root.querySelector('[data-dock-summon-shortcut]');
    const disabled=busy(state)||!usesSummonShortcut(state.dock);
    if(active&&(disabled||active!==recorder))cancel();
    if(recorder&&recorder!==active){
      recorder.textContent=summonLabel(state.dock.summonShortcutCode);
      recorder.toggleAttribute('data-empty',!state.dock.summonShortcutCode);
      syncSettingsControlBusy(recorder,disabled);
    }
    const clear=root.querySelector('[data-action="dock-summon-clear"]');
    if(clear){clear.hidden=!state.dock.summonShortcutCode;clear.disabled=disabled;}
    if(!active)feedback(summonConflict(state));
  },dispose(){cancel();root.removeEventListener('click',click);
    root.removeEventListener('keydown',keydown);root.removeEventListener('keyup',keyup);
    root.removeEventListener('blur',blur,true);root.removeEventListener('compositionstart',composition);
    root.ownerDocument.defaultView.removeEventListener('blur',cancel);}};
}

export function dockStatus(state) {
  if(state.dockStatus==='loading')return t('正在读取设置...','Loading settings...');
  if(state.dockStatus==='saving')return '';
  if(state.dockStatus==='unavailable')return t('桌面宿主未连接，Dock 设置未保存','Desktop host disconnected. Dock settings were not saved.');
  if(state.dockStatus==='error')return {
    screen:t('所选屏幕未连接，请重新选择','The selected screen is disconnected. Choose another screen.'),
    runtime:t('Dock 启动失败，请检查安装文件','Could not start the Dock. Check the installation files.'),
    save:t('Dock 设置保存失败，请重试','Could not save Dock settings. Please try again.'),
    rollback:t('Dock 恢复失败，请重新启用','Could not restore the Dock. Enable it again.'),
    launchpad:t('应用打开失败，请确认屏幕空间足够','Could not open Apps. Make sure the screen has enough space.'),
    'collection-popup':t('收纳组打开失败，请重试','Could not open the group. Please try again.'),
    limit:t('数量已达上限：Dock 最多固定 32 项，应用最多添加 200 项','Limit reached: up to 32 Dock items and 200 added app items.'),
    animation:t('Windows 未能更改窗口动画，请检查系统性能选项','Windows could not change the animation. Check Performance Options.'),
    category:t('分类名称重复或无效，或列表已更新，请刷新后重试','Category name is invalid or already exists, or the list changed. Refresh and try again.'),
  }[state.dockError]||t('Dock 配置读取失败，当前使用默认设置；尚未保存','Could not load Dock settings. Using defaults; not yet saved.');
  if(state.dockLoadStatus==='recovered')return t('已从备份恢复 Dock 配置，尚未保存到主配置','Dock settings restored from backup; not yet saved to the main configuration.');
  if(state.dockMaterialStatus==='transparent-fallback')return t('当前使用兼容材质','Using a compatible material.');
  if(state.dockMaterialStatus==='native-starting')return t('正在准备 Dock 材质...','Preparing the Dock material...');
  return '';
}

export function dockNotice(state,{previousStatus,hasInlineStatus=false}={}) {
  if(hasInlineStatus)return null;
  if(['error','unavailable','recovered'].includes(state.dockStatus))return dockStatus(state);
  if(state.dockStatus==='saved'&&previousStatus==='saving')return t('Dock 设置已应用并保存','Dock settings applied and saved');
  return null;
}

function screenButtons(dock,disabled) {
  const ids=Array.from({length:dock.screenCount??1},(_,index)=>index+1);
  return settingsScreenButtons('dock',ids,dock,disabled);
}
const disconnected=dock=>(dock.screen??1)>(dock.screenCount??1);
const dockEdges=()=>[['top',t('顶部','Top')],['bottom',t('底部','Bottom')],['left',t('左侧','Left')],['right',t('右侧','Right')]];
const verticalDock=edge=>edge==='left'||edge==='right';
const positionLabels=edge=>verticalDock(edge)?[t('垂直位置','Vertical position'),t('上偏移','Upward offset'),t('下偏移','Downward offset')]:
  [t('水平位置','Horizontal position'),t('左偏移','Left offset'),t('右偏移','Right offset')];
const edgeOffsetLabel=edge=>edge==='bottom'?t('距底部上移','Raise from bottom'):t('距屏幕边缘','Distance from edge');

function trayState(dock) {
  const native = dock.nativeSystemPanel || dock.nativeSystemTray;
  const active = (dock.embedTrayInControlCenter ?? true) && !native;
  const arrow = dock.showNotificationArea !== false;
  const providers = [
    dock.nativeSystemPanel && t('Windows 快速设置','Windows Quick Settings'),
    dock.nativeSystemTray && t('Windows 托盘','Windows tray'),
  ].filter(Boolean).join(t('和',' and '));
  const preference = arrow ? t('显示 ^','show ^') : t('隐藏 ^','hide ^');
  const saved = (dock.embedTrayInControlCenter ?? true) ? t('开启','on') : t('关闭','off');
  const reason = native
    ? t(`已选择${providers}，暂不能内嵌。内嵌偏好保留为「${saved}」，面板和托盘都使用 Smooth 时生效。`,
        `${providers} selected. Embedding is unavailable until both use Smooth. Saved preference: ${saved}.`)
    : active
      ? t('后台应用已内嵌到 Smooth 控制中心，Dock 暂时隐藏 ^。关闭内嵌后恢复原选择。',
          'Background apps are embedded in Smooth Control Center. Dock hides ^ until embedding is off.')
      : t('内嵌已关闭。开启后，后台应用移到 Smooth 控制中心，Dock 暂时隐藏 ^。',
          'Embedding is off. Enabling it moves background apps into Smooth Control Center and hides ^.');
  return {active, blocked: !!native, text: reason + t(` 后台应用偏好为「${preference}」。`,` Background apps preference: ${preference}.`)};
}

function capsuleGates(dock, disabled) {
  const capsuleOn = dock.showStatusCapsule ?? true;
  const batteryOn = dock.showStatusBattery ?? true;
  const imeOn = dock.showImeIndicator ?? true;
  const clockOn = dock.showClock ?? true;
  const dateOn = dock.showStatusDate ?? clockOn;
  const tray = trayState(dock);
  const trayBadgeActive = (dock.showNotificationArea ?? true) && !tray.active;
  return {
    capsuleOn,
    childDisabled: disabled || !capsuleOn,
    batteryPercentDisabled: disabled || !capsuleOn || !batteryOn,
    imeBadgeDisabled: disabled || !capsuleOn || !imeOn,
    clockBadgeDisabled: disabled || !capsuleOn || (!clockOn && !dateOn),
    trayBadgeDisabled: disabled || !capsuleOn || !trayBadgeActive,
    trayBadgeBlocked: !trayBadgeActive,
    clockOn,
    dateOn,
  };
}

export function dockPage(state,tab='dock') {
  if(tab==='launchpad')tab='settings';
  if(!['dock','settings','details'].includes(tab))tab='dock';
  const title=t('Dock栏美化','Dock');
  const description=t('应用与常用程序','Apps and favourite programs');
  const disabled=busy(state);
  const reflectionLabel=t('图标倒影','Icon reflection'),reflectionDisabled=disabled||!state.dock.reflection;
  const materialLabel=t('材质设置','Material settings');
  const launchpadLabel=t('启用应用','Enable Apps');
  const launchpadEnabled=state.dock.launchpadEnabled??true;
  const launchpadDisabled=disabled||!launchpadEnabled;
  const tray=trayState(state.dock);
  const appearance=rows=>settingsGroup(rows,t('尺寸','Size'));
  const positionMode=state.dock.positionMode??'center';
  const edge=state.dock.edge??'bottom';
  const [positionLabel,firstOffset,lastOffset]=positionLabels(edge);
  const positionOptions=[['center',t('居中','Center')],['left',firstOffset],['right',lastOffset]];
  const layout=
    appearance(`<div class="setting-row">${rangeControl('dock-icon-scale',t('图标大小','Icon size'),state.dock.iconScale,50,120,'%',disabled)}</div>`+
    `<div class="setting-row">${rangeControl('dock-icon-spacing',t('图标间距','Icon spacing'),state.dock.iconSpacing??10,4,24,' px',disabled)}</div>`)+
    settingsGroup(`<div class="setting-row"><label for="dock-edge">${t('Dock栏位置','Dock position')}</label><select id="dock-edge" aria-label="${t('Dock栏位置','Dock position')}" ${disabled?'disabled':''}>${dockEdges().map(([value,label])=>`<option value="${value}" ${edge===value?'selected':''}>${label}</option>`).join('')}</select></div>`+
    `<div class="setting-row dock-position-row"><span class="setting-row__label" id="dock-position-label">${positionLabel}</span><div class="island-appearance__segments" id="dock-position-mode" role="group" aria-labelledby="dock-position-label">${positionOptions.map(([value,label])=>
      `<button type="button" data-dock-position="${value}" aria-pressed="${positionMode===value}" ${disabled?'disabled':''}>${label}</button>`).join('')}</div></div>`+
    `<div class="setting-row" data-dock-position-offset-row${positionMode==='center'?' hidden':''}>${rangeControl('dock-position-offset',t('偏移量','Offset'),state.dock.positionOffset??0,0,50,'%',disabled)}</div>`+
    `<div class="setting-row">${rangeControl('dock-bottom-offset',edgeOffsetLabel(edge),state.dock.bottomOffset??0,0,160,' px',disabled)}</div>`,t('位置','Position'))+
    settingsGroup(`<div class="setting-row dock-display-row"><span id="dock-screen-label">${t('显示策略','Display policy')}</span><div class="island-appearance__segments" role="group" aria-labelledby="dock-screen-label" data-dock-screens="${state.dock.screenCount??1}">${screenButtons(state.dock,disabled)}</div></div>`+
    settingsScreenName(state.dock)+
    `<p data-dock-screen-unavailable ${disconnected(state.dock)?'':'hidden'}>${t('所选屏幕未连接，暂在主屏显示','The selected screen is disconnected. Showing on the primary screen for now.')}</p>`+
    `<div class="setting-row dock-display-row"><span id="dock-layer-label">${t('显示层级','Display layer')}</span><div class="island-appearance__segments" role="group" aria-labelledby="dock-layer-label">${[['desktop',t('桌面层','Desktop layer')],['above',t('智能隐藏','Auto-hide')]].map(([value,label])=>
      `<button type="button" data-dock-layer="${value}" aria-pressed="${(state.dock.topmost?'above':'desktop')===value}" ${disabled?'disabled':''}>${label}</button>`).join('')}</div></div>`+
    `<div class="setting-row"><label>${t('运行区','Running apps')}</label>${toggle(state.dock.showRunning??true,t('运行区','Running apps'),'dock-show-running',disabled)}</div>`+
    `<div class="setting-row dock-display-row" data-dock-running-style${state.dock.showRunning===false?' hidden':''}><span id="dock-running-style-label">${t('显示方式','Display style')}</span><div class="island-appearance__segments" role="group" aria-labelledby="dock-running-style-label">${[[false,t('图标','Icon')],[true,t('预览','Preview')]].map(([preview,label])=>
      `<button type="button" data-dock-running-preview="${preview}" aria-pressed="${preview===(state.dock.runningPreview??false)}" ${disabled?'disabled':''}>${label}</button>`).join('')}</div></div>`,t('显示','Display'));
  const start=settingsGroup(
    `<div class="setting-row"><label>${t('开始菜单','Start menu')}</label>${toggle(state.dock.showStartMenu??true,t('开始菜单','Start menu'),'dock-show-start-menu',disabled)}</div>`+
    `<div class="setting-row dock-display-row" data-dock-start-action-row><span class="setting-row__label"><span id="dock-start-action-label">${t('开始按钮行为','Start button action')}</span><small>${t('选择 Smooth 后，单按 Win 也打开新版开始菜单。其他选项保留系统 Win 键行为。组合键不变。','Smooth also opens when you press Win alone. Other options keep Windows Start on Win. Shortcuts stay the same.')}</small></span><div class="island-appearance__segments" role="group" aria-labelledby="dock-start-action-label">${[['smooth',t('Smooth 开始','Smooth Start')],['windows',t('系统开始','Windows Start')],['launchpad',t('应用启动台','Apps')]].map(([value,label])=>
      `<button type="button" data-dock-start-action="${value}" aria-pressed="${(state.dock.startMenuAction??'smooth')===value}" ${disabled?'disabled':''}>${label}</button>`).join('')}</div></div>`+
    `<div class="hd-related"><strong>${t('启动台','Launchpad')}</strong>
      <p>${t('显示桌面图标，以及你在启动台手动添加的文件和文件夹。','Includes desktop icons and files and folders added manually in Launchpad.')}</p>
      <button type="button" data-setting-link="applicationSettings.launchpadHotkey">${t('启动台热键','Launchpad hotkey')} →</button></div>
    <div class="setting-row"><label>${launchpadLabel}</label>${toggle(launchpadEnabled,launchpadLabel,'dock-launchpad-enabled',disabled)}</div>`+
    `<div class="setting-row"><label>${t('应用分类','App categories')}<br><small>${t('首次开启时自动整理已有应用。之后可自由改名、排序和调整成员，关闭再开启会保留你的分类。','The first time you turn this on, your apps are grouped automatically. Rename, reorder or edit groups at any time. Turning this off keeps your changes.')}</small></label>${toggle(state.dock.categoriesEnabled??false,t('应用分类','App categories'),'dock-categories-enabled',disabled)}</div>`+
    dockCategoriesSection(state)+
    `<div class="setting-row dock-display-row"><span id="dock-launchpad-theme-label">${t('应用主题','Apps theme')}</span><div class="island-appearance__segments" id="dock-launchpad-theme" role="group" aria-labelledby="dock-launchpad-theme-label">${[['dark',t('深色','Dark')],['transparent',t('透明','Transparent')]].map(([value,label])=>
      `<button type="button" data-dock-launchpad-theme="${value}" aria-pressed="${(state.dock.launchpadTheme??'dark')===value}" ${launchpadDisabled?'disabled':''}>${label}</button>`).join('')}</div></div>`+
    `<div class="setting-row">${rangeControl('dock-launchpad-scale',t('应用面板大小','Apps size'),state.dock.launchpadScale??100,60,140,'%',launchpadDisabled)}</div>`+
    `<div class="setting-row">${rangeControl('dock-launchpad-icon-scale',t('应用图标大小','Apps icon size'),state.dock.launchpadIconScale??100,50,120,'%',launchpadDisabled)}</div>`,t('开始与启动台','Start and Launchpad'));
  const motion=
    settingsGroup(`<div class="setting-row"><label>${t('启用唤出','Enable summon')}</label>${toggle(state.dock.summonEnabled,t('Dock 栏唤出','Summon Dock'),'dock-summon-enabled',disabled)}</div>`+
    summonShortcutRow(state)+
    `<div class="setting-row"><label>${t('Windows 窗口动画','Windows window animations')}<br><small>${t('控制 Windows 的最小化和最大化动画，影响当前用户的所有窗口。','Changes the Windows minimize and maximize animation setting for all your windows.')}</small></label>${toggle(state.dock.minimizeAnimation===true,t('Windows 窗口动画','Windows window animations'),'minimizeAnimation',disabled||typeof state.dock.minimizeAnimation!=='boolean')}</div>`+
    `<div class="setting-row"><label>${t('最小化到 Dock','Minimize to Dock')}<br><small>${t('开启 Windows 窗口动画后，支持的窗口会收向对应图标，也从这里还原到原来的大小或最大化。','With Windows animations on, supported windows minimize to their icon and expand back to their previous size or maximized state.')}</small></label>${toggle(state.dock.minimizeToDock??true,t('最小化到 Dock','Minimize to Dock'),'minimizeToDock',disabled||state.dock.minimizeAnimation!==true)}</div>`+
    `<div class="setting-row dock-display-row" data-dock-bounce-row><span class="setting-row__label"><span id="dock-bounce-label">${t('动画弹性','Animation bounce')}</span><small>${t('作用于开始、启动台、收纳、控制中心等 Smooth 弹窗。','Applies to Start, Launchpad, groups, Control Center and other Smooth popups.')}</small></span><div class="island-appearance__segments" id="dock-bounce" role="group" aria-labelledby="dock-bounce-label">${bounceOptions().map(([value,label])=>
      `<button type="button" data-dock-bounce="${value}" aria-pressed="${(state.dock.bounce??dockBounceDefault)===value}" ${disabled?'disabled':''}>${label}</button>`).join('')}</div></div>`,t('唤出与动效','Summon and motion'));
  const look=
    settingsGroup(`<div class="setting-row dock-material-row"><span class="setting-row__label" id="dock-material-label">${materialLabel}</span><div class="island-appearance__segments" id="dock-material" role="group" aria-labelledby="dock-material-label">${materials().map(([value,label])=>
      `<button type="button" data-dock-material="${value}" aria-pressed="${state.dock.material===value}" ${disabled?'disabled':''}>${label}</button>`).join('')}</div></div>`,t('外观','Appearance'))+
    glassSettingsSection('dock')+
    settingsGroup(`<div class="setting-row"><label>${reflectionLabel}</label>${toggle(state.dock.reflection,reflectionLabel,'dock-reflection',disabled)}</div>`+
    `<div class="setting-row">${rangeControl('dock-reflection-ratio',t('倒影比例','Reflection ratio'),state.dock.reflectionRatio??dockReflectionDefaults.reflectionRatio,0,100,'%',reflectionDisabled)}</div>`+
    `<div class="setting-row">${rangeControl('dock-reflection-transparency',t('透明度比例','Transparency'),state.dock.reflectionTransparency??dockReflectionDefaults.reflectionTransparency,0,100,'%',reflectionDisabled)}</div>`,reflectionLabel)+
    `<p class="hd-reset-note">${t('恢复 Dock 布局、材质、倒影、开始与启动台、弹性和部分控制中心设置。保留固定项目和唤出快捷键。','Restore Dock layout, material, reflection, Start, Launchpad, bounce and some Control Center settings. Pins and the summon shortcut are kept.')}</p>`+
    settingsReset('dock-reset',disabled,{currentStyle:true});
  const panel=settingsGroup(
    (systemTrayAvailable?`<div class="setting-row"><label>${t('控制中心入口','Control Center')}</label>${toggle(state.dock.systemTray,t('控制中心入口','Control Center'),'dock-system-tray',disabled)}</div>`:'')+
    `<div class="hd-related" data-control-center><strong>${t('控制中心与状态胶囊','Control Center and status capsule')}</strong>
      <p data-tray-explanation id="tray-explanation" role="status">${tray.text}</p>
      <button type="button" data-setting-link="dock.nativeSystemPanel">${t('面板','Panel')} →</button>
      <button type="button" data-setting-link="dock.nativeSystemTray">${t('托盘','Tray')} →</button>
      <button type="button" data-setting-link="dock.embedTrayInControlCenter">${t('内嵌','Embedding')} →</button>
      <button type="button" data-setting-link="dock.showNotificationArea">${t('后台应用','Background apps')} →</button></div>`+
    `<div class="setting-row"><label>${t('后台应用','Background apps')}<br><small data-dock-notification-area-hint${tray.active?'':' hidden'}>${t('系统托盘内嵌于控制中心期间自动隐藏“^”箭头，关闭后恢复原选择','The ^ chevron is automatically hidden while System Tray is embedded in Control Center, and follows your preference when embedding is off')}</small></label>${toggle(state.dock.showNotificationArea??true,t('后台应用','Background apps'),'dock-show-notification-area',disabled||tray.active)}</div>`+
    `<div class="setting-row"><label>${t('使用 Windows 原生系统托盘','Use Windows system tray')}<br><small>${t('点击 Dock 上的箭头，用 Windows 查看后台应用图标','Open background app icons in Windows from the Dock arrow')}</small></label>${toggle(state.dock.nativeSystemTray??false,t('使用 Windows 原生系统托盘','Use Windows system tray'),'nativeSystemTray',disabled)}</div>`+
    `<div class="setting-row"><label>${t('使用 Windows 原生控制中心','Use Windows Quick Settings')}<br><small>${t('按 Win+A 或点击网络、音量和电池图标，打开 Windows 快速设置','Press Win+A or select network, volume or battery to open Windows Quick Settings')}</small></label>${toggle(state.dock.nativeSystemPanel??false,t('使用 Windows 原生控制中心','Use Windows Quick Settings'),'nativeSystemPanel',disabled)}</div>`+
    `<div class="setting-row"><label>${t('控制中心内嵌系统托盘','Embed System Tray in Control Center')}<br><small>${t('在 Smooth 控制中心底部直接显示后台应用图标（仅使用 Smooth 控制中心与托盘时生效）','Show background app icons inside the Smooth Control Center (requires Smooth Control Center and Tray)')}</small></label>${toggle(state.dock.embedTrayInControlCenter??true,t('控制中心内嵌系统托盘','Embed System Tray in Control Center'),'embedTrayInControlCenter',disabled||tray.blocked)}</div>`,t('面板与托盘','Panel and tray'));
  const gates=capsuleGates(state.dock,disabled);
  const capsule=settingsGroup(
    `<div class="setting-row"><label>${t('状态胶囊总开关','Status capsule')}<br><small>${t('关闭仅隐藏整个胶囊，保留控制中心面板和快捷键','Hides only the capsule. Keeps the Control Center panel and shortcuts.')}</small></label>${toggle(gates.capsuleOn,t('状态胶囊总开关','Status capsule'),'showStatusCapsule',disabled)}</div>`+
    `<div class="dock-capsule-children${gates.capsuleOn?'':' is-disabled'}" data-dock-capsule-children>`+
    `<div class="setting-row"><label>${t('AI 额度环','AI usage ring')}<br><small>${t('显示 Antigravity 等服务剩余额度环','Shows remaining quota rings for Antigravity and other services')}</small></label>${toggle(state.dock.showStatusUsage??true,t('AI 额度环','AI usage ring'),'showStatusUsage',gates.childDisabled)}</div>`+
    `<div class="setting-row"><label>${t('状态栏网络（Wi-Fi/以太网）','Status network (Wi-Fi/Ethernet)')}</label>${toggle(state.dock.showStatusNetwork??true,t('状态栏网络','Status network'),'dock-show-status-network',gates.childDisabled)}</div>`+
    `<div class="setting-row"><label>${t('状态栏音量（滚轮调节）','Status volume (scroll wheel)')}</label>${toggle(state.dock.showStatusVolume??true,t('状态栏音量','Status volume'),'dock-show-status-volume',gates.childDisabled)}</div>`+
    `<div class="setting-row"><label>${t('状态栏电池','Status battery')}</label>${toggle(state.dock.showStatusBattery??true,t('状态栏电池','Status battery'),'dock-show-status-battery',gates.childDisabled)}</div>`+
    `<div class="setting-row setting-row--sub"><label>${t('电量百分比','Battery percentage')}</label>${toggle(state.dock.showStatusBatteryPercent??true,t('电量百分比','Battery percentage'),'showStatusBatteryPercent',gates.batteryPercentDisabled)}</div>`+
    `<div class="setting-row"><label>${t('输入法指示','IME indicator')}</label>${toggle(state.dock.showImeIndicator??true,t('输入法指示','IME indicator'),'dock-show-ime-indicator',gates.childDisabled)}</div>`+
    `<div class="setting-row setting-row--sub"><label>${t('输入法标识','IME badge')}<br><small>${t('不影响中英状态指示','Does not affect Chinese/English state')}</small></label>${toggle(state.dock.showImeBadge??true,t('输入法标识','IME badge'),'showImeBadge',gates.imeBadgeDisabled)}</div>`+
    `<div class="setting-row"><label>${t('时间','Time')}<br><small>${t('仅控制时间显示；点击打开时钟与通知中心','Controls time only. Click opens Clock & notifications.')}</small></label>${toggle(gates.clockOn,t('时间','Time'),'dock-show-clock',gates.childDisabled)}</div>`+
    `<div class="setting-row"><label>${t('日期','Date')}</label>${toggle(gates.dateOn,t('日期','Date'),'showStatusDate',gates.childDisabled)}</div>`+
    `<div class="setting-row setting-row--sub"><label>${t('通知中心未读提示','Unread notification dot')}<br><small data-dock-clock-badge-hint${!gates.clockOn&&!gates.dateOn?'':' hidden'}>${t('启用时间或日期后生效','Active when time or date is shown')}</small></label>${toggle(state.dock.showClockBadge??true,t('通知中心未读提示','Unread notification dot'),'showClockBadge',gates.clockBadgeDisabled)}</div>`+
    `<div class="setting-row"><label>${t('后台应用提醒点','Background app alert dot')}<br><small data-dock-tray-badge-hint${gates.trayBadgeBlocked?'':' hidden'}>${t('仅在未内嵌且后台应用开启时生效','Active only when background apps are shown outside Control Center')}</small></label>${toggle(state.dock.showTrayBadge??true,t('后台应用提醒点','Background app alert dot'),'showTrayBadge',gates.trayBadgeDisabled)}</div>`+
    `</div>`+
    `<div class="hd-related"><p>${t('在 Smooth 面板内排列托盘图标、管理设备或开启勿扰与专注。点击时间查看通知历史。','Reorder tray icons, manage devices or enable Focus and Do Not Disturb in Smooth. Select the clock for notification history.')}</p>
      <button type="button" data-view="notifications">${t('通知与提醒','Notifications & alerts')} →</button></div>`,t('状态胶囊','Status capsule'));
  const mainBody=
    `<nav class="hd-section-links" aria-label="${title}">
      <button type="button" data-setting-link="dock.iconScale">${t('布局与显示','Layout and display')}</button>
      <button type="button" data-setting-link="dock.showStartMenu">${t('开始与启动台','Start and Launchpad')}</button>
      <button type="button" data-setting-link="dock.summonEnabled">${t('唤出与动效','Summon and motion')}</button>
      <button type="button" data-setting-link="dock.material">${t('外观','Appearance')}</button>
      <button type="button" data-setting-link="dock.systemTray">${t('控制中心','Control Center')} →</button>
    </nav><h2 class="hd-section-title">${t('布局与显示','Layout and display')}</h2>`+
    layout+start+motion+look+
    `<h2 class="hd-section-title">${t('控制中心','Control Center')}</h2>`+panel+capsule;
  const body=tab==='details'?
    `<div class="settings-details"><h3>${t('功能说明','About the Dock')}</h3>`+
    `<p>${t('应用显示桌面上的图标（桌面本身不变），可以搜索，也可以用“添加”加入文件和文件夹。将运行区图标拖过分隔线，松开即可固定到应用区的对应位置。也可以右键固定或移除图标。','Apps shows your desktop icons (the desktop itself is unchanged); search them or use Add for files and folders. Drag a running app across the divider and drop it where you want to pin it. You can also right-click to pin or unpin.')}</p></div>`:
    mainBody;
  return settingsFrame({title,description,tab:tab==='details'?'details':'settings',body,status:dockStatus(state),error:state.dockStatus==='error',
    scope:'dock',backLabel:t('返回桌面美化','Back to desktop styles'),
    pageTitle:title,navigationPages:[['settings',t('设置','Settings')],['details',t('详情','Details')]]});
}

export function syncDockControls(root,state) {
  const disabled=busy(state);
  root.querySelectorAll('[data-action="dock-toggle"]').forEach(button=>{
    button.classList.toggle('checked',state.dock.enabled);
    button.setAttribute('aria-checked',String(state.dock.enabled));button.disabled=disabled;
    button.title=t('Dock栏美化','Dock');
  });
  root.querySelectorAll('[data-dock-material]').forEach(button=>{
    button.setAttribute('aria-pressed',String(button.dataset.dockMaterial===state.dock.material));
    syncSettingsControlBusy(button,disabled);
  });
  const dockLayer=state.dock.topmost?'above':'desktop';
  root.querySelectorAll('[data-dock-layer]').forEach(button=>{
    button.setAttribute('aria-pressed',String(button.dataset.dockLayer===dockLayer));
    syncSettingsControlBusy(button,disabled);
  });
  const style=root.querySelector('[data-dock-running-style]');
  if(style){
    style.hidden=state.dock.showRunning===false;
    style.querySelectorAll('[data-dock-running-preview]').forEach(button=>{
      button.setAttribute('aria-pressed',String((button.dataset.dockRunningPreview==='true')===(state.dock.runningPreview??false)));
      syncSettingsControlBusy(button,disabled||style.hidden);
    });
  }
  const screens=root.querySelector('[data-dock-screens]');
  if(screens){
    const count=String(state.dock.screenCount??1);
    if(screens.dataset.dockScreens!==count){screens.dataset.dockScreens=count;screens.innerHTML=screenButtons(state.dock,disabled);}
    syncSettingsScreens(root,'dock',state.dock,button=>syncSettingsControlBusy(button,disabled));
  }
  const hint=root.querySelector('[data-dock-screen-unavailable]');
  if(hint)hint.hidden=!disconnected(state.dock);
  const mode=state.dock.positionMode??'center';
  const edge=state.dock.edge??'bottom', edgeSelect=root.querySelector('#dock-edge');
  if(edgeSelect){edgeSelect.value=edge;syncSettingsControlBusy(edgeSelect,disabled);}
  const [positionLabel,firstOffset,lastOffset]=positionLabels(edge);
  const label=root.querySelector('#dock-position-label');
  if(label)label.textContent=positionLabel;
  const offsetLabel=root.querySelector('label[for="dock-bottom-offset"]');
  if(offsetLabel)offsetLabel.textContent=edgeOffsetLabel(edge);
  root.querySelectorAll('[data-dock-position]').forEach(button=>{
    if(button.dataset.dockPosition!=='center')button.textContent=button.dataset.dockPosition==='left'?firstOffset:lastOffset;
    button.setAttribute('aria-pressed',String(button.dataset.dockPosition===mode));
    syncSettingsControlBusy(button,disabled);
  });
  const offsetRow=root.querySelector('[data-dock-position-offset-row]');
  if(offsetRow)offsetRow.hidden=mode==='center';
  const syncRange=(id,value,min,max,unit,inactive=disabled)=>{
    syncSettingsRange(root,id,Number(value),min,max,unit,inactive);
  };
  syncRange('dock-icon-scale',state.dock.iconScale,50,120,'%');
  syncRange('dock-position-offset',state.dock.positionOffset??0,0,50,'%');
  syncRange('dock-bottom-offset',state.dock.bottomOffset??0,0,160,' px');
  syncRange('dock-icon-spacing',state.dock.iconSpacing??10,4,24,' px');
  syncRange('dock-reflection-ratio',state.dock.reflectionRatio??dockReflectionDefaults.reflectionRatio,0,100,'%',disabled||!state.dock.reflection);
  syncRange('dock-reflection-transparency',state.dock.reflectionTransparency??dockReflectionDefaults.reflectionTransparency,0,100,'%',disabled||!state.dock.reflection);
  const launchpadEnabled=state.dock.launchpadEnabled??true;
  const launchpadTheme=state.dock.launchpadTheme??'dark';
  root.querySelectorAll('[data-dock-launchpad-theme]').forEach(button=>{
    button.setAttribute('aria-pressed',String(button.dataset.dockLaunchpadTheme===launchpadTheme));
    syncSettingsControlBusy(button,disabled||!launchpadEnabled);
  });
  syncRange('dock-launchpad-scale',state.dock.launchpadScale??100,60,140,'%',disabled||!launchpadEnabled);
  syncRange('dock-launchpad-icon-scale',state.dock.launchpadIconScale??100,50,120,'%',disabled||!launchpadEnabled);
  root.querySelectorAll('[data-action="dock-launchpad-enabled"]').forEach(button=>{
    button.classList.toggle('checked',launchpadEnabled);
    button.setAttribute('aria-checked',String(launchpadEnabled));syncSettingsControlBusy(button,disabled);
  });
  const categoriesEnabled=state.dock.categoriesEnabled??false;
  root.querySelectorAll('[data-action="dock-categories-enabled"]').forEach(button=>{
    button.classList.toggle('checked',categoriesEnabled);
    button.setAttribute('aria-checked',String(categoriesEnabled));syncSettingsControlBusy(button,disabled);
  });
  syncDockCategories(root,state);
  root.querySelectorAll('[data-action="dock-reflection"]').forEach(button=>{
    button.classList.toggle('checked',state.dock.reflection);
    button.setAttribute('aria-checked',String(state.dock.reflection));syncSettingsControlBusy(button,disabled);
  });
  root.querySelectorAll('[data-action="dock-show-start-menu"]').forEach(button=>{
    const shown=state.dock.showStartMenu??true;
    button.classList.toggle('checked',shown);
    button.setAttribute('aria-checked',String(shown));syncSettingsControlBusy(button,disabled);
  });
  const startActionRow=root.querySelector('[data-dock-start-action-row]');
  if(startActionRow){
    startActionRow.hidden=false;
    const action=state.dock.startMenuAction??'smooth';
    startActionRow.querySelectorAll('[data-dock-start-action]').forEach(button=>{
      button.setAttribute('aria-pressed',String(button.dataset.dockStartAction===action));
      syncSettingsControlBusy(button,disabled);
    });
  }
  const bounce=state.dock.bounce??dockBounceDefault;
  root.querySelectorAll('[data-dock-bounce]').forEach(button=>{
    button.setAttribute('aria-pressed',String(Number(button.dataset.dockBounce)===bounce));
    syncSettingsControlBusy(button,disabled);
  });
  root.querySelectorAll('[data-action="dock-show-running"]').forEach(button=>{
    const shown=state.dock.showRunning??true;
    button.classList.toggle('checked',shown);
    button.setAttribute('aria-checked',String(shown));syncSettingsControlBusy(button,disabled);
  });
  root.querySelectorAll('[data-action="dock-system-tray"]').forEach(button=>{
    button.classList.toggle('checked',state.dock.systemTray);
    button.setAttribute('aria-checked',String(state.dock.systemTray));syncSettingsControlBusy(button,disabled);
  });
  const tray=trayState(state.dock);
  const explanation=root.querySelector('[data-tray-explanation]');
  if(explanation && explanation.textContent!==tray.text)explanation.textContent=tray.text;
  root.querySelectorAll('[data-action="dock-show-notification-area"],[data-action="embedTrayInControlCenter"]')
    .forEach(button=>button.setAttribute('aria-describedby','tray-explanation'));
  root.querySelectorAll('[data-dock-notification-area-hint]').forEach(hint=>{hint.hidden=!tray.active;});
  root.querySelectorAll('[data-action="dock-show-notification-area"]').forEach(button=>{
    const shown=state.dock.showNotificationArea??true;
    button.classList.toggle('checked',shown);
    button.setAttribute('aria-checked',String(shown));syncSettingsControlBusy(button,disabled||tray.active);
  });
  root.querySelectorAll('[data-action="nativeSystemPanel"],[data-action="nativeSystemTray"],[data-action="embedTrayInControlCenter"]').forEach(button=>{
    const enabled=state.dock[button.dataset.action]??(button.dataset.action==='embedTrayInControlCenter');
    const unavailable=button.dataset.action==='embedTrayInControlCenter' && tray.blocked;
    button.classList.toggle('checked',enabled);
    button.setAttribute('aria-checked',String(enabled));syncSettingsControlBusy(button,disabled||unavailable);
  });
  const gates=capsuleGates(state.dock,disabled);
  root.querySelectorAll('[data-action="showStatusCapsule"]').forEach(button=>{
    button.classList.toggle('checked',gates.capsuleOn);
    button.setAttribute('aria-checked',String(gates.capsuleOn));syncSettingsControlBusy(button,disabled);
  });
  root.querySelectorAll('[data-dock-capsule-children]').forEach(box=>{
    box.classList.toggle('is-disabled',!gates.capsuleOn);
  });
  const syncSwitch=(action,checked,inactive)=>{
    root.querySelectorAll(`[data-action="${action}"]`).forEach(button=>{
      button.classList.toggle('checked',checked);
      button.setAttribute('aria-checked',String(checked));syncSettingsControlBusy(button,inactive);
    });
  };
  syncSwitch('showStatusUsage',state.dock.showStatusUsage??true,gates.childDisabled);
  syncSwitch('dock-show-status-network',state.dock.showStatusNetwork??true,gates.childDisabled);
  syncSwitch('dock-show-status-volume',state.dock.showStatusVolume??true,gates.childDisabled);
  syncSwitch('dock-show-status-battery',state.dock.showStatusBattery??true,gates.childDisabled);
  syncSwitch('showStatusBatteryPercent',state.dock.showStatusBatteryPercent??true,gates.batteryPercentDisabled);
  syncSwitch('dock-show-ime-indicator',state.dock.showImeIndicator??true,gates.childDisabled);
  syncSwitch('showImeBadge',state.dock.showImeBadge??true,gates.imeBadgeDisabled);
  syncSwitch('dock-show-clock',gates.clockOn,gates.childDisabled);
  syncSwitch('showStatusDate',gates.dateOn,gates.childDisabled);
  syncSwitch('showClockBadge',state.dock.showClockBadge??true,gates.clockBadgeDisabled);
  syncSwitch('minimizeToDock',state.dock.minimizeToDock??true,disabled||state.dock.minimizeAnimation!==true);
  syncSwitch('minimizeAnimation',state.dock.minimizeAnimation===true,disabled||typeof state.dock.minimizeAnimation!=='boolean');
  syncSwitch('showTrayBadge',state.dock.showTrayBadge??true,gates.trayBadgeDisabled);
  root.querySelectorAll('[data-dock-clock-badge-hint]').forEach(hint=>{hint.hidden=gates.clockOn||gates.dateOn;});
  root.querySelectorAll('[data-dock-tray-badge-hint]').forEach(hint=>{hint.hidden=!gates.trayBadgeBlocked;});
  const reset=root.querySelector('[data-action="dock-reset"]');if(reset)syncSettingsControlBusy(reset,disabled);
  root.querySelectorAll('[data-action="dock-summon-enabled"]').forEach(button=>{
    button.classList.toggle('checked',state.dock.summonEnabled);
    button.setAttribute('aria-checked',String(state.dock.summonEnabled));syncSettingsControlBusy(button,disabled);
  });
  const shortcutRow=root.querySelector('.dock-summon-shortcut-row');
  if(shortcutRow)shortcutRow.hidden=!usesSummonShortcut(state.dock);
  const status=root.querySelector('[data-settings-scope="dock"] .status');
  if(status) {
    status.textContent=dockStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.dockStatus==='error'?'alert':'status');
    status.classList.toggle('error',state.dockStatus==='error');
  }
  root.querySelectorAll('[data-settings-scope="dock"] button').forEach(button=>{
    if(!button.title)button.title=button.getAttribute('aria-label')||button.textContent.trim();
  });
}
