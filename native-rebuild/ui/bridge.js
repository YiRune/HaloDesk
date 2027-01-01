import {validGlowStyle} from './island-state.js';
import {islandStyleWidgets} from './island-styles.js';
import {isGeoWeatherCity} from './weather-location.js';
import {validGlassSettingsCommand,validGlassSettingsState} from './glass-settings-protocol.js';
import {validTodoBoardCommand,validTodoBoardState} from "./todo-board.js";
import {
  validApplicationSettingsCommand, validApplicationSettingsState,
} from "./settings-account-protocol.js";
import {validMusicDesktopCommand,validMusicDesktopMessage} from './music-desktop.js';
import {validDockBounce,validDockState,validDockSummonMode,validDockSummonShortcut} from './dock.js';
import {encodeDockCategoryCommand} from './dock-categories.js';
import {validIslandState,validIslandSizePercent} from './dynamic-island.js';
import {validIslandNotificationCommand,validIslandNotificationState} from './island-notifications-protocol.js';
import {validExpandedLayout} from './expanded-widgets.js';
// "sevenSegment" and "pixel" are retired: the host shows "simple" for them.
const styles = ["welfare", "mond", "insideDream", "simple", "largeDate", "analogClassic", "digitalCard", "analogMinimal", "analogSquare", "cityCard"];
const themes = ["spacious", "split", "todo", "island", "tile", "grid", "countdown", "remaining"];
const materials = ["liquid-glass", "frosted-glass", "acrylic", "none"];
// The time widget can also sit bare on the desktop.
const clockMaterials = ["none", ...materials];
// The calendar also has an opaque "solid" panel.
const calendarMaterials = [...materials, "solid"];
const cities = ["auto","beijing","shanghai","guangzhou","shenzhen","hangzhou","chengdu","wuhan","nanjing","zhengzhou"];
const validWeatherCity = value => cities.includes(value) || isGeoWeatherCity(value);
const taskbarErrors = ["","load","save","busy","unsupported","missing-payload","payload-integrity","conflict",
  "discover","read-appearance","apply-appearance","read-auto-hide","apply-auto-hide","core-start",
  "core-exited","core-stop","cancelled","recovery","watch","system-effects-disabled","runtime","read-visibility","apply-visibility","framework-install","core-access-denied",
  "core-restart-required","core-attach-timeout","core-effect-unconfirmed","core-failure"];
const integerIn = (value,min,max) => Number.isSafeInteger(value) && value>=min && value<=max;
const hexColor = value => typeof value === "string" && /^#[0-9a-f]{6}$/.test(value);
// Which widget of its kind a state describes, and how many are on the desktop.
// "1".."count": a widget's style as the page's select sends it.
const styleIn = (value,count) => typeof value==="string" && /^[1-9]\d?$/.test(value) && Number(value)<=count;
const pomodoroStyleCount = 2, countdownStyleCount = 3;
const countdownPresets = ["custom","newYear","springFestival","labourDay","dragonBoat","midAutumn","nationalDay","christmas"];
const organizerMaxCollections = 64;
const organizerMaxTitleLength = 80;
const organizerCollectionId = value => typeof value === "string" &&
  (value === "default" || value.length === 36 && /^[\da-f]{8}(?:-[\da-f]{4}){3}-[\da-f]{12}$/i.test(value));
const validInstances = (m,max=16) => integerIn(m.instances,1,max) && integerIn(m.instance,1,m.instances);
const exactKeys = (value, required, optional = []) => value && typeof value === "object" && !Array.isArray(value) &&
  required.every(key => Object.hasOwn(value,key)) && Object.keys(value).every(key => required.includes(key) || optional.includes(key));
