import {initialIslandState,reduceIslandState,unavailableIslandState} from './island-state.js';
import {dockBounceDefault,dockReflectionDefaults,dockSummonModeDefault,dockSummonShortcutDefault} from './dock.js';
import {initialSystemFeatureState,reduceSystemFeatureState,unavailableSystemFeatureState} from './system-feature-state.js';
export {taskbarDisplayedPreferences} from './system-feature-state.js';

export const initialState = () => ({
  view: "desktopBeauty",
  history: [],
  query: "",
  clock: { enabled: false, style: "welfare", material: "none" },
  notes: { enabled: false, pending: false },
  calendar: { enabled:false,theme:"spacious",material:"frosted-glass",panelColor:"#2c2c2e",textColor:"#ffffff",highlightColor:"#0a84ff",locked:false,running:false },
  calendarStatus: "loading",
  calendarError: "",
  calendarLoadStatus: "loaded",
  reminderAvailable: null,
  calendarMaterialStatus: "inactive",
  performance: {enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,style:"1",color:"#ffffff"},
  pomodoro:{enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,style:"1",color:"#ffffff",
    focus:25,shortBreak:5,longBreak:15,rounds:4,autoStart:true,sound:true,phase:"focus",timing:false,round:1,completed:0,remaining:1500,instance:1,instances:1},
  pomodoroStatus:"loading",pomodoroError:"",pomodoroLoadStatus:"fresh",pomodoroMaterialStatus:"inactive",
  countdown:{enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,style:"1",color:"#ffffff",accent:"#ffffff",
    preset:"springFestival",title:"春节",date:0,yearly:false,mode:"down",days:0,set:false,instance:1,instances:1},
  countdownStatus:"loading",countdownError:"",countdownLoadStatus:"fresh",countdownMaterialStatus:"inactive",
  moments:{enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,style:"1",interval:8,shuffle:false,items:[],instance:1,instances:1},
  momentsStatus:"loading",momentsError:"",momentsLoadStatus:"fresh",momentsMaterialStatus:"inactive",
  performanceStatus:"loading",
  performanceError:"",
  performanceLoadStatus:"fresh",
  performanceMaterialStatus:"inactive",
  deviceBattery:{enabled:false,running:false,locked:false,material:"frosted-glass",width:360,height:220,style:"1",
    pollInterval:60,includeSystemBattery:true,showSleeping:true,showDisconnected:false,brandColors:false,autoDetectUnknown:false,
    pauseOnFullscreen:false,pauseOnMaximized:false,
    initialPollDone:false,devices:[]},
  deviceBatteryStatus:"loading",deviceBatteryError:"",deviceBatteryLoadStatus:"fresh",deviceBatteryMaterialStatus:"inactive",
  spectrum: {enabled:false,running:false,locked:false,width:880,height:120,style:"pulse",scale:100,
    pulse:{barWidth:9,barGap:1},blocks:{barWidth:4,barGap:1},waves:{barWidth:5,barGap:1}},
  spectrumStatus:"loading",
  spectrumError:"",
  spectrumLoadStatus:"fresh",
  resourceSnapshot:null,
  todayTodo:{enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,instance:1,instances:1},
  todayTodoStatus:"loading",todayTodoError:"",todayTodoLoadStatus:"fresh",todayTodoMaterialStatus:"inactive",
  almanac: {enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190},
  almanacStatus:"loading",
  almanacError:"",
  almanacLoadStatus:"fresh",
  almanacMaterialStatus:"inactive",
  weather: {enabled:false,running:false,locked:false,material:"frosted-glass",city:"auto",style:"1",width:400,height:190},
  weatherStatus:"loading",
  weatherError:"",
  weatherLoadStatus:"fresh",
  weatherMaterialStatus:"inactive",
  weatherData:{loading:false,error:"",hasWeather:false,cacheWriteFailed:false,systemLocation:"unknown"},
  organizer:{enabled:false,running:false,locked:false,material:"frosted-glass",width:420,height:392,title:"桌面收纳",count:0,mode:"expanded",layout:"icons",iconScale:70,iconSpacing:8,showNames:true,hoverMagnify:true,
    instance:1,instances:1,collectNew:true,
    collections:[{id:"default",title:"桌面收纳",enabled:false,running:false,count:0}]},
  organizerStatus:"loading",
  organizerPending:null,
  organizerError:"",
  organizerLoadStatus:"fresh",
  organizerMaterialStatus:"inactive",
  ...initialSystemFeatureState(),
  dock:{enabled:false,running:false,material:"liquid-glass",reflection:false,...dockReflectionDefaults,screen:1,screenCount:1,showRunning:true,runningPreview:false,showStartMenu:true,startMenuAction:'smooth',bounce:dockBounceDefault,launchpadEnabled:true,categoriesEnabled:false,categories:[],edge:'bottom',systemTray:false,showNotificationArea:true,nativeSystemPanel:false,nativeSystemTray:false,embedTrayInControlCenter:true,minimizeToDock:true,showStatusCapsule:true,showStatusUsage:true,showStatusNetwork:true,showStatusVolume:true,showStatusBattery:true,showStatusBatteryPercent:true,showImeIndicator:true,showImeBadge:true,showTrayBadge:true,showClock:true,showStatusDate:true,showClockBadge:true,topmost:false,summonEnabled:false,summonMode:dockSummonModeDefault,summonShortcutCode:dockSummonShortcutDefault,summonHotkeyRegistered:false,iconScale:100,position:50,positionMode:'center',positionOffset:0,bottomOffset:0,iconSpacing:10,launchpadScale:100,launchpadIconScale:100,launchpadTheme:'dark',pinned:0,added:0},
  dockCategoryEditor:null,
  dockStatus:"loading",dockError:"",dockLoadStatus:"fresh",dockMaterialStatus:"inactive",
  ...initialIslandState(),
  status: "loading",
  visible: true,
  fullscreen: false,
  visibilityGeneration: 0,
});
export function organizerDisplayedEnabled(state) {
  return state.organizerStatus==='saving' && typeof state.organizerPending==='boolean'
    ? state.organizerPending : state.organizer.enabled;
}
const views = [
  "desktopBeauty",
  "widgets",
  "clock",
  "calendar",
  "performance",
  "deviceBattery",
  "pomodoro",
  "countdown",
  "moments",
  "spectrum",
  "almanac",
  "todayTodo",
  "weather",
  "organizer",
  "icons",
  "taskbar",
  "dock",
  "dynamicIsland",
  "search",
  "musicDesktop",
  "applicationSettings",
  "unavailable",
];
const normalizeView = view =>
  ["home", "beauty", "overview", "wallpaperLocal", "wallpaperOfficial", "wallpaperDetail"].includes(view) ? "desktopBeauty" : view;
