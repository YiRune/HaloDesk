// Host-confirmed Windows feature state. Page requests only mark an operation
// pending; they never replace confirmed preferences with optimistic values.
export const initialSystemFeatureState = () => ({
  icons:{enabled:false,running:false,enableAutoHide:false,autoHideDelay:5,showIconsOnAnyInput:true,
    manuallyHidden:false,desktops:0,autoHidden:0,pendingRestores:0},
  iconsStatus:"loading",iconsError:"",iconsLoadStatus:"fresh",
  taskbar:{enabled:false,running:false,transparentTaskbar:true,autoHideTaskbar:false,hideBehavior:'auto-hide',
    applying:false,pendingRecovery:false,taskbars:0,mode:"unavailable",effectStatus:'inactive',taskbarType:'unknown',stage:'',hresult:0,
    registeredTaskbars:0,backgrounds:0,appliedTaskbars:0,hideApplied:false,effectiveAutoHide:false,fullyHidden:false,autoHideDemand:false},
  taskbarStatus:"loading",taskbarError:"",taskbarLoadStatus:"fresh",taskbarRevision:0,taskbarRequestRevision:null,taskbarPending:null,taskbarResetKeptTransparencyOff:false,
});
export const unavailableSystemFeatureState = () => ({
  taskbarStatus:'unavailable',taskbarRequestRevision:null,taskbarPending:null,taskbarResetKeptTransparencyOff:false,
  iconsStatus:'unavailable',
});

// A requested switch position is immediate feedback, not confirmation that
// Windows applied it. Keep the last confirmed host snapshot until settlement.
export function taskbarDisplayedPreferences(state) {
  return state.taskbarStatus==='saving' && state.taskbarPending
    ? {...state.taskbar,...state.taskbarPending} : state.taskbar;
}
// Changing taskbar hiding requires turning off taskbar transparency first
// when the taskbar beautification feature is enabled. Disabled beautification
// must not be blocked by an unrelated default transparentTaskbar=true value.
export function taskbarHidingBlockedByTransparency(state) {
  return Boolean(state?.taskbar?.enabled && state?.taskbar?.transparentTaskbar);
}
export function taskbarResetChangesHiding(state) {
  const p=state?.taskbar;
  return Boolean(p && (p.autoHideTaskbar || p.hideBehavior!=='auto-hide'));
}
export function taskbarResetBlockedByTransparency(state) {
  return taskbarHidingBlockedByTransparency(state) && taskbarResetChangesHiding(state);
}
export function taskbarResetPreservesTransparencyOff(state) {
  const p=state?.taskbar;
  return Boolean(p?.enabled && !p.transparentTaskbar && taskbarResetChangesHiding(state));
}
export function taskbarResetTargetPreferences(state) {
  return {
    transparentTaskbar:!taskbarResetPreservesTransparencyOff(state),
    autoHideTaskbar:false,
    hideBehavior:'auto-hide',
  };
}