const color = value => typeof value === "string" && /^#[0-9a-fA-F]{6}(?:[0-9a-fA-F]{2})?$/.test(value);
const widgetKeys=["version","type","enabled","running","locked","material","materialStatus","loadStatus","error","width","height","result","saved"];
function validWidgetState(m,minHeight,minWidth=320,errors=["","runtime","save","rollback","layer"],maxWidth=720,maxHeight=720) {
  return ["enabled","running","locked","saved"].every(key=>typeof m[key]==="boolean") &&
    (materials.includes(m.material)||(m.type==="todayTodo-state"&&m.material==="solid")) &&
    ["native-ready","native-starting","transparent-fallback","inactive"].includes(m.materialStatus) &&
    ["loaded","fresh","recovered","failed"].includes(m.loadStatus) &&
    errors.includes(m.error) &&
    ["snapshot","applied"].includes(m.result) &&
    Number.isInteger(m.width) && m.width>=minWidth && m.width<=maxWidth &&
    Number.isInteger(m.height) && m.height>=minHeight && m.height<=maxHeight &&
    (!m.saved || (m.result==="applied" && m.error==="" && m.loadStatus==="loaded"));
}
function validCalendarMessage(m) {
  if (!exactKeys(m,["version","type","calendar","saved","error","materialStatus"],["loadStatus","result","instance","instances"])) return false;
  // Several calendars: which one this is and how many are on the desktop.
  if ((m.instance !== undefined || m.instances !== undefined) && !validInstances(m)) return false;
  if (!exactKeys(m.calendar,["enabled","theme","material","textColor","highlightColor","locked","running"],["panelColor","width","height"])) return false;
  if (Object.hasOwn(m.calendar,"panelColor") && !color(m.calendar.panelColor)) return false;
  if ((Object.hasOwn(m.calendar,"width") !== Object.hasOwn(m.calendar,"height")) ||
      (Object.hasOwn(m.calendar,"width") && (!Number.isInteger(m.calendar.width)||m.calendar.width<152||m.calendar.width>1440||
       !Number.isInteger(m.calendar.height)||m.calendar.height<152||m.calendar.height>720))) return false;
  if (!["enabled","locked","running"].every(key=>typeof m.calendar[key] === "boolean")) return false;
  if (!themes.includes(m.calendar.theme) || !calendarMaterials.includes(m.calendar.material) || !color(m.calendar.textColor) || !color(m.calendar.highlightColor)) return false;
  if (typeof m.saved !== "boolean" || !["","invalid","runtime","save","rollback","load"].includes(m.error) || !["transparent-fallback","native-ready","native-starting","inactive"].includes(m.materialStatus)) return false;
  if (m.loadStatus !== undefined && !["loaded","fresh","recovered-backup","failed"].includes(m.loadStatus)) return false;
  if (m.result !== undefined && !["snapshot","applied","cancelled"].includes(m.result)) return false;
  if (m.saved && (m.error !== "" || (m.result !== undefined && m.result !== "applied") || m.loadStatus === "failed")) return false;
  return true;
}
const musicSession = value => Number.isSafeInteger(value) && value >= 0;
// 音符律动 melody analysis: pitch frames (MIDI × 10, 0 = unvoiced) and beat times.
export function validMusicScore(m) {
  // start/end: the audible span in seconds (absent from older hosts).
  const span = (m.start === undefined && m.end === undefined) ||
    (Number.isFinite(m.start) && Number.isFinite(m.end) && m.start >= 0 && m.start <= m.end && m.end <= 86400);
  return exactKeys(m, ["version", "type", "session", "trackId", "hop", "tempo", "pitch", "beats"], ["start", "end"]) && span && m.version === 1 &&
    musicSession(m.session) && typeof m.trackId === "string" && m.trackId.length > 0 && m.trackId.length <= 128 &&
    Number.isFinite(m.hop) && m.hop >= 0.005 && m.hop <= 0.1 && Number.isFinite(m.tempo) && m.tempo >= 0 && m.tempo <= 400 &&
    Array.isArray(m.pitch) && m.pitch.length <= 90000 &&
    m.pitch.every(value => Number.isInteger(value) && (value === 0 || (value >= 200 && value <= 1100))) &&
    Array.isArray(m.beats) && m.beats.length <= 4000 &&
    m.beats.every((value, index) => Number.isFinite(value) && value >= 0 && value <= 86400 && (!index || value > m.beats[index - 1]));
}
const resourceRoles = ["Shell","WebViewBrowser","WebViewRenderer","WebViewGpu","WebViewUtility",
  "WebViewCrashpad","MusicHost","Wallpaper","Other"];
const resourceCoverages = ["unavailable","partial","complete"];
const diagnosticKinds = ["operation","error","effect-mismatch"];
const diagnosticStorage = ["","ready","unavailable","failed"];
const diagnosticText = value => typeof value === "string" && value.length <= 240 &&
  !/[\u0000-\u001f\u007f-\u009f]/u.test(value);