// Workspace aliases and host deep links all resolve to existing editors.
export function settingsRoute(destination) {
  const route = typeof destination === "string" ? {view: destination} : destination;
  let {view, tab, section, pillar} = route;
  if (view === "controlCenter") {
    view = "dock";
    pillar = "controlCenter";
  }
  if (view === "notifications" || (view === "dynamicIsland" && section === "notifications")) {
    view = "dynamicIsland";
    tab = "notifications";
    section = "";
  }
  if (view === "music") view = "musicDesktop";
  const workspaceTab = view === "beauty" || route.workspaceTab === "beauty" ? "beauty" : "overview";
  view = normalizeView(view);
  tab ||= view === "dynamicIsland" ? "home" : view === "todayTodo" ? "todo" : "settings";
  if (view === "applicationSettings" && !["general", "performance", "about"].includes(section)) section = "general";
  if (!pillar) {
    if (view === "desktopBeauty") pillar = workspaceTab;
    else if (view === "icons" || view === "taskbar") pillar = "beauty";
    else if (view === "dynamicIsland" && tab === "notifications") pillar = "notifications";
    else if (["dynamicIsland", "dock", "applicationSettings"].includes(view)) pillar = view;
    else pillar = "widgets";
  }
  return {...route, view, tab, section, workspaceTab, pillar};
}