// undefined leaves routing to another feature; stale host revisions return the
// same object so callers can preserve their normal no-op behavior.
export function reduceSystemFeatureState(state,event) {
  if(event.type==='request') {
    if(event.scope==='taskbar') {
      const property={enabled:'enabled',transparent:'transparentTaskbar',autoHide:'autoHideTaskbar'}[event.key];
      const keptTransparencyOff=event.key==='reset' && taskbarResetPreservesTransparencyOff(state);
      const pending=event.key==='reset'?taskbarResetTargetPreferences(state):
        event.key==='hideBehavior'&&['auto-hide','fully-hidden'].includes(event.value)?{hideBehavior:event.value}:
        property&&typeof event.value==='boolean'?{[property]:event.value}:null;
      return {...state,taskbarStatus:'saving',taskbarRequestRevision:state.taskbarRevision,taskbarPending:pending,taskbarResetKeptTransparencyOff:keptTransparencyOff};
    }
    if(event.scope==='icons')return {...state,iconsStatus:'saving'};
  }
  if(event.type==='unavailable') {
    if(event.scope==='taskbar')return {...state,taskbarStatus:'unavailable',taskbarRequestRevision:null,taskbarPending:null,taskbarResetKeptTransparencyOff:false};
    if(event.scope==='icons')return {...state,iconsStatus:'unavailable'};
  }
  if(event.type==='host') {
    const m=event.message;
    if(m.type==="taskbar-state") {
      if(m.revision<state.taskbarRevision)return state;
      const failed=!!m.error || m.loadStatus==="failed" || m.pendingRecovery ||
        (m.enabled&&!m.running) || (!m.enabled&&m.running&&!m.autoHideDemand);
      const pending=m.applying || (state.taskbarRequestRevision!==null && m.revision<=state.taskbarRequestRevision && !failed);
      const confirmed=(!m.enabled||!m.transparentTaskbar||m.effectStatus==='applied') &&
        (!((m.enabled&&m.autoHideTaskbar)||m.autoHideDemand)||m.hideApplied===true);
      const pendingMatches=!state.taskbarPending ||
        Object.entries(state.taskbarPending).every(([key,value])=>m[key]===value);
      const completed=state.taskbarRequestRevision!==null && m.revision>state.taskbarRequestRevision && !pending && !failed && confirmed && pendingMatches && m.loadStatus==="loaded";
      const {enabled,running,transparentTaskbar,autoHideTaskbar,hideBehavior,applying,pendingRecovery,taskbars,mode}=m;
      // Hold the confirmed values only while the page's own request is in
      // flight. A host-side apply (startup Restore) reports the real
      // preferences; holding the page placeholder would show an enabled
      // feature as off until the apply completes.
      const preferences=m.applying && state.taskbarRequestRevision!==null ? {enabled:state.taskbar.enabled,transparentTaskbar:state.taskbar.transparentTaskbar,autoHideTaskbar:state.taskbar.autoHideTaskbar,hideBehavior:state.taskbar.hideBehavior} : {enabled,transparentTaskbar,autoHideTaskbar,hideBehavior};
      return {...state,taskbar:{...preferences,running,applying,pendingRecovery,taskbars,mode,
        effectStatus:m.effectStatus || (enabled&&transparentTaskbar?'pending':'inactive'),taskbarType:m.taskbarType||'unknown',stage:m.stage||'',hresult:m.hresult||0,
        registeredTaskbars:m.registeredTaskbars||0,backgrounds:m.backgrounds||0,appliedTaskbars:m.appliedTaskbars||0,
        hideApplied:m.hideApplied===true,effectiveAutoHide:m.effectiveAutoHide===true,fullyHidden:m.fullyHidden===true,autoHideDemand:m.autoHideDemand===true},
        taskbarRevision:m.revision,taskbarRequestRevision:pending?state.taskbarRequestRevision:null,
        taskbarPending:pending?state.taskbarPending:null,
        taskbarResetKeptTransparencyOff:(pending||completed)?Boolean(state.taskbarResetKeptTransparencyOff):false,
        taskbarError:m.error,taskbarLoadStatus:m.loadStatus,
        taskbarStatus:pending?"saving":failed?"error":completed?"applied":"idle"};
    }
    if(m.type==="icons-state") {
      const failed=!!m.error || m.loadStatus==="failed" || m.enabled!==m.running;
      const pending=state.iconsStatus==="saving"&&m.result==="snapshot"&&!failed;
      const {enabled,running,enableAutoHide,autoHideDelay,showIconsOnAnyInput,manuallyHidden,desktops,autoHidden,pendingRestores}=m;
      return {...state,icons:{enabled,running,enableAutoHide,autoHideDelay,showIconsOnAnyInput,manuallyHidden,desktops,autoHidden,pendingRestores},
        iconsError:m.error,iconsLoadStatus:m.loadStatus,
        iconsStatus:pending?"saving":failed?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
    }
  }
  return undefined;
}