const diagnosticCode = value => diagnosticText(value) && /^[A-Za-z0-9_.:-]{0,96}$/.test(value);
function validDiagnosticsEvent(value) {
  if (!exactKeys(value, ["at","kind"], ["firstAt","repeatCount","operationId","module","action","status","error","expected","actual"]) ||
      !integerIn(value.at, 0, Number.MAX_SAFE_INTEGER) || !diagnosticKinds.includes(value.kind)) return false;
  for (const key of ["operationId","module","action","status","error","expected","actual"]) {
    if (value[key] !== undefined && (!diagnosticText(value[key]) || value[key].length > 240)) return false;
  }
  return (value.firstAt === undefined || integerIn(value.firstAt, 0, Number.MAX_SAFE_INTEGER)) &&
    (value.repeatCount === undefined || integerIn(value.repeatCount, 1, 0xffffffff)) &&
    (value.status === undefined || /^[A-Za-z0-9_.:-]{0,96}$/.test(value.status));
}
function validDiagnosticsHealth(value) {
  const booleans=["enabled","running","visible","loaded","layersVisible","transparentTaskbar","autoHideTaskbar","applying","pendingRecovery",
    "playerAvailable","pauseFullscreen","loading","hasWeather"];
  const counts=["visibleItems","pinned","added","taskbars","desktops","autoHidden","pendingRestores","count","hosts","hooks","pendingCleanup"];
  if (!exactKeys(value, [], ["at","status","result","error","action","mode","loadStatus",
      "layout","catalogStatus","catalogError","weatherError","materialStatus",...booleans,...counts])) return false;
  if (value.at !== undefined && !integerIn(value.at, 0, Number.MAX_SAFE_INTEGER)) return false;
  for (const key of ["status","result","error","action","mode","layout","loadStatus","catalogStatus","catalogError","weatherError","materialStatus"])
    if (value[key] !== undefined && (!diagnosticText(value[key]) || value[key].length > 240)) return false;
  if (["status","result","error","action","mode","layout","loadStatus","catalogStatus","catalogError","weatherError","materialStatus"].some(key =>
      value[key] !== undefined && !/^[A-Za-z0-9_.:-]{0,96}$/.test(value[key]))) return false;
  return booleans.every(key => value[key] === undefined || typeof value[key] === "boolean") &&
    counts.every(key => value[key] === undefined || integerIn(value[key], 0, Number.MAX_SAFE_INTEGER));
}
function validDiagnosticsState(m) {
  if (!exactKeys(m, ["version","type","schemaVersion","revision","events","health"],
      ["available","storage","generatedAt","mismatches","faults"]) ||
      m.version !== 1 || m.type !== "diagnostics-state" || m.schemaVersion !== 1 ||
      !integerIn(m.revision, 0, Number.MAX_SAFE_INTEGER) ||
      !Array.isArray(m.events) || m.events.length > 80 || !m.events.every(validDiagnosticsEvent) ||
      !m.health || typeof m.health !== "object" || Array.isArray(m.health)) return false;
  const healthKeys = Object.keys(m.health);
  if (healthKeys.length > 64 || healthKeys.some(key => !/^[A-Za-z0-9_.:-]{1,64}$/.test(key) ||
      !validDiagnosticsHealth(m.health[key]))) return false;
  if (m.available !== undefined && typeof m.available !== "boolean") return false;
  if (m.storage !== undefined && !diagnosticStorage.includes(m.storage)) return false;
  if (m.generatedAt !== undefined && !integerIn(m.generatedAt, 0, Number.MAX_SAFE_INTEGER)) return false;
  if (m.mismatches !== undefined && (!Array.isArray(m.mismatches) || m.mismatches.length > 80 ||
      !m.mismatches.every(value => exactKeys(value, ["component","expected","actual","confidence"], ["reason"]) &&
        diagnosticText(value.component) && diagnosticText(value.expected) && diagnosticText(value.actual) &&
        ["confirmed","suspected","unknown"].includes(value.confidence) &&
        (value.reason === undefined || diagnosticText(value.reason))))) return false;
  if (m.faults !== undefined && (!Array.isArray(m.faults) || m.faults.length > 80 ||
      !m.faults.every(value => exactKeys(value, ["component","code","severity"], ["message","firstAt","lastAt","count"]) &&
        diagnosticText(value.component) && diagnosticText(value.code) &&
        ["info","warning","error"].includes(value.severity) &&
        (value.message === undefined || diagnosticText(value.message)) &&
        (value.firstAt === undefined || integerIn(value.firstAt, 0, Number.MAX_SAFE_INTEGER)) &&
        (value.lastAt === undefined || integerIn(value.lastAt, 0, Number.MAX_SAFE_INTEGER)) &&
        (value.count === undefined || integerIn(value.count, 0, 0xffffffff))))) return false;
  return true;
}
function validResourceNumber(value) {
  return value === null || integerIn(value, 0, Number.MAX_SAFE_INTEGER);
}
function validResourceProcess(value) {
  return exactKeys(value, ["pid","parentPid","name","role","workingSetBytes","privateBytes",
    "gpuDedicatedBytes","gpuSharedBytes"]) &&
    integerIn(value.pid, 0, 0xffffffff) && integerIn(value.parentPid, 0, 0xffffffff) &&
    typeof value.name === "string" && value.name.length > 0 && value.name.length <= 260 &&
    resourceRoles.includes(value.role) &&
    ["workingSetBytes","privateBytes","gpuDedicatedBytes","gpuSharedBytes"].every(key => validResourceNumber(value[key]));
}
function validResourceGroup(value) {
  return exactKeys(value, ["workingSetBytes","privateBytes","gpuDedicatedBytes","gpuSharedBytes",
    "processCount","coverage","processes"]) &&
    ["workingSetBytes","privateBytes","gpuDedicatedBytes","gpuSharedBytes"].every(key => validResourceNumber(value[key])) &&
    integerIn(value.processCount, 0, 4096) && resourceCoverages.includes(value.coverage) &&
    Array.isArray(value.processes) && value.processes.length <= 4096 && value.processes.every(validResourceProcess);
}
function validResourceSnapshot(m) {
  return exactKeys(m, ["version","type","schemaVersion","sampledAt","shell","webview","music",
    "gpu","wallpaper","nonWallpaper","processes"]) &&
    m.schemaVersion === 1 &&
    exactKeys(m.sampledAt, ["low","high"]) &&
    integerIn(m.sampledAt.low, 0, 0xffffffff) && integerIn(m.sampledAt.high, 0, 0xffffffff) &&
    ["shell","webview","music","gpu","wallpaper","nonWallpaper"].every(key => validResourceGroup(m[key])) &&
    Array.isArray(m.processes) && m.processes.length <= 4096 && m.processes.every(validResourceProcess);
}
const taskbarHideBehaviors = ['auto-hide','fully-hidden'];
function validTaskbarCommand(parts) {
  const [, action, value] = parts;
  if (parts.length === 2) return action === 'reset';
  if (parts.length !== 3) return false;
  if (action === 'hideBehavior') return taskbarHideBehaviors.includes(value);
  return ['enabled','transparent','autoHide'].includes(action) && typeof value === 'boolean';
}
function validTaskbarState(m) {
  return exactKeys(m,['version','type','enabled','running','transparentTaskbar','autoHideTaskbar','hideBehavior',
    'applying','pendingRecovery','taskbars','mode','error','loadStatus','revision'],
    ['effectStatus','taskbarType','stage','hresult','registeredTaskbars','backgrounds','appliedTaskbars',
      'hideApplied','effectiveAutoHide','fullyHidden','autoHideDemand']) &&
    ['enabled','running','transparentTaskbar','autoHideTaskbar','applying','pendingRecovery'].every(key=>typeof m[key]==='boolean') &&
    ['hideApplied','effectiveAutoHide','fullyHidden','autoHideDemand'].every(key=>!Object.hasOwn(m,key)||typeof m[key]==='boolean') &&
    (!Object.hasOwn(m,'effectStatus')||['inactive','initializing','applied','pending','failed'].includes(m.effectStatus)) &&
    (!Object.hasOwn(m,'taskbarType')||['unknown','classic','mixed','xaml','hidden'].includes(m.taskbarType)) &&
    (!Object.hasOwn(m,'stage')||(typeof m.stage==='string'&&m.stage.length<=96)) &&
    (!Object.hasOwn(m,'hresult')||integerIn(m.hresult,-2147483648,2147483647)) &&
    ['registeredTaskbars','backgrounds','appliedTaskbars'].every(key=>!Object.hasOwn(m,key)||integerIn(m[key],0,32)) &&
    taskbarHideBehaviors.includes(m.hideBehavior) &&
    integerIn(m.taskbars,0,32) && integerIn(m.revision,0,Number.MAX_SAFE_INTEGER) &&
    ['unavailable','classic','windows11-x64','windows11-arm64'].includes(m.mode) &&
    ['fresh','loaded','failed'].includes(m.loadStatus) && taskbarErrors.includes(m.error);
}
export function validHostMessage(m) {
  if(m?.type==='glass-settings-state')return validGlassSettingsState(m);
  if(m?.type==='island-notifications-state')return validIslandNotificationState(m);
  if (!m || m.version !== 1) return false;
  if (m.type === "todo-board-state") return validTodoBoardState(m);
  if (m.type === 'dock-state') return validDockState(m);
  if (m.type === 'dynamicIsland-state') {
    if(!Object.hasOwn(m,'glowStyle'))return validIslandState(m);
    const {glowStyle,...snapshot}=m;
    return validGlowStyle(glowStyle)&&validIslandState(snapshot);
  }
  if (m.type === "app-settings-state") return validApplicationSettingsState(m);
  if (m.type === "music-desktop-state") return validMusicDesktopMessage(m);
  if (m.type === "resource-snapshot") return validResourceSnapshot(m);
  if (m.type === "diagnostics-state") return validDiagnosticsState(m);
  if (m.type === "diagnostic-report-state") return exactKeys(m,["version","type","status"],["action","file","error","checks"]) &&
    ["working","done","failed"].includes(m.status) &&
    (!Object.hasOwn(m,"action") || ["create","copy","self-check"].includes(m.action)) &&
    (!Object.hasOwn(m,"checks") || (Array.isArray(m.checks) && m.checks.length <= 16 && m.checks.every(check =>
      exactKeys(check,["id","status","title","detail","fix"]) && ["ok","problem","unknown"].includes(check.status) &&
      ["id","title","detail","fix"].every(key => typeof check[key] === "string" && check[key].length <= 2000)))) &&
    (!Object.hasOwn(m,"file") || (typeof m.file === "string" && m.file.length <= 260)) &&
    (!Object.hasOwn(m,"error") || (typeof m.error === "string" && m.error.length <= 240));
  if (m.type === "visibility") return exactKeys(m,["version","type","visible"],["generation","present"]) &&
    typeof m.visible === "boolean" &&
    (!Object.hasOwn(m,"generation") || integerIn(m.generation,1,0xffffffff)) &&
    (!Object.hasOwn(m,"present") || typeof m.present === "boolean");
  if (m.type === "window") return typeof m.fullscreen === "boolean";
  if (m.type === "navigate") return m.page === "applicationSettings"
    ? exactKeys(m,["version","type","page","section"]) && ["general","performance","about"].includes(m.section)
    : m.page==='dynamicIsland'?exactKeys(m,['version','type','page'],['section'])&&
      (!Object.hasOwn(m,'section')||m.section==='notifications'||islandStyleWidgets.includes(m.section))
    : m.page==="music"&&m.section==="desktop"?exactKeys(m,["version","type","page","section"])
    : exactKeys(m,["version","type","page"]) && ["clock","calendar","performance","deviceBattery","pomodoro","countdown","moments","spectrum","almanac","todayTodo","weather","organizer","icons","taskbar","dock"].includes(m.page);
  if (m.type === 'taskbar-state') return validTaskbarState(m);
  if(m.type==='icons-state') {
    return exactKeys(m,['version','type','enabled','running','enableAutoHide','autoHideDelay','showIconsOnAnyInput',
      'manuallyHidden','desktops','autoHidden','pendingRestores','loadStatus','error','result','saved']) &&
      ['enabled','running','enableAutoHide','showIconsOnAnyInput','manuallyHidden','saved'].every(k=>typeof m[k]==='boolean') &&
      Number.isInteger(m.autoHideDelay)&&m.autoHideDelay>=3&&m.autoHideDelay<=60 &&
      ['desktops','autoHidden','pendingRestores'].every(k=>Number.isInteger(m[k])&&m[k]>=0&&m[k]<=8) &&
      m.autoHidden<=m.desktops && (!m.running||m.enabled) &&
      ['fresh','loaded','recovered','failed'].includes(m.loadStatus) &&
      ['','runtime','save','rollback','input-busy','visibility'].includes(m.error) &&
      ['snapshot','applied'].includes(m.result) &&
      // saved acknowledges persistence; the policy's visibility request can
      // still fail after that commit. Do not turn it into a save failure or
      // discard the reply and its saved preferences.
      (!m.saved||(m.result==='applied'&&m.loadStatus==='loaded'&&
        (m.error===''||(m.error==='visibility'&&m.enabled&&m.running))));
  }
  if (m.type === "organizer-state") {
    const required=[...widgetKeys,"title","count","mode","layout","collections"];
    const optional=["iconScale","iconSpacing","showNames","hoverMagnify","instance","instances","collectNew","selectedCollectionId"];
    if(!exactKeys(m,required,Object.keys(m).filter(key=>optional.includes(key))) ||
      ((m.instance !== undefined || m.instances !== undefined) && !validInstances(m,organizerMaxCollections)) ||
      (Object.hasOwn(m,"collectNew")&&typeof m.collectNew!=="boolean") ||
      (Object.hasOwn(m,"iconScale")&&!integerIn(m.iconScale,50,200)) ||
      (Object.hasOwn(m,"iconSpacing")&&!integerIn(m.iconSpacing,0,24)) ||
      (Object.hasOwn(m,"showNames")&&typeof m.showNames!=="boolean") ||
      (Object.hasOwn(m,"hoverMagnify")&&typeof m.hoverMagnify!=="boolean"))return false;
    const title=value=>typeof value==="string"&&value.length>0&&[...value].length<=organizerMaxTitleLength;
    const collapsed=m.mode==="collapsed";
    if(!validWidgetState(m,collapsed?44:216,120,["","runtime","save","rollback","editor","open","invalid","target","recycle","limit"],1200,720) ||
      (collapsed && (m.width!==260 || m.height!==44)) || !title(m.title) ||
      !integerIn(m.count,0,Number.MAX_SAFE_INTEGER) || !["expanded","collapsed"].includes(m.mode) || !["icons","list"].includes(m.layout) ||
      !Array.isArray(m.collections) || m.collections.length<1 || m.collections.length>organizerMaxCollections)return false;
    const ids=new Set();
    for(const collection of m.collections) {
      if(!exactKeys(collection,["id","title","enabled","running","count"]) ||
        !organizerCollectionId(collection.id) ||
        ids.has(collection.id) || !title(collection.title) || typeof collection.enabled!=="boolean" ||
        typeof collection.running!=="boolean" || !integerIn(collection.count,0,Number.MAX_SAFE_INTEGER))return false;
      ids.add(collection.id);
    }
    const main=m.collections.find(collection=>collection.id==="default");
    const selected=Object.hasOwn(m,"selectedCollectionId")
      ?m.collections.find(collection=>collection.id===m.selectedCollectionId):main;
    return !!main && main.enabled===m.enabled && !!selected && selected.title===m.title && selected.count===m.count;
  }
  if (m.type === "weather-state") {
    const required=[...widgetKeys,"city","loading","weatherError","cacheWriteFailed","hasWeather","systemLocation","instance","instances"];
    if(!validInstances(m))return false;
    const data=["source","fetchedAt","sourceUpdatedAt","validAt","remainingDay"];
    if(!exactKeys(m,required,["style",...(m.hasWeather?[...data,"approximateLocation"]:[])]))return false;
    if(m.style!==undefined&&!["1","2","3","4"].includes(m.style))return false;
    return validWidgetState(m,152) && validWeatherCity(m.city) &&
      ["loading","cacheWriteFailed","hasWeather"].every(key=>typeof m[key]==="boolean") &&
      ["","location","unavailable","retry-delayed","cancelled"].includes(m.weatherError) &&
      ["on","off","unknown"].includes(m.systemLocation) &&
      (!Object.hasOwn(m,"approximateLocation") || (m.city==="auto" && typeof m.approximateLocation==="boolean")) &&
      (!m.hasWeather || (data.every(key=>Object.hasOwn(m,key)) &&
        ["qweather","met-norway"].includes(m.source) && typeof m.remainingDay==="boolean" &&
        ["fetchedAt","sourceUpdatedAt","validAt"].every(key=>Number.isSafeInteger(m[key])&&m[key]>=0)));
  }
  if (m.type === "pomodoro-state") {
    // A strip or a square; the timer's own settings and what it is doing now.
    return exactKeys(m,[...widgetKeys,"style","color","focus","shortBreak","longBreak","rounds","autoStart","sound","phase","timing","round","completed","remaining","instance","instances"]) &&
      validInstances(m) && validWidgetState(m,152,152) && styleIn(m.style,pomodoroStyleCount) && hexColor(m.color) &&
      integerIn(m.focus,1,120) && integerIn(m.shortBreak,1,60) && integerIn(m.longBreak,1,60) && integerIn(m.rounds,2,8) &&
      typeof m.autoStart==="boolean" && typeof m.sound==="boolean" && typeof m.timing==="boolean" &&
      ["focus","shortBreak","longBreak"].includes(m.phase) && integerIn(m.round,1,8) && integerIn(m.completed,0,10000) && integerIn(m.remaining,0,7200);
  }
  if (m.type === "moments-state") {
    // The files are named, never given by path: the page only lists them.
    return exactKeys(m,[...widgetKeys,"style","interval","shuffle","items","instance","instances"]) &&
      validInstances(m) && validWidgetState(m,152,152) && ["1","2"].includes(m.style) && integerIn(m.interval,3,600) &&
      typeof m.shuffle==="boolean" && Array.isArray(m.items) && m.items.length<=60 &&
      m.items.every(item=>exactKeys(item,["name","video"]) && typeof item.name==="string" && item.name.length<=260 && typeof item.video==="boolean");
  }
  if (m.type === "deviceBattery-state") {
    const validDevice = d => exactKeys(d, ["key","originalName","name","via","kind","percent","detail","levelText","charging","full","asleep","connected","isSystemBattery","hidden","brandColor","subBatteries"]) &&
      ["key","originalName","name","via","kind","detail","levelText"].every(k => typeof d[k] === "string" && d[k].length <= 256) &&
      integerIn(d.percent, -1, 100) &&
      ["charging","full","asleep","connected","isSystemBattery","hidden"].every(k => typeof d[k] === "boolean") &&
      integerIn(d.brandColor, 0, 0xffffff) && Array.isArray(d.subBatteries) && d.subBatteries.length <= 8;
    return exactKeys(m, [...widgetKeys,"style","pollInterval","includeSystemBattery","showSleeping","showDisconnected","brandColors","autoDetectUnknown","pauseOnFullscreen","pauseOnMaximized","initialPollDone","devices"]) &&
      validWidgetState(m, 64, 160) && ["1","2","3"].includes(m.style) &&
      [30,60,120,300].includes(m.pollInterval) &&
      ["includeSystemBattery","showSleeping","showDisconnected","brandColors","autoDetectUnknown","pauseOnFullscreen","pauseOnMaximized","initialPollDone"].every(k => typeof m[k] === "boolean") &&
      Array.isArray(m.devices) && m.devices.length <= 128 && m.devices.every(validDevice);
  }
  if (m.type === "countdown-state") {
    return exactKeys(m,[...widgetKeys,"style","color","accent","preset","title","date","yearly","mode","days","set","instance","instances"]) &&
      validInstances(m) && validWidgetState(m,152,152) && styleIn(m.style,countdownStyleCount) && hexColor(m.color) && hexColor(m.accent) &&
      countdownPresets.includes(m.preset) && typeof m.title==="string" && m.title.length<=200 && integerIn(m.date,0,2932896) &&
      typeof m.yearly==="boolean" && ["down","up"].includes(m.mode) && Number.isSafeInteger(m.days) && typeof m.set==="boolean";
  }
  if (["performance-state","almanac-state","todayTodo-state"].includes(m.type)) {
    // The performance widget also reports its style and gauge colour, the
    // to-do list its panel colour: both are set from their settings pages.
    const extra=m.type==="performance-state"?["style","color","instance","instances"]:m.type==="todayTodo-state"?["color"]:["instance","instances"];
    const optional=m.type==="todayTodo-state"?["instance","instances"]:[];
    if((extra.includes("instances")||m.instance!==undefined||m.instances!==undefined)&&
       !validInstances(m,m.type==="todayTodo-state"?32:16))return false;
    return exactKeys(m,[...widgetKeys,...extra],optional) && validWidgetState(m,152,m.type==="todayTodo-state"?220:m.type==="performance-state"?152:320) &&
      (!extra.includes("style") || ["1","2","3"].includes(m.style)) && (!extra.includes("color") || hexColor(m.color));
  }
  if (m.type === "spectrum-state") {
    // A bare widget over the wallpaper: no material, wide and short bounds.
    const window={...m,material:"liquid-glass"};
    const bar=value=>exactKeys(value,["barWidth","barGap"]) && integerIn(value.barWidth,2,24) && integerIn(value.barGap,0,12);
    return exactKeys(m,[...widgetKeys,"style","scale","pulse","blocks","waves","color","instance","instances"]) && validInstances(m) && hexColor(m.color) && m.material==="none" &&
      ["pulse","blocks","waves"].includes(m.style) && integerIn(m.scale,50,300) && bar(m.pulse) && bar(m.blocks) && bar(m.waves) &&
      validWidgetState(window,60,200,undefined,2640,600);
  }
  if (m.type === "calendar-settings") return validCalendarMessage(m);
  if (m.type === "reminder-status") return exactKeys(m,["version","type","available"]) && typeof m.available === "boolean";
  if (m.error !== undefined && !["", "save", "runtime", "rollback"].includes(m.error)) return false;
  if (m.clock?.running !== undefined && typeof m.clock.running !== "boolean") return false;
  if (m.clock?.scale !== undefined && (!Number.isInteger(m.clock.scale) || m.clock.scale < 40 || m.clock.scale > 300 || m.clock.scale % 10)) return false;
  if ((m.clock?.width !== undefined || m.clock?.height !== undefined) &&
      ![m.clock.width,m.clock.height].every(value=>integerIn(value,76,720))) return false;
  for (const key of ["x", "y"]) if (m.clock?.[key] !== undefined && (!Number.isInteger(m.clock[key]) || m.clock[key] < -32768 || m.clock[key] > 32767)) return false;
  for (const [key, max] of [["alpha",255],["color",0xffffff]]) if (m.clock?.[key] !== undefined && (!Number.isInteger(m.clock[key]) || m.clock[key] < 0 || m.clock[key] > max)) return false;
  for (const key of ["locked", "customColor"]) if (m.clock?.[key] !== undefined && typeof m.clock[key] !== "boolean") return false;
  if (m.clock?.material !== undefined && !clockMaterials.includes(m.clock.material)) return false;
  // Several time widgets: which one this is and how many are on the desktop.
  if (m.type === "settings" && (m.instance !== undefined || m.instances !== undefined) && !validInstances(m)) return false;
  return (
    m.type === "settings" &&
    typeof m.clock?.enabled === "boolean" &&
    styles.includes(m.clock.style) &&
    typeof m.saved === "boolean"
  );
}
export function createBridge(webview = globalThis.window?.chrome?.webview) {
  const postScoped = (scope, action, fields, validate) => {
    if (!validate(action, fields) || typeof webview?.postMessage !== "function") return false;
    try {
      webview.postMessage({ version: 1, scope, action, ...fields });
      return true;
    } catch {
      return false;
    }
  };
  return {
    applicationSettings(action, fields = {}) {
      return postScoped("app-settings", action, fields, validApplicationSettingsCommand);
    },
    // Shared to-do store used by the island and to-do list board pages.
    todoBoard(action, fields = {}) {
      return postScoped("todo-board", action, fields, validTodoBoardCommand);
    },
    islandNotifications(action,fields={}) {
      return postScoped('island-notifications',action,fields,validIslandNotificationCommand);
    },
    // Every component's own liquid glass settings.
    glassSettings(action,fields={}) {
      return postScoped('glass-settings',action,fields,validGlassSettingsCommand);
    },
    deviceBattery(action, fields = {}) {
      const valid = (a, f) =>
        (["snapshot","refresh"].includes(a) && exactKeys(f, [])) ||
        (a === "rename" && exactKeys(f, ["key","alias"]) && typeof f.key === "string" && f.key.length > 0 && f.key.length <= 256 && typeof f.alias === "string" && f.alias.length <= 256) ||
        (a === "reset-name" && exactKeys(f, ["key"]) && typeof f.key === "string" && f.key.length > 0 && f.key.length <= 256) ||
        (a === "set-hidden" && exactKeys(f, ["key","hidden"]) && typeof f.key === "string" && f.key.length > 0 && f.key.length <= 256 && typeof f.hidden === "boolean");
      return postScoped('device-battery', action, fields, valid);
    },
    diagnostics(action) {
      if (!["snapshot", "clear"].includes(action) || typeof webview?.postMessage !== "function") return false;
      try {
        webview.postMessage({version: 1, scope: "diagnostics", action});
        return true;
      } catch {
        return false;
      }
    },
    // Creates diagnostics or opens the log folder and official troubleshooting guide.
    diagnosticReport(action, note = "") {
      if (!["create", "open-logs", "copy", "self-check", "open-help"].includes(action) || typeof note !== "string" || note.length > 1000 ||
          typeof webview?.postMessage !== "function") return false;
      try {
        webview.postMessage({version: 1, scope: "diagnostic-report", action, note});
        return true;
      } catch {
        return false;
      }
    },
    musicDesktop(action, fields = {}) {
      return postScoped('music-desktop',action,fields,validMusicDesktopCommand);
    },
    lifecycle(action, generation) {
      if (action !== "cleanup" || !integerIn(generation,1,0xffffffff) ||
        typeof webview?.postMessage !== "function") return false;
      try {
        webview.postMessage({ version: 1, scope: "lifecycle", action, generation });
        return true;
      } catch {
        return false;
      }
    },
    send(...parts) {
      const [kind, action, value] = parts;
      if(kind==="dock"&&action==="category") {
        const encoded=encodeDockCategoryCommand(parts.slice(2));
        if(!encoded||typeof webview?.postMessage!=="function") return false;
        try {
          webview.postMessage(["v1",...encoded].join("|"));
          return true;
        } catch {
          return false;
        }
      }
      if(kind==="organizer"&&action==="rename"&&parts.length===4) {
        const title=typeof parts[3]==="string"?parts[3].trim():"";
        if(!organizerCollectionId(value)||!title||title.length>2*organizerMaxTitleLength||
          [...title].length>organizerMaxTitleLength||/[\uD800-\uDFFF]/u.test(title)||
          typeof webview?.postMessage!=="function") return false;
        const hex=Array.from(new TextEncoder().encode(title),byte=>byte.toString(16).padStart(2,"0")).join("");
        try {
          webview.postMessage(["v1",kind,action,value,hex].join("|"));
          return true;
        } catch {
          return false;
        }
      }
      const allowed =
        (['dynamicIsland','island'].includes(kind) && parts.length===3 && action==='glowStyle' && validGlowStyle(value)) ||
        (['dynamicIsland','island'].includes(kind) && parts.length===3 &&
          ((action==='sizePercent' && validIslandSizePercent(value)) ||
           (action==='size' && ['small','standard','large'].includes(value)))) ||
        (kind === 'dynamicIsland' && ((parts.length===2 && ['reset','resetAppearance','expand','collapse','focus','stopFocus'].includes(action)) ||
          (parts.length===3 && ((['enabled','locked','hideFullscreen','topmost','hover','autoHide','autoPopupEnabled','capsLockHudEnabled'].includes(action) && typeof value==='boolean') ||
            (action==='shape' && ['standard','capsule'].includes(value)) ||
            (['leftWidget','rightWidget'].includes(action) && Number.isInteger(value) && value>=0 && value<=30 && value!==18) ||
            (action==='screen' && integerIn(value,0,64)) ||
            (action==='hoverDelayMs' && integerIn(value,100,1000)) ||
            (action==='expandedLayout' && validExpandedLayout(value)) ||
            (action==='countdownDate' && integerIn(value,0,2932896)) ||
            (action==='clockStyle' && ['simple','progress','digital','date','flip','pixel'].includes(value)) ||
            (action==='calendarStyle' && ['default','chinese-almanac'].includes(value)) ||
            (action==='musicStyle' && ['modern','vinyl'].includes(value)) ||
            (action==='countdownStyle' && ['standard','violet'].includes(value)) ||
            (action==='batteryStyle' && ['cards','rings','bars'].includes(value)) ||
            (action==='animationSpeed' && ['slow','normal','fast'].includes(value)) ||
            (action==='bounce' && ['subtle','normal','bouncy'].includes(value)) ||
            (action==='material' && ['none','liquid-glass','frosted-glass','acrylic'].includes(value)))))) ||
        (kind === "ready" && parts.length === 1) ||
        (kind === 'dock' && ((parts.length===2 && action==='reset') ||
          (parts.length===3 && ((['enabled','reflection','showRunning','runningPreview','showStartMenu','launchpadEnabled','categoriesEnabled','systemTray','showNotificationArea','nativeSystemPanel','nativeSystemTray','embedTrayInControlCenter','minimizeAnimation','minimizeToDock','showStatusCapsule','showStatusUsage','showStatusNetwork','showStatusVolume','showStatusBattery','showStatusBatteryPercent','showImeIndicator','showImeBadge','showTrayBadge','showClock','showStatusDate','showClockBadge','topmost','summonEnabled','summonCapture'].includes(action) && typeof value==='boolean') ||
            (action==='startMenuAction' && ['smooth','launchpad','windows'].includes(value)) ||
            (action==='bounce' && validDockBounce(value)) ||
            (action==='screen' && integerIn(value,0,64)) ||
            (action==='summonMode' && validDockSummonMode(value)) ||
            (action==='summonShortcut' && validDockSummonShortcut(value)) ||
            (['reflectionRatio','reflectionTransparency'].includes(action) && integerIn(value,0,100)) ||
            (action==='iconScale' && integerIn(value,50,120)) ||
            (action==='launchpadScale' && integerIn(value,60,140)) ||
            (action==='launchpadIconScale' && integerIn(value,50,120)) ||
            (action==='launchpadTheme' && ['dark','transparent'].includes(value)) ||
            (action==='position' && integerIn(value,0,100)) ||
            (action==='positionMode' && ['center','left','right'].includes(value)) ||
            (action==='edge' && ['bottom','top','left','right'].includes(value)) ||
            (action==='positionOffset' && integerIn(value,0,50)) ||
            (action==='bottomOffset' && integerIn(value,0,160)) ||
            (action==='iconSpacing' && integerIn(value,4,24)) ||
            (action==='material' && [...materials,'none'].includes(value)))))) ||
        (kind === 'taskbar' && validTaskbarCommand(parts)) ||
        (kind === 'icons' && ((parts.length===2&&action==='reset') ||
          (parts.length===3 && ((['enabled','autoHide','restoreOnInput'].includes(action)&&typeof value==='boolean') ||
           (action==='delay'&&Number.isInteger(value)&&value>=3&&value<=60))))) ||
        (kind === "clock" && action === "reset" && parts.length === 2) ||
        (["performance","deviceBattery","almanac","todayTodo","weather","organizer","pomodoro","countdown","moments"].includes(kind) && action === "reset" && parts.length === 2) ||
        (kind === "deviceBattery" && ((parts.length === 2 && action === "refresh") || (parts.length === 3 &&
          ((action === "style" && ["1","2","3"].includes(value)) ||
           (action === "pollInterval" && ["30","60","120","300"].includes(String(value))) ||
           (["enabled","includeSystemBattery","showSleeping","showDisconnected","brandColors","autoDetectUnknown","pauseOnFullscreen","pauseOnMaximized"].includes(action) && typeof value === "boolean") ||
           (action === "material" && materials.includes(value)))))) ||
        (kind === "moments" && ((parts.length === 2 && ["add","clear"].includes(action)) || (parts.length === 3 &&
          ((action === "style" && ["1","2"].includes(value)) || (action === "interval" && integerIn(value,3,600)) ||
           (action === "remove" && integerIn(value,1,60)) || (["enabled","shuffle"].includes(action) && typeof value === "boolean") ||
           (action === "material" && materials.includes(value)))))) ||
        (kind === "pomodoro" && ((parts.length === 2 && ["toggle","skip","restart","color"].includes(action)) || (parts.length === 3 &&
          ((action === "style" && styleIn(value,pomodoroStyleCount)) || (action === "focus" && integerIn(value,1,120)) ||
           (["shortBreak","longBreak"].includes(action) && integerIn(value,1,60)) || (action === "rounds" && integerIn(value,2,8)) ||
           (["enabled","autoStart","sound"].includes(action) && typeof value === "boolean") || (action === "material" && materials.includes(value)))))) ||
        (kind === "countdown" && ((parts.length === 2 && ["edit","color","accent"].includes(action)) || (parts.length === 3 &&
          ((action === "style" && styleIn(value,countdownStyleCount)) || (action === "preset" && countdownPresets.includes(value)) ||
           (action === "mode" && ["down","up"].includes(value)) || (action === "date" && integerIn(value,0,2932896)) ||
           (["enabled","yearly"].includes(action) && typeof value === "boolean") || (action === "material" && materials.includes(value)))))) ||
        (kind === "performance" && action === "resource-snapshot" && parts.length === 2) ||
        (kind === "performance" && action === "style" && parts.length === 3 && ["1","2","3"].includes(value)) ||
        (["weather","performance","almanac","calendar","clock","spectrum","organizer","pomodoro","countdown","moments","todayTodo"].includes(kind) &&
          action === "instance" && parts.length === 3 && integerIn(value,1,kind==="organizer"?organizerMaxCollections:kind==="todayTodo"?32:16)) ||
        (["performance","spectrum","todayTodo","clock"].includes(kind) && action === "color" && parts.length === 2) ||
        (kind === "clock" && parts.length === 2 && ["position","center","centerHorizontal"].includes(action)) ||
        (kind === "clock" && action === "scale" && parts.length === 3 && integerIn(value,40,300)) ||
        (["weather","almanac","performance","deviceBattery","todayTodo","calendar","moments","pomodoro","countdown"].includes(kind) &&
          action === "scale" && parts.length === 3 && integerIn(value,50,300)) ||
        (kind === "spectrum" && ((parts.length===2 && action==="reset") ||
          (parts.length===3 && ((action==="enabled" && typeof value==="boolean") ||
            (action==="style" && ["pulse","blocks","waves"].includes(value)) || (action==="size" && integerIn(value,50,300)))) ||
          (parts.length===4 && ["pulse","blocks","waves"].includes(action) && ((value==="barWidth" && integerIn(parts[3],2,24)) ||
            (value==="barGap" && integerIn(parts[3],0,12)))))) ||
        (kind === "weather" && action === "refresh" && parts.length === 2) ||
        (kind === "weather" && action === "location-settings" && parts.length === 2) ||
        (kind === "weather" && action === "city" && parts.length === 3 && validWeatherCity(value)) ||
        (kind === "weather" && action === "style" && parts.length === 3 && ["1","2","3","4"].includes(value)) ||
        (kind === "organizer" && action === "rename" && parts.length === 2) ||
        (kind === "organizer" && action === "iconScale" && parts.length === 3 && integerIn(value,50,200)) ||
        (kind === "organizer" && action === "iconSpacing" && parts.length === 3 && integerIn(value,0,24)) ||
        (["performance","almanac","todayTodo","weather","organizer"].includes(kind) && parts.length === 3 &&
          ((action === "enabled" && typeof value === "boolean") ||
           (kind === "organizer" && ["showNames","hoverMagnify","collectNew"].includes(action) && typeof value === "boolean") ||
           (action === "material" && (materials.includes(value)||(kind==="todayTodo"&&value==="solid"))))) ||
        (kind === "calendar" && parts.length === 2 && ["panelColor","textColor","highlightColor","reset"].includes(action)) ||
        (kind === "calendar" && parts.length === 3 &&
          ((action === "enabled" && typeof value === "boolean") ||
           (action === "theme" && themes.includes(value)) || (action === "material" && calendarMaterials.includes(value)))) ||
        (kind === "window" &&
          parts.length === 2 &&
          ["minimize", "maximize", "close", "drag", "dropzone-local", "dropzone-music", "dropzone-none"].includes(action)) ||
        (kind === "clock" &&
          parts.length === 3 &&
          ((action === "enabled" && typeof value === "boolean") ||
            (action === "style" && styles.includes(value)) ||
            (action === "material" && clockMaterials.includes(value))));
      if (!allowed || typeof webview?.postMessage !== "function") return false;
      try {
        webview.postMessage(["v1", ...parts].join("|"));
        return true;
      } catch {
        return false;
      }
    },
    resize(edge) {
      if (!["n", "s", "e", "w", "nw", "ne", "sw", "se"].includes(edge) || typeof webview?.postMessage !== "function") return false;
      try {
        webview.postMessage({ version: 1, scope: "window-resize", edge });
        return true;
      } catch {
        return false;
      }
    },
    subscribe(callback) {
      const listener = (event) => {
        if (validHostMessage(event.data)) callback(event.data);
      };
      webview?.addEventListener?.("message", listener);
      return () => webview?.removeEventListener?.("message", listener);
    },
  };
}
