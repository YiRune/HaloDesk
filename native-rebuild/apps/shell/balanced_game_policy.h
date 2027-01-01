#pragma once
#include "core/application_settings/application_settings.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace lume::shell {
// UI-thread transient state. Only query the executable when the foreground
// identity changes, and sample power/battery status at most every 5 seconds.
class BalancedGamePolicy {
public:
    void Configure(bool enabled,const std::vector<std::string>& paths) {
        fullscreenPause=enabled;
        batteryPause=false;
        powerSaverPause=false;
        remoteDesktopPause=false;
        gamePrograms.clear();
        for(const auto& path:paths) gamePrograms.push_back(std::filesystem::u8path(path).wstring());
        gameForeground=nullptr;
        winGame=nullptr;
        lastPowerCheck=0;
        if(!enabled) {
            idle=wasGameIdle=inFront=selectedGame=powerThrottled=false;
            resumeDesktopAt=0;
        }
    }
    void Configure(const application_settings::Preferences::PerformanceSettings& settings,
                   const std::vector<std::string>& paths) {
        fullscreenPause=settings.fullscreenBehavior=="pause";
        batteryPause=settings.batteryBehavior=="pause";
        powerSaverPause=settings.powerSaverBehavior=="pause";
        remoteDesktopPause=settings.remoteDesktopBehavior=="pause";
        gamePrograms.clear();
        for(const auto& path:paths) gamePrograms.push_back(std::filesystem::u8path(path).wstring());
        gameForeground=nullptr;
        winGame=nullptr;
        lastPowerCheck=0;
        if(!fullscreenPause) {
            wasGameIdle=inFront=selectedGame=false;
            resumeDesktopAt=0;
        }
    }
    bool Observe(const platform::windows::window_layer::Context& state,ULONGLONG now) {
        // Confirmed games keep the same Win action even when the user has
        // disabled throttling. For ambiguous borderless windows follow the
        // existing fullscreen policy. A grace period is never an input match.
        const bool fullscreen=state.exclusive || !state.fullscreen.empty();
        const bool inferred=!state.presentation && (state.exclusive || (fullscreenPause && fullscreen));
        winGame=state.foreignForeground && (inferred || SelectedGame(state.foreground)) ? state.foreground : nullptr;
        inFront=fullscreenPause && state.foreignForeground && (fullscreen || winGame);
        if(inFront) resumeDesktopAt=now+2000;
        const bool gameIdle=fullscreenPause && (inFront || (wasGameIdle && now<resumeDesktopAt));
        wasGameIdle=gameIdle;
        UpdatePowerState(now);
        idle=gameIdle || powerThrottled;
        return idle;
    }
    bool InFront() const {return inFront;}
    HWND WinGame() const {return winGame;}
    bool PauseFullscreen() const {return fullscreenPause;}
    bool PowerThrottled() const {return powerThrottled;}
private:
    void UpdatePowerState(ULONGLONG now) {
        if(!batteryPause && !powerSaverPause && !remoteDesktopPause) {
            powerThrottled=false;
            return;
        }
        if(lastPowerCheck && now-lastPowerCheck<5000) return;
        lastPowerCheck=now;
        bool throttled=false;
        if(remoteDesktopPause && GetSystemMetrics(SM_REMOTESESSION)!=0) throttled=true;
        if(!throttled && (batteryPause || powerSaverPause)) {
            SYSTEM_POWER_STATUS status{};
            if(GetSystemPowerStatus(&status)) {
                if(batteryPause && status.ACLineStatus==0) throttled=true;
                if(powerSaverPause && (status.SystemStatusFlag&1)!=0) throttled=true;
            }
        }
        powerThrottled=throttled;
    }
    bool SelectedGame(HWND foreground) {
        if(gamePrograms.empty() || !foreground)return false;
        DWORD pid=0;GetWindowThreadProcessId(foreground,&pid);
        if(foreground==gameForeground && pid==gamePid)return selectedGame;
        gameForeground=foreground;gamePid=pid;selectedGame=false;
        HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(process) {
            wchar_t path[32768];DWORD size=32768;
            if(QueryFullProcessImageNameW(process,0,path,&size))
                selectedGame=std::any_of(gamePrograms.begin(),gamePrograms.end(),[&](const auto& game){
                    return CompareStringOrdinal(game.c_str(),-1,path,static_cast<int>(size),TRUE)==CSTR_EQUAL;
                });
            CloseHandle(process);
        }
        return selectedGame;
    }
    bool fullscreenPause=true,batteryPause=false,powerSaverPause=false,remoteDesktopPause=false;
    bool idle=false,wasGameIdle=false,inFront=false,selectedGame=false,powerThrottled=false;
    HWND gameForeground=nullptr,winGame=nullptr;
    DWORD gamePid=0;
    ULONGLONG resumeDesktopAt=0,lastPowerCheck=0;
    std::vector<std::wstring> gamePrograms;
};
}
