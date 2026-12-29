#pragma once
#include "apps/shell/organizer_session.h"
#include "platform/windows/widget_ui/ui_font.h"
#include "platform/windows/widget_ui/direct_write_text.h"
#include "platform/windows/widget_ui/direct_write_edit.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/organizer/organizer_view.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/organizer/shell_drag.h"
#include "platform/windows/organizer/organizer_icon_protocol.h"
#include "platform/windows/organizer/organizer_icon_client.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_motion.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/organizer/desktop_organizer_source.h"
#include "core/organizer/organizer_interaction.h"
#include "platform/windows/widget_ui/native_widget_window.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/widget_ui/widget_placement.h"
#include "platform/windows/widget_ui/display_layout_memory.h"
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <filesystem>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include "vendor/nlohmann/json.hpp"

namespace lume::shell::organizer_session_internal {
// The feature supplies the stricter expanded/collapsed tracking sizes through
// WM_GETMINMAXINFO; this envelope also permits mode changes on the same HWND.
inline constexpr int ExpandedMinWidth=120;
inline constexpr int ExpandedMinHeight=216;
inline constexpr int ExpandedMaxWidth=1200;
inline constexpr int ExpandedMaxHeight=720;
inline constexpr int DefaultWidth=420,DefaultHeight=392;
inline constexpr widget::Limits Limits{DefaultWidth,DefaultHeight,ExpandedMinWidth,platform::windows::OrganizerCollapsedHeight,ExpandedMaxWidth,ExpandedMaxHeight,true};
inline constexpr UINT SearchEditor=43101,TitleEditor=43102,CheckFocus=43103,ItemEditor=43105;
inline constexpr UINT PresentEditorMessage=WM_APP+0x6b1;
inline constexpr UINT_PTR EditorCaretTimer=43104;
inline constexpr UINT_PTR DropHoverTimer=43107;
inline constexpr UINT_PTR IconRetryTimer=43108;
inline constexpr UINT_PTR ScrollBarFadeTimer=43109;
inline constexpr UINT DropHoverMilliseconds=450;
inline constexpr double ScrollBarHoldSeconds=0.85;
inline constexpr float UnfoldMilliseconds=300.f;
// Long-press a tab to lift it out of its group; release on the strip reorders
// it, outside the window detaches it, over another collection's header moves
// it into that group. While the press is held, small hand movement (TabPressSlop
// DIPs) does not start moving the whole window.
inline constexpr UINT_PTR TabPressTimer=43106;
inline constexpr UINT TabPressMilliseconds=350;
inline constexpr int TabPressSlop=10;
// Posted to the surviving target so a merge never destroys the window whose
// message handler is still on the stack.
inline constexpr UINT MergeCommand=43107;
struct EditorDib {
    HDC dc=nullptr;HBITMAP bitmap=nullptr;HGDIOBJ previous=nullptr;std::uint32_t* pixels=nullptr;
    int width=0,height=0;
    EditorDib()=default;
    EditorDib(int w,int h){Ensure(w,h);}
    ~EditorDib(){Release();}
    EditorDib(const EditorDib&)=delete;
    EditorDib& operator=(const EditorDib&)=delete;
    bool Ensure(int w,int h){
        if(w<=0||h<=0){Release();return false;}
        if(pixels&&width==w&&height==h)return true;
        Release();
        dc=CreateCompatibleDC(nullptr);if(!dc)return false;
        BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=w;info.bmiHeader.biHeight=-h;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
        void* bits=nullptr;bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        if(!bitmap||!bits){Release();return false;}
        previous=SelectObject(dc,bitmap);
        pixels=static_cast<std::uint32_t*>(bits);
        width=w;height=h;
        return true;
    }
    void Release(){
        if(previous&&dc)SelectObject(dc,previous);
        previous=nullptr;
        if(bitmap)DeleteObject(bitmap);
        bitmap=nullptr;
        if(dc)DeleteDC(dc);
        dc=nullptr;
        pixels=nullptr;width=height=0;
    }
};
std::string PathKey(std::string_view text);
std::wstring Wide(std::string_view text);
double NowSeconds();
}
namespace lume::shell {
struct OrganizerSession::Impl {
    struct Entry {
        Entry(Impl& owner,std::string id);
        ~Entry();
        organizer::Collection* Collection();
        const organizer::Collection* Collection()const;
        std::string ContentId()const;
        bool HeaderContains(POINT screen)const;
        bool WindowContains(POINT screen)const;
        void SyncTabs();
        const organizer::Collection* Host()const;
        bool Locked()const;
        void Activate(std::size_t index);
        void CycleTab(bool back);
        void MoveWindow(HWND hwnd,LPARAM l);
        std::string TabId(std::size_t index)const;
        bool Collapsed()const;
        std::optional<platform::windows::WidgetRect> RevealBounds(float w,float h)const;
        platform::windows::OrganizerPoint ContentPoint(float x,float y)const;
        platform::windows::OrganizerLayout Layout()const;
        std::vector<std::size_t> VisibleIndices()const;
        std::vector<std::string> ItemIds(bool visibleOnly=false)const;
        void SyncSelection();
        void ClearSelection();
        void SelectFocus(std::size_t index,bool control=false,bool shift=false,bool preserve=false);
        platform::windows::OrganizerPoint ClientPoint(HWND hwnd,LPARAM l)const;
        bool InViewport(platform::windows::OrganizerPoint p)const;
        bool ScrollBarHit(const platform::windows::OrganizerLayout& layout,platform::windows::OrganizerPoint p,float windowWidth)const;
        void WakeScrollBar(double now);
        void DragScrollBarTo(float pointerY);
        void SyncVisualScroll();
        void RequestVBlankPaint();
        void ScheduleMotion();
        bool ApplyWheelDelta(HWND hwnd,WPARAM w,LPARAM l);
        bool DrainPendingWheel(HWND hwnd);
        void StepMotionFrame();
        void RefreshMotionSettings();
        void ConfigureFold(bool folded,const widget::Preferences& strip);
        void PreviewDrag(platform::windows::OrganizerPoint point);
        void CancelDrag();
        void CommitDrag(bool inside);
        void DropFeedback(const platform::windows::OrganizerDropFeedback& feedback);
        void MarqueeSelection(platform::windows::OrganizerPoint point);
        void RevealSelection();
        void Filter();
        bool Configure();
        void PlanIconRetry(bool visible);
        bool RefreshIcons(unsigned dpi=0,bool force=false);
        void Stop();
        void DestroyEditor();
        void RequestEditorPaint(bool resetCaret=false);
        bool PresentEditor();
        void PositionEditor();
        bool BeginItemRename(std::size_t index);
        void FinishItemRename(bool commit);
        bool BeginEditor(UINT kind);
        static LRESULT CALLBACK EditProcedure(HWND hwnd,UINT message,WPARAM w,LPARAM l);
        void FinishTitle(bool commit);
        void CloseSearch();
        void ToggleSearch();
        void ExpandTemporarily(bool focus=true);
        void CollapseTemporary();
        void CheckLostFocus();
        void ShowTabGhost(int hint);
        void PrepareExportImage();
        bool ExportDragImage(SHDRAGIMAGE* image)const;
        void ShowRemoveGhost(POINT cursor);
        bool RemoveGhostShown()const;
        void HideRemoveGhost();
        void HideTabGhost();
        void TrackLiftedTab(HWND hwnd,LPARAM l);
        void Open(std::size_t index);
        void Remove(std::size_t index);
        void RemoveSelection();
        void RemoveIds(const std::vector<std::string>& ids,std::string content={});
        std::vector<std::string> SelectedPaths() const;
        void DeleteIcons(const std::vector<std::string>& paths);
        void Command(UINT command);
        void Menu(LPARAM l);
        void MenuAt(POINT point,bool keyboardInvocation);
        void HideNameTip();
        bool CanShowNameTip(platform::windows::OrganizerHit hit)const;
        void ShowNameTip(HWND hwnd,platform::windows::OrganizerHit hit,LPARAM location);
        std::optional<LRESULT> HandleTimer(HWND hwnd, WPARAM w);
        std::optional<LRESULT> HandleKey(UINT message, WPARAM w, LPARAM l);
        LRESULT HandleFileDrop(HDROP drop);
        std::optional<LRESULT> Event(HWND hwnd,UINT message,WPARAM w,LPARAM l);
        Impl& owner;std::string id,shownId;platform::windows::OrganizerViewState view;
        POINT tabPressScreen{};bool windowMoving=false;DWORD tabPressTick=0;
        HWND tabGhost=nullptr;platform::windows::LayeredSurface ghostSurface;int ghostState=-1;
        HWND removeGhost=nullptr;platform::windows::LayeredSurface removeGhostSurface;bool removeGhostDrawn=false;
        platform::windows::WidgetBitmap exportImage;
        HWND nameTip=nullptr;platform::windows::OrganizerHit nameTipHit{};std::wstring nameTipText;
        std::optional<std::size_t> hover;std::optional<platform::windows::OrganizerHit> pressed;
        POINT pressPoint{},lastPoint{};DWORD lastClick=0;platform::windows::OrganizerHit lastHit{};
        bool stopping=false,dragging=false,titleFocused=false,menu=false,composing=false,clickCollapse=false;
        organizer::Interaction interaction;platform::windows::OrganizerMotion motion;platform::windows::OrganizerDropTarget dropTarget;HWND dropWindow=nullptr;
        std::optional<platform::windows::OrganizerPoint> pointer;platform::windows::OrganizerPoint dragOffset{};std::string dragPrimary;
        std::optional<platform::windows::WidgetRect> marquee;std::vector<std::string> marqueeBase,dragOriginal;float marqueeStartScroll=0;
        bool reducedMotion=false,motionClockActive=false,pendingInteractivePaint=false,externalDrop=false;std::size_t externalCount=0;
        RECT foldedRect{};double unfoldStartTime=0.0;float foldFrom=0;bool wasFolded=false;
        bool dropExpanded=false,dropHoverPending=false;std::string dropHoverTarget;
        ULONGLONG dropHoverDue=0;
        float searchRestoreScroll=0;std::map<std::string,float> tabScrollPositions;
        std::optional<std::size_t> renameItemIndex;
        std::string renameItemId;
        std::wstring renameOldPath,renameHiddenExt;
        float visualScroll=0.f,scrollVelocity=0.f,visualTabScroll=0.f,tabScrollVelocity=0.f;
        bool scrollAnimating=false,tabScrollAnimating=false;
        float scrollBarAlpha=0.f,scrollBarDragOffset=0.f;
        bool scrollBarAnimating=false,scrollBarHover=false,scrollBarDragging=false;
        double scrollBarHoldUntil=0.0;
        double lastMotionTime=0.0,lastScrollTime=0.0;
        platform::windows::FrameClock motionClock;
        std::vector<std::wstring> lastIconPaths;unsigned lastIconPixelSize=0;
        std::size_t lastVisibleCount=0;
        HWND editor=nullptr;UINT editorKind=0;WNDPROC editorProcedure=nullptr;HFONT font=nullptr;
        organizer_session_internal::EditorDib editorBlack,editorWhite;
        unsigned editorDpi=0;UINT editorCaretInterval=0;COLORREF editorMatte=0;
        bool editorPaintPending=false,editorPainting=false,editorCaretVisible=true;
        bool missingIcons=false,iconRetryArmed=false,iconViewportChanged=false,refreshOnReveal=false;ULONGLONG iconRetryAt=0;
        std::shared_ptr<std::atomic_bool> iconCallbackAlive=std::make_shared<std::atomic_bool>(true);
        std::shared_ptr<std::atomic_bool> iconUpdatePosted=std::make_shared<std::atomic_bool>(false);
        platform::windows::NativeWidgetWindow window;
    };
    struct SettingsInstance { const organizer::Collection* host; const organizer::Collection* tab; };
    Impl(HINSTANCE instance,std::string path,Notify notify,std::function<void()> settings,settings::IFileStore* files,OpenTarget open,DragTargets drag,bool automaticDesktop,std::vector<std::wstring> desktopRoots,ShellContextMenu shellContextMenu);
    ~Impl();
    HWND Handle(std::string_view id)const;
    bool Running()const;
    platform::windows::WidgetMaterialState MaterialState()const;
    std::vector<SettingsInstance> SettingsInstances()const;
    const organizer::Collection* Shown()const;
    uint32_t SelectedGlassScope()const;
    void Select(const std::string& hostId);
    void AssignGlassSlots();
    std::wstring State(bool applied=false,bool saved=false)const;
    void Publish(bool failed);
    void PlaceDesktopDefaults();
    bool Runtime();
    bool Restore();
    void SynchronizeDesktop(organizer::DesktopSnapshot snapshot);
    static organizer::Bounds Stored(const organizer::Collection& c,const Entry& entry,const widget::Preferences& live);
    void CaptureBounds();
    bool Apply(const std::function<void(organizer::State&)>& update);
    bool AddPaths(std::string_view collectionId,const std::vector<std::string>& paths);
    void Create(Entry& source);
    std::optional<std::wstring> RenameFromPage(const ui::OrganizerRenamePageCommand& command);
    std::optional<std::wstring> HandlePage(ui::PageCommand command);
    void Native(Entry& entry,platform::windows::WidgetAction action,const widget::Preferences& bounds);
    Entry* MergeTargetAt(const Entry& source,POINT screen);
    void HighlightMerge(const Entry& source,POINT screen);
    void EndMergeHighlight();
    void RequestMerge(std::string source,std::string target,bool tabOnly);
    void FinishMerge();
    void MoveTab(const std::string& tabId,std::size_t to);
    void Detach(Entry& entry,const std::string& tabId,POINT cursor);
    void Close(Entry& entry,bool fromMenu=false);
    void Shutdown();
    HINSTANCE instance;std::string path,error;Notify notify;std::function<void()> openSettings;OpenTarget open;DragTargets drag;ShellContextMenu shellContextMenu;MaterialSelectionHandler materialSelection;
    platform::windows::LocalSettingsFileStore localFiles;organizer::Store store;organizer::LoadedState loaded;organizer::State state;
    std::map<std::string,std::unique_ptr<Entry>> entries;bool stopped=false,applying=false,ownsShellContextMenuHost=false;
    bool exporting=false;std::optional<std::string> exportDropCollection;
    std::vector<std::unique_ptr<Entry>> retired;
    struct PendingMerge{std::string source,target;bool tabOnly=false;};
    std::optional<PendingMerge> pendingMerge;
    const bool automaticDesktop;
    // Outside the window, anything but a program window or another organizer
    // keeps the drag here with "移除"; the first point past the edge is often
    // over the clock or the window's own clear margin, not the wallpaper.
    std::function<bool(POINT)> overDesktop=[](POINT screen){return !platform::windows::OverProgram(screen);};
    bool desktopDefaultsPlaced=false;
    // The window the settings page shows; empty for the first.
    std::string selectedHost;
    bool glassSlotsAssigned=false;
    std::function<void(uint32_t)> glassInherit;
    std::function<void()> glassChanged;
    platform::windows::DesktopOrganizerSource desktopSource;
};
}