export function reduce(state, event) {
  const featureState=reduceIslandState(state,event) ?? reduceSystemFeatureState(state,event);
  if(featureState!==undefined)return featureState;
  switch (event.type) {
    case "navigate": {
      const nextView = normalizeView(event.view);
      if (!event.previous && nextView === "musicDesktop" && state.view === "musicDesktop") return state;
      if (!event.previous && nextView === "desktopBeauty" && state.view === "desktopBeauty" && event.query === undefined) return state;
      return views.includes(nextView)
        ? {
            ...state,
            view: nextView,
            history: [...state.history, event.previous ?? state.view],
            query: event.query ?? state.query,
          }
        : state;
    }
    case "back":
      {
        const previous = state.history.at(-1);
        const view = normalizeView(previous?.view || previous || "desktopBeauty");
        return {
        ...state,
        view,
        history: state.history.slice(0, -1),
      };
      }
    case "request":
      if(event.scope==="dock")return {...state,dockStatus:"saving"};
      if (event.scope === "weather") return {...state,weatherStatus:"saving"};
      if (event.scope === "organizer") return {...state,organizerStatus:"saving",
        organizerPending:event.key==='enabled'&&typeof event.value==='boolean'?event.value:null};
      if (event.scope === "almanac") return {...state,almanacStatus:"saving"};
      if (event.scope === "todayTodo") return {...state,todayTodoStatus:"saving"};
      if (event.scope === "performance") return {...state,performanceStatus:"saving"};
      if (event.scope === "deviceBattery") return {...state,deviceBatteryStatus:"saving"};
      if (["pomodoro","countdown","moments"].includes(event.scope)) return {...state,[`${event.scope}Status`]:"saving"};
      if (event.scope === "spectrum") return {...state,spectrumStatus:"saving"};
      if (event.scope === "calendar") return { ...state, calendarStatus:"saving" };
      return { ...state, status: "saving" };
    case "unavailable":
      if(event.scope==="dock")return {...state,dockStatus:"unavailable"};
      if (event.scope === "weather") return {...state,weatherStatus:"unavailable"};
      if (event.scope === "organizer") return {...state,organizerStatus:"unavailable",organizerPending:null};
      if (event.scope === "almanac") return {...state,almanacStatus:"unavailable"};
      if (event.scope === "todayTodo") return {...state,todayTodoStatus:"unavailable"};
      if (event.scope === "performance") return {...state,performanceStatus:"unavailable",resourceSnapshot:null};
      if (event.scope === "deviceBattery") return {...state,deviceBatteryStatus:"unavailable"};
      if (["pomodoro","countdown","moments"].includes(event.scope)) return {...state,[`${event.scope}Status`]:"unavailable"};
      if (event.scope === "spectrum") return {...state,spectrumStatus:"unavailable"};
      if (event.scope === "calendar") return { ...state, calendarStatus:"unavailable" };
      if (event.scope === "all") return { ...state, status:"unavailable",...unavailableIslandState(),...unavailableSystemFeatureState(),dockStatus:"unavailable",calendarStatus:"unavailable",performanceStatus:"unavailable",deviceBatteryStatus:"unavailable",pomodoroStatus:"unavailable",countdownStatus:"unavailable",momentsStatus:"unavailable",resourceSnapshot:null,spectrumStatus:"unavailable",almanacStatus:"unavailable",todayTodoStatus:"unavailable",weatherStatus:"unavailable",organizerStatus:"unavailable",
        organizerPending:null };
      return { ...state, status: "unavailable" };
    case "host": {
      const m = event.message;
      if(m.type==="dock-state") {
        const failed=!!m.error||m.loadStatus==="failed";
        const pending=state.dockStatus==="saving"&&m.result==="snapshot"&&!failed;
        const {enabled,running,material,reflection,systemTray,iconScale,position,bottomOffset,iconSpacing,pinned,added}=m;
        const categoriesEnabled=m.categoriesEnabled??false;
        const categories=Array.isArray(m.categories)?m.categories.map(item=>({id:item.id,title:item.title,count:item.count})):[];
        const incomingEditor=Object.hasOwn(m,'categoryEditor')
          ? {id:m.categoryEditor.id,items:m.categoryEditor.items.map(item=>({token:item.token,name:item.name,member:item.member}))}
          : state.dockCategoryEditor;
        const dockCategoryEditor=categoriesEnabled&&incomingEditor&&categories.some(item=>item.id===incomingEditor.id)?incomingEditor:null;
        return {...state,dock:{enabled,running,material,reflection,screen:m.screen??1,screenCount:m.screenCount??1,...(m.screenNames?{screenNames:m.screenNames}:{}),
          reflectionRatio:m.reflectionRatio??dockReflectionDefaults.reflectionRatio,
          reflectionTransparency:m.reflectionTransparency??dockReflectionDefaults.reflectionTransparency,
          showRunning:m.showRunning??true,runningPreview:m.runningPreview??false,showStartMenu:m.showStartMenu??true,startMenuAction:m.startMenuAction??'smooth',bounce:m.bounce??dockBounceDefault,launchpadEnabled:m.launchpadEnabled??true,categoriesEnabled,categories,edge:m.edge??'bottom',systemTray,showNotificationArea:m.showNotificationArea??true,nativeSystemPanel:m.nativeSystemPanel??false,nativeSystemTray:m.nativeSystemTray??m.nativeSystemPanel??false,embedTrayInControlCenter:m.embedTrayInControlCenter??true,...(typeof m.minimizeAnimation==='boolean'?{minimizeAnimation:m.minimizeAnimation}:{}),minimizeToDock:m.minimizeToDock??true,showStatusCapsule:m.showStatusCapsule??true,showStatusUsage:m.showStatusUsage??true,showStatusNetwork:m.showStatusNetwork??true,showStatusVolume:m.showStatusVolume??true,showStatusBattery:m.showStatusBattery??true,showStatusBatteryPercent:m.showStatusBatteryPercent??true,showImeIndicator:m.showImeIndicator??true,showImeBadge:m.showImeBadge??true,showTrayBadge:m.showTrayBadge??true,showClock:m.showClock??true,showStatusDate:m.showStatusDate??m.showClock??true,showClockBadge:m.showClockBadge??true,topmost:m.topmost??false,summonEnabled:m.summonEnabled??false,summonMode:m.summonMode??dockSummonModeDefault,summonShortcutCode:m.summonShortcutCode??dockSummonShortcutDefault,summonHotkeyRegistered:m.summonHotkeyRegistered??false,iconScale,position,positionMode:m.positionMode??'center',positionOffset:m.positionOffset??0,bottomOffset,iconSpacing,launchpadScale:m.launchpadScale??100,launchpadIconScale:m.launchpadIconScale??100,launchpadTheme:m.launchpadTheme??'dark',pinned,added},
          dockCategoryEditor,
          dockError:m.error,dockLoadStatus:m.loadStatus,dockMaterialStatus:m.materialStatus,
          dockStatus:pending?"saving":failed?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if(m.type==="organizer-state") {
        const pending=state.organizerStatus==="saving"&&m.result==="snapshot";
        return {...state,organizer:{enabled:m.enabled,running:m.running,locked:m.locked,material:m.material,width:m.width,height:m.height,title:m.title,count:m.count,mode:m.mode,layout:m.layout,iconScale:m.iconScale??100,iconSpacing:m.iconSpacing??8,showNames:m.showNames??true,hoverMagnify:m.hoverMagnify??true,instance:m.instance??1,instances:m.instances??1,collectNew:m.collectNew??true,selectedCollectionId:m.selectedCollectionId??'default',collections:m.collections.map(collection=>({...collection}))},
          organizerError:m.error,organizerLoadStatus:m.loadStatus,organizerMaterialStatus:m.materialStatus,
          organizerPending:pending?state.organizerPending:null,
          organizerStatus:pending?"saving":m.error||m.loadStatus==="failed"?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if(m.type==="weather-state") {
        const pending=state.weatherStatus==="saving"&&m.result==="snapshot";
        const {enabled,running,locked,material,width,height,city,style="1"}=m;
        return {...state,weather:{enabled,running,locked,material,width,height,city,style,instance:m.instance,instances:m.instances},
          weatherError:m.error,weatherLoadStatus:m.loadStatus,weatherMaterialStatus:m.materialStatus,
          weatherStatus:pending?"saving":m.error||m.loadStatus==="failed"?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle",
          weatherData:{loading:m.loading,error:m.weatherError,cacheWriteFailed:m.cacheWriteFailed,hasWeather:m.hasWeather,systemLocation:m.systemLocation,
            approximateLocation:m.approximateLocation??false,
            source:m.source,fetchedAt:m.fetchedAt,sourceUpdatedAt:m.sourceUpdatedAt,validAt:m.validAt,remainingDay:m.remainingDay}};
      }
      if(["pomodoro-state","countdown-state","moments-state","deviceBattery-state"].includes(m.type)) {
        const scope=m.type.slice(0,-"-state".length);
        const pending=state[`${scope}Status`]==="saving" && m.result==="snapshot";
        const {version,type,materialStatus,loadStatus,error,result,saved,...values}=m;
        return {...state,[scope]:values,
          [`${scope}Error`]:error,[`${scope}LoadStatus`]:loadStatus,[`${scope}MaterialStatus`]:materialStatus,
          [`${scope}Status`]:pending?"saving":error||loadStatus==="failed"?"error":saved?"saved":loadStatus==="recovered"?"recovered":"idle"};
      }
      if(["performance-state","almanac-state","todayTodo-state"].includes(m.type)) {
        const scope=m.type==="todayTodo-state"?"todayTodo":m.type==="almanac-state"?"almanac":"performance";
        const pending=state[`${scope}Status`]==="saving" && m.result==="snapshot";
        const {enabled,running,locked,material,width,height}=m;
        const many={instance:m.instance??1,instances:m.instances??1};
        const look={...(scope==="performance"?{style:m.style,color:m.color}:scope==="todayTodo"?{color:m.color}:{}),...many};
        return {...state,[scope]:{enabled,running,locked,material,width,height,...look},
          [`${scope}Error`]:m.error,[`${scope}LoadStatus`]:m.loadStatus,[`${scope}MaterialStatus`]:m.materialStatus,
          [`${scope}Status`]:pending?"saving":m.error||m.loadStatus==="failed"?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if (m.type === "spectrum-state") {
        const pending=state.spectrumStatus==="saving" && m.result==="snapshot";
        const {enabled,running,locked,width,height,style,scale,pulse,blocks,waves,color}=m;
        return {...state,spectrum:{enabled,running,locked,width,height,style,scale,color,instance:m.instance,instances:m.instances,pulse:{...pulse},blocks:{...blocks},waves:{...waves}},
          spectrumError:m.error,spectrumLoadStatus:m.loadStatus,
          spectrumStatus:pending?"saving":m.error||m.loadStatus==="failed"?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if (m.type === "resource-snapshot") return {...state,resourceSnapshot:m};
      if (m.type === "reminder-status") return {...state,reminderAvailable:m.available};
      if (m.type === "calendar-settings") {
        const result=m.result ?? (m.saved ? "applied" : "snapshot");
        const loadStatus=m.loadStatus ?? "loaded";
        const error=m.error || (result === "cancelled" ? state.calendarError : "");
        const pending=state.calendarStatus==="saving" && m.result==="snapshot" && !error && loadStatus!=="failed";
        return { ...state, calendar:{panelColor:'#2c2c2e',...m.calendar,instance:m.instance??1,instances:m.instances??1},calendarError:error,calendarLoadStatus:loadStatus,calendarMaterialStatus:m.materialStatus,
          calendarStatus:pending ? "saving" : error ? "error" : m.saved ? "saved" : loadStatus === "failed" ? "error" : loadStatus === "recovered-backup" ? "recovered" : "idle" };
      }
      if (m.type === "settings")
        return {
          ...state,
          clock: { ...m.clock, instance: m.instance ?? 1, instances: m.instances ?? 1 },
          status: m.saved ? "saved" : "error",
          error: m.error || "",
        };
      if (m.type === "visibility") {
        if (Number.isSafeInteger(m.generation) && m.generation < state.visibilityGeneration) return state;
        return { ...state, visible: m.visible,
          visibilityGeneration: Number.isSafeInteger(m.generation) ? m.generation : state.visibilityGeneration };
      }
      if (m.type === "window") return { ...state, fullscreen: m.fullscreen };
      return state;
    }
    default:
      return state;
  }
}
export function searchCatalog(items, query) {
  const q = query.trim().toLocaleLowerCase();
  return items.filter((item) =>
    `${item.title} ${item.description || ""}`.toLocaleLowerCase().includes(q),
  );
}
export function createVisibilityTimer(callback, delay, clock = globalThis) {
  let handle = null;
  const stop = () => {
    if (handle !== null) {
      clock.clearInterval(handle);
      handle = null;
    }
  };
  return {
    update(nativeVisible, documentVisible) {
      if (nativeVisible && documentVisible) {
        if (handle === null) handle = clock.setInterval(callback, delay);
      } else stop();
    },
    dispose: stop,
  };
}

export function createVisibilityCleanup(cleanup, acknowledge) {
  let lastAcknowledged = 0;
  return {
    acknowledge(generation) {
      if (!Number.isSafeInteger(generation) || generation < 1 || generation <= lastAcknowledged) return false;
      cleanup(generation);
      const accepted = acknowledge(generation) === true;
      if (accepted) lastAcknowledged = generation;
      return accepted;
    },
  };
}

export function createClockPreviewTimer(callback, clock = globalThis) {
  let active = false;
  const timer = createVisibilityTimer(callback, 1000, clock);
  return {
    update({ nativeVisible, documentVisible, view, tab, previewOpen }) {
      const nextActive =
        nativeVisible &&
        documentVisible &&
        view === "clock" &&
        tab === "settings" &&
        previewOpen;
      if (nextActive && !active) callback();
      active = nextActive;
      timer.update(active, true);
    },
    dispose() {
      active = false;
      timer.dispose();
    },
  };
}

export function settingsNotice(
  status,
  { hasInlineStatus = false, previousStatus, error = "" } = {},
) {
  if (hasInlineStatus) return null;
  if (status === "error") return error === "runtime" ? "桌面时钟启动失败，请检查字体和安装文件" : error === "rollback" ? "时钟恢复失败，请重新启用组件" : "保存失败，已恢复此前设置，请重试";
  if (status === "unavailable") return "宿主未连接，设置未保存";
  if (status === "saved" && previousStatus === "saving")
    return "已应用并保存";
  return null;
}
