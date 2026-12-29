#include "platform/windows/organizer/organizer_icon_protocol.h"
#include "platform/windows/organizer/dock_shell_menu.h"
#include "platform/windows/organizer/shell_open.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include "platform/windows/windows_settings.h"
#include <windows.h>
#include <appmodel.h>
#include "platform/windows/control_center/panel_usage_process.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <wincodec.h>
#include <algorithm>
#include <cerrno>
#include <cwchar>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace lume::platform::windows::organizer_icon_ipc;
using lume::platform::windows::AppendDockShellMenu;
using lume::platform::windows::DockShellMenuAction;
using lume::platform::windows::DockShellMenuOptions;
using lume::platform::windows::ValidDockShellMenuOptions;
template<class T>struct Com {
    T* value=nullptr;
    ~Com(){if(value)value->Release();}
    T** Put(){return &value;}
    T* operator->()const{return value;}
};
struct Icon {HICON value=nullptr;~Icon(){if(value)DestroyIcon(value);}};
struct Bitmap {HBITMAP value=nullptr;~Bitmap(){if(value)DeleteObject(value);}};
HANDLE Inherited(const wchar_t* argument) {
    if(!argument||!*argument)return nullptr;
    for(auto* p=argument;*p;++p)if(*p<L'0'||*p>L'9')return nullptr;
    wchar_t* end=nullptr;
    const auto value=wcstoull(argument,&end,10);
    if(!end||*end||!value||value>UINTPTR_MAX)return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
}
bool CopyPixels(IWICImagingFactory* factory,IWICBitmapSource* source,Message& message) {
    Com<IWICFormatConverter> converted;
    UINT width=0,height=0;
    if(FAILED(source->GetSize(&width,&height))||!width||!height||width>MaxSide||height>MaxSide||
       FAILED(factory->CreateFormatConverter(converted.Put()))||
       FAILED(converted->Initialize(source,GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||
       FAILED(converted->CopyPixels(nullptr,width*4,width*height*4,
            reinterpret_cast<BYTE*>(message.pixels))))return false;
    bool visible=false;
    for(std::size_t i=0;i<static_cast<std::size_t>(width)*height;++i) {
        const auto color=message.pixels[i],alpha=color>>24;
        if(((color>>16)&255)>alpha||((color>>8)&255)>alpha||(color&255)>alpha)return false;
        visible=visible||alpha!=0;
    }
    if(!visible)return false;
    message.width=width;message.height=height;return true;
}
bool ShellImage(IWICImagingFactory* factory,const wchar_t* path,Message& message) {
#ifdef LUME_ICON_TEST_FIXTURE
    // Exercise the native resource/target fallbacks without changing Shell
    // registrations or the user's shortcuts.
    if(std::wstring_view(path).find(L"shell-unavailable")!=std::wstring_view::npos)return false;
#endif
    Com<IShellItemImageFactory> image;Com<IWICBitmap> source;Bitmap bitmap;
    const auto attributes=GetFileAttributesW(path);
    const bool folder=attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY);
    const auto flags=folder?SIIGBF_RESIZETOFIT:SIIGBF_ICONONLY;
    // Match the original organizer: the shell item owns custom shortcut icon
    // indexes and folder artwork. SHGFI_ICON bakes in a shortcut arrow and
    // returns the system large-icon metric, which is too small for 44 DIP.
    if(FAILED(SHCreateItemFromParsingName(path,nullptr,IID_PPV_ARGS(image.Put())))||
        FAILED(image->GetImage({static_cast<LONG>(message.requestedSide),
            static_cast<LONG>(message.requestedSide)},flags,&bitmap.value))||!bitmap.value)return false;
    if(SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap.value,nullptr,
        WICBitmapUsePremultipliedAlpha,source.Put()))&&CopyPixels(factory,source.value,message))return true;
    // Some folder thumbnail providers return straight-alpha pixels. Keep the
    // usual Shell icon bytes unchanged, but normalize that representation
    // when the premultiplied validation fails.
    Com<IWICBitmap> straightAlpha;
    return SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap.value,nullptr,
        WICBitmapUseAlpha,straightAlpha.Put()))&&CopyPixels(factory,straightAlpha.value,message);
}
bool ExpandIconPath(const wchar_t* path,wchar_t (&expanded)[MaxPath]) {
    const auto length=ExpandEnvironmentStringsW(path,expanded,static_cast<DWORD>(MaxPath));
    if(!length||length>MaxPath)return false;
    if(length>=3&&expanded[0]==L'"'&&expanded[length-2]==L'"'){
        std::wmemmove(expanded,expanded+1,length-3);
        expanded[length-3]=0;
    }
    return *expanded!=0;
}
bool ResourceIcon(IWICImagingFactory* factory,const wchar_t* path,int index,Message& message,bool localOnly=false) {
    wchar_t expanded[MaxPath]{};
    if(!ExpandIconPath(path,expanded))return false;
    if(localOnly) {
        if(expanded[1]!=L':'||(expanded[2]!=L'\\'&&expanded[2]!=L'/'))return false;
        const wchar_t root[]{expanded[0],L':',L'\\',L'\0'};
        const auto type=GetDriveTypeW(root);
        if(type!=DRIVE_FIXED&&type!=DRIVE_REMOVABLE&&type!=DRIVE_CDROM&&type!=DRIVE_RAMDISK)return false;
    }
    Icon icon;Com<IWICBitmap> source;
    return SUCCEEDED(SHDefExtractIconW(expanded,index,0,&icon.value,nullptr,message.requestedSide))&&icon.value&&
        SUCCEEDED(factory->CreateBitmapFromHICON(icon.value,source.Put()))&&
        CopyPixels(factory,source.value,message);
}
bool HasExtension(const wchar_t* path,const wchar_t* extension) {
    const auto* dot=wcsrchr(path,L'.');
    return dot&&_wcsicmp(dot,extension)==0;
}
bool NativeAppIcon(const wchar_t* path) {
    return HasExtension(path,L".exe")||HasExtension(path,L".ico");
}
bool PackagedAppIcon(IWICImagingFactory* factory,const wchar_t* rawPath,Message& message) {
    const std::wstring_view path(rawPath);
    std::size_t start=std::wstring_view::npos;
    for(std::size_t i=0;i+13<path.size();++i) {
        if((path[i]==L'\\'||path[i]==L'/')&&
           _wcsnicmp(path.data()+i+1,L"windowsapps",11)==0&&
           (path[i+12]==L'\\'||path[i+12]==L'/')) {
            start=i+13;
            break;
        }
    }
    if(start==std::wstring_view::npos||start>=path.size())return false;
    std::size_t end=start;
    while(end<path.size()&&path[end]!=L'\\'&&path[end]!=L'/')++end;
    if(end<=start)return false;
    const std::wstring packageFullName(path.substr(start,end-start));
    PACKAGE_INFO_REFERENCE packageInfo=nullptr;
    if(OpenPackageInfoByFullName(packageFullName.c_str(),0,&packageInfo)!=ERROR_SUCCESS||!packageInfo)return false;
    struct PackageCloser {
        PACKAGE_INFO_REFERENCE ref;
        ~PackageCloser(){ClosePackageInfo(ref);}
    } closer{packageInfo};
    UINT32 bufferLength=0,count=0;
    const LONG query=GetPackageApplicationIds(packageInfo,&bufferLength,nullptr,&count);
    if((query!=ERROR_INSUFFICIENT_BUFFER&&query!=ERROR_SUCCESS)||!bufferLength||!count)return false;
    std::vector<BYTE> buffer(bufferLength);
    if(GetPackageApplicationIds(packageInfo,&bufferLength,buffer.data(),&count)!=ERROR_SUCCESS||!count)return false;
    const auto* appIds=reinterpret_cast<const PCWSTR*>(buffer.data());
    for(UINT32 i=0;i<count;++i) {
        if(!appIds[i]||!*appIds[i])continue;
        const std::wstring app=std::wstring(L"shell:AppsFolder\\")+appIds[i];
        if(ShellImage(factory,app.c_str(),message))return true;
    }
    return false;
}
bool InternetShortcutIcon(IWICImagingFactory* factory,Message& message) {
    constexpr auto section=L"InternetShortcut";
    wchar_t icon[MaxPath]{};
    const auto length=GetPrivateProfileStringW(section,L"IconFile",L"",icon,static_cast<DWORD>(MaxPath),message.path);
    if(!length||length>=MaxPath-1)return false;
    wchar_t rawIndex[24]{};
    const auto indexLength=GetPrivateProfileStringW(section,L"IconIndex",L"0",rawIndex,ARRAYSIZE(rawIndex),message.path);
    if(!indexLength||indexLength>=ARRAYSIZE(rawIndex)-1)return false;
    wchar_t* end=nullptr;
    errno=0;
    const auto index=wcstol(rawIndex,&end,10);
    if(end==rawIndex||*end||errno==ERANGE)return false;
    // Steam and other Internet shortcuts can supply a real local icon.
    // Prefer that resource over the Shell image list's framed small icon.
    return ResourceIcon(factory,icon,static_cast<int>(index),message,true);
}
bool IsRecycleBinShortcut(const wchar_t* path) {
    if (!path || !*path) return false;
    if (_wcsicmp(path, lume::platform::windows::RecycleBinLocation) == 0) return true;
    if (!HasExtension(path, L".lnk")) return false;
    PIDLIST_ABSOLUTE recycle = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &recycle)) || !recycle) return false;
    PIDLIST_ABSOLUTE target = nullptr;
    Com<IShellLinkW> shortcut;
    Com<IPersistFile> file;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(shortcut.Put()))) &&
        SUCCEEDED(shortcut->QueryInterface(IID_PPV_ARGS(file.Put()))) &&
        SUCCEEDED(file->Load(path, STGM_READ))) {
        shortcut->GetIDList(&target);
    }
    const bool same = target && ILIsEqual(target, recycle);
    CoTaskMemFree(target);
    CoTaskMemFree(recycle);
    return same;
}
bool RecycleBinIcon(IWICImagingFactory* factory, const wchar_t* path, Message& message) {
    if (!IsRecycleBinShortcut(path)) return false;
    SHQUERYRBINFO rb{};
    rb.cbSize = sizeof(rb);
    const bool empty = SUCCEEDED(SHQueryRecycleBinW(nullptr, &rb)) && rb.i64NumItems == 0;
    SHSTOCKICONINFO sii{};
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(empty ? SIID_RECYCLER : SIID_RECYCLERFULL, SHGSI_ICONLOCATION, &sii)) &&
        sii.szPath[0] && ResourceIcon(factory, sii.szPath, sii.iIcon, message)) {
        return true;
    }
    return ShellImage(factory, lume::platform::windows::RecycleBinLocation, message);
}
bool ExtractImage(IWICImagingFactory* factory,Message& message) {
    using namespace lume::platform::windows;
    if (RecycleBinIcon(factory, message.path, message)) return true;
    if (_wcsicmp(message.path, WindowsSettingsImage().c_str()) == 0) {
        const auto app = std::wstring(L"shell:AppsFolder\\") + WindowsSettingsAppId;
        if (ShellImage(factory, app.c_str(), message)) return true;
    }
    if(HasExtension(message.path,L".lnk")) {
        Com<IShellLinkW> shortcut;Com<IPersistFile> file;
        if(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(shortcut.Put())))&&
           SUCCEEDED(shortcut->QueryInterface(IID_PPV_ARGS(file.Put())))&&
           SUCCEEDED(file->Load(message.path,STGM_READ))) {
            wchar_t raw[MaxPath]{},target[MaxPath]{};int index=0;
            const bool hasTarget=SUCCEEDED(shortcut->GetPath(raw,static_cast<int>(MaxPath),nullptr,SLGP_RAWPATH))&&
                *raw&&ExpandIconPath(raw,target);
            wchar_t icon[MaxPath]{};
            const bool hasCustom=SUCCEEDED(shortcut->GetIconLocation(icon,static_cast<int>(MaxPath),&index))&&*icon;
            // The Shell image list can wrap undersized app icons in a faint
            // square. Read the actual resource, retaining custom icon indices.
            if(hasCustom&&ResourceIcon(factory,icon,index,message))return true;
            if(hasTarget&&NativeAppIcon(target)&&(ResourceIcon(factory,target,0,message,true)||
                PackagedAppIcon(factory,target,message)))return true;
            if(ShellImage(factory,message.path,message))return true;
            return hasTarget&&(ShellImage(factory,target,message)||ResourceIcon(factory,target,0,message));
        }
    }
    if(HasExtension(message.path,L".url")&&InternetShortcutIcon(factory,message))return true;
    if(NativeAppIcon(message.path)&&ResourceIcon(factory,message.path,0,message))return true;
    if(NativeAppIcon(message.path)&&PackagedAppIcon(factory,message.path,message))return true;
    return ShellImage(factory,message.path,message)||ResourceIcon(factory,message.path,0,message);
}
void NormalizeArtwork(IWICImagingFactory* factory,Message& message) {
    const unsigned width=message.width,height=message.height,side=message.requestedSide;
    unsigned left=width,top=height,right=0,bottom=0;
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        if((message.pixels[y*width+x]>>24)<48)continue;
        left=std::min(left,x);top=std::min(top,y);right=std::max(right,x+1);bottom=std::max(bottom,y+1);
    }
    if(right<=left||bottom<=top)return;
    const auto artwork=std::max(right-left,bottom-top);
    const auto canvas=std::max(width,height);
    if(artwork*100>=canvas*86)return;
    // Keep a small margin for antialiasing and shadow around the visible art.
    const unsigned pad=std::max(1u,artwork/32);
    left=left>pad?left-pad:0;top=top>pad?top-pad:0;
    right=std::min(width,right+pad);bottom=std::min(height,bottom+pad);
    const unsigned cropWidth=right-left,cropHeight=bottom-top;
    const unsigned longest=std::max(cropWidth,cropHeight);
    const unsigned outWidth=std::max(1u,(cropWidth*side+longest/2)/longest);
    const unsigned outHeight=std::max(1u,(cropHeight*side+longest/2)/longest);
    Com<IWICBitmap> bitmap;Com<IWICBitmapClipper> clip;Com<IWICBitmapScaler> scaler;
    WICRect crop{static_cast<INT>(left),static_cast<INT>(top),static_cast<INT>(cropWidth),static_cast<INT>(cropHeight)};
    if(FAILED(factory->CreateBitmapFromMemory(width,height,GUID_WICPixelFormat32bppPBGRA,width*4,width*height*4,
            reinterpret_cast<BYTE*>(message.pixels),bitmap.Put()))||
       FAILED(factory->CreateBitmapClipper(clip.Put()))||FAILED(clip->Initialize(bitmap.value,&crop))||
       FAILED(factory->CreateBitmapScaler(scaler.Put()))||
       FAILED(scaler->Initialize(clip.value,outWidth,outHeight,WICBitmapInterpolationModeFant)))return;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(outWidth)*outHeight);
    if(FAILED(scaler->CopyPixels(nullptr,outWidth*4,outWidth*outHeight*4,reinterpret_cast<BYTE*>(pixels.data()))))return;
    std::copy(pixels.begin(),pixels.end(),message.pixels);message.width=outWidth;message.height=outHeight;
}
bool Extract(Message& message) {
    Com<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.Put())))||!ExtractImage(factory.value,message))return false;
    NormalizeArtwork(factory.value,message);
    return true;
}
constexpr UINT ShellCommandFirst=1,ShellCommandLast=0x7fff;
constexpr UINT DockCommandBase=0x8000;
constexpr wchar_t ShellMenuOwnerClass[]=L"LumeShellContextMenuOwner";
struct PidlList {
    std::vector<PIDLIST_ABSOLUTE> values;
    ~PidlList(){for(const auto item:values)CoTaskMemFree(item);}
};
LRESULT CALLBACK ShellMenuOwnerProcedure(HWND hwnd,UINT message,WPARAM w,LPARAM l) {
    auto* context=reinterpret_cast<IContextMenu*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(context&&(message==WM_INITMENUPOPUP||message==WM_DRAWITEM||message==WM_MEASUREITEM)){
        Com<IContextMenu2> extended;
        if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(extended.Put())))&&
           SUCCEEDED(extended->HandleMenuMsg(message,w,l)))return 0;
    }
    if(context&&message==WM_MENUCHAR){
        Com<IContextMenu3> extended;
        if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(extended.Put())))){
            LRESULT result=0;
            if(SUCCEEDED(extended->HandleMenuMsg2(message,w,l,&result)))return result;
        }
    }
    return DefWindowProcW(hwnd,message,w,l);
}
bool ParseCoordinate(const wchar_t* text,LONG& value) {
    if(!text||!*text)return false;
    wchar_t* end=nullptr;const auto parsed=wcstol(text,&end,10);
    if(!end||*end||parsed<LONG_MIN||parsed>LONG_MAX)return false;
    value=static_cast<LONG>(parsed);return true;
}
bool ContainsMenuLabel(HMENU menu,const wchar_t* expected) {
    const auto count=GetMenuItemCount(menu);
    for(int index=0;index<count;++index){
        wchar_t label[128]{};
        if(GetMenuStringW(menu,index,label,_countof(label),MF_BYPOSITION)>0&&
           lstrcmpW(label,expected)==0)return true;
        if(const auto child=GetSubMenu(menu,index);child&&ContainsMenuLabel(child,expected))return true;
    }
    return false;
}
bool ShowShellContextMenu(HWND parent,POINT point,const std::vector<std::wstring>& paths,
                          bool probeOnly=false,DockShellMenuOptions dock={},
                          long* dockPhase=nullptr,std::uint32_t* dockSelected=nullptr) {
    if((!probeOnly&&!IsWindow(parent))||paths.empty()||paths.size()>MaxShellContextPaths)return false;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    if(FAILED(initialized))return false;
    struct Apartment {~Apartment(){CoUninitialize();}} apartment;

    PidlList allocated;
    std::vector<PCIDLIST_ABSOLUTE> identifiers;
    allocated.values.reserve(paths.size());identifiers.reserve(paths.size());
    for(const auto& path:paths){
        PIDLIST_ABSOLUTE identifier=nullptr;
        if(path.empty()||path.size()>=MaxPath||
           FAILED(SHParseDisplayName(path.c_str(),nullptr,&identifier,0,nullptr))||!identifier){
            return false;
        }
        allocated.values.push_back(identifier);identifiers.push_back(identifier);
    }
    Com<IShellItemArray> items;Com<IContextMenu> context;
    if(FAILED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(identifiers.size()),identifiers.data(),items.Put()))||
       FAILED(items->BindToHandler(nullptr,BHID_SFUIObject,IID_PPV_ARGS(context.Put())))){
        return false;
    }

    HMENU menu=CreatePopupMenu();
    if(!menu)return false;
    const auto queried=context->QueryContextMenu(menu,0,ShellCommandFirst,ShellCommandLast,CMF_NORMAL);
    if(FAILED(queried)||(dock.actions&&GetMenuItemCount(menu)<=0)){
        DestroyMenu(menu);
        return false;
    }
    const auto nativeCount=GetMenuItemCount(menu);
    if(dock.actions&&(!AppendMenuW(menu,MF_SEPARATOR,0,nullptr)||!AppendDockShellMenu(menu,dock,DockCommandBase))){
        DestroyMenu(menu);return false;
    }
    if(probeOnly){
        const auto child=dock.actions?GetSubMenu(menu,nativeCount+1):nullptr;
        wchar_t title[32]{};
        const auto settingsId=DockCommandBase+static_cast<UINT>(DockShellMenuAction::Settings);
        const bool dockMenu=!dock.actions||(child&&GetMenuItemCount(menu)==nativeCount+2&&
            GetMenuStringW(menu,nativeCount+1,title,_countof(title),MF_BYPOSITION)>0&&
            lstrcmpW(title,L"LumeDesktop")==0&&
            GetMenuItemCount(child)==1&&GetMenuItemID(child,0)==settingsId);
        const bool clean=dockMenu&&nativeCount>0&&!ContainsMenuLabel(menu,L"Lume 菜单")&&
            !ContainsMenuLabel(menu,L"删除设置");
        DestroyMenu(menu);return clean;
    }

    WNDCLASSEXW cls{};cls.cbSize=sizeof(cls);cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpfnWndProc=ShellMenuOwnerProcedure;cls.lpszClassName=ShellMenuOwnerClass;
    if(!RegisterClassExW(&cls)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS){DestroyMenu(menu);return false;}
    // This transparent one-pixel owner lets Shell extensions receive their
    // menu-drawing messages in the same STA that created the IContextMenu.
    HWND menuOwner=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED,ShellMenuOwnerClass,L"",
        WS_POPUP,-32000,-32000,1,1,nullptr,nullptr,cls.hInstance,nullptr);
    if(!menuOwner){DestroyMenu(menu);return false;}
    SetLayeredWindowAttributes(menuOwner,0,0,LWA_ALPHA);
    SetWindowLongPtrW(menuOwner,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(context.value));
    ShowWindow(menuOwner,SW_SHOWNOACTIVATE);
    if(!IsWindow(parent)||(dockPhase&&InterlockedCompareExchange(dockPhase,DockShowing,DockPreparing)!=DockPreparing)||
       !SetForegroundWindow(menuOwner)||GetForegroundWindow()!=menuOwner){
        SetWindowLongPtrW(menuOwner,GWLP_USERDATA,0);
        DestroyMenu(menu);DestroyWindow(menuOwner);return false;
    }
    const UINT selected=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,
        point.x,point.y,menuOwner,nullptr);
    if(selected>=ShellCommandFirst&&selected<=ShellCommandLast){
        CMINVOKECOMMANDINFOEX invoke{};invoke.cbSize=sizeof(invoke);invoke.fMask=CMIC_MASK_UNICODE;
        invoke.hwnd=menuOwner;invoke.lpVerb=MAKEINTRESOURCEA(selected-ShellCommandFirst);
        invoke.lpVerbW=MAKEINTRESOURCEW(selected-ShellCommandFirst);invoke.nShow=SW_SHOWNORMAL;
        context->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&invoke));
    }else{
        if(dockSelected&&selected>DockCommandBase&&
           selected<=DockCommandBase+static_cast<UINT>(DockShellMenuAction::Reveal))
            *dockSelected=selected-DockCommandBase;
        if(IsWindow(parent))SetForegroundWindow(parent);
    }
    SetWindowLongPtrW(menuOwner,GWLP_USERDATA,0);
    DestroyMenu(menu);DestroyWindow(menuOwner);
    if(!dock.actions&&IsWindow(parent))PostMessageW(parent,ContextMenuFinishedMessage,0,0);
    return true;
}
bool ReadShellContextRequest(const Message& message,HWND& owner,POINT& point,
                             std::vector<std::wstring>& paths) {
    if(message.magic!=Magic||message.version!=Version||
       (message.operation!=Operation::ShellContextMenu&&message.operation!=Operation::DockContextMenu)||!message.menuOwner||
       message.menuOwner>static_cast<std::uint64_t>(UINTPTR_MAX)||
       !message.menuPathCount||message.menuPathCount>MaxShellContextPaths||
       !message.menuPathLength||message.menuPathLength>=MaxPath||
       message.menuPaths[message.menuPathLength-1]!=L'\0')return false;
    owner=reinterpret_cast<HWND>(static_cast<std::uintptr_t>(message.menuOwner));
    point={message.menuX,message.menuY};
    if(!IsWindow(owner))return false;
    paths.clear();paths.reserve(message.menuPathCount);
    std::size_t cursor=0;
    for(std::uint32_t index=0;index<message.menuPathCount;++index) {
        const auto begin=message.menuPaths+cursor;
        const auto end=std::find(begin,message.menuPaths+message.menuPathLength,L'\0');
        if(end==message.menuPaths+message.menuPathLength||end==begin)return false;
        paths.emplace_back(begin,end);
        cursor=static_cast<std::size_t>(end-message.menuPaths)+1;
    }
    return cursor==message.menuPathLength;
}
int ServeShellContextMenuRequests(HANDLE mapping,HANDLE request,HANDLE reply,HANDLE quit) {
    if(!mapping||!request||!reply||!quit)return 2;
    auto* message=static_cast<Message*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Message)));
    if(!message)return 3;
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE))) {
        UnmapViewOfFile(message);return 4;
    }
    int result=0;
    const HANDLE waits[]{quit,request};
    constexpr ULONGLONG kContextMenuIdleExitMs=60000;
    ULONGLONG lastActivity=GetTickCount64();
    bool running=true;
    while(running) {
        const ULONGLONG now=GetTickCount64();
        const ULONGLONG elapsed=now>=lastActivity?(now-lastActivity):0;
        bool hasRequest=false;
        if(elapsed>=kContextMenuIdleExitMs) {
            if(WaitForSingleObject(request,0)==WAIT_OBJECT_0) hasRequest=true;
            else break;
        }
        DWORD status=WAIT_OBJECT_0+1;
        if(!hasRequest) {
            const DWORD waitMs=static_cast<DWORD>(kContextMenuIdleExitMs-elapsed);
            status=MsgWaitForMultipleObjectsEx(2,waits,waitMs,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
            if(status==WAIT_OBJECT_0)break;
            if(status==WAIT_TIMEOUT) {
                if(WaitForSingleObject(request,0)==WAIT_OBJECT_0) hasRequest=true;
                else break;
            } else if(status==WAIT_OBJECT_0+1) {
                hasRequest=true;
            }
        }
        if(hasRequest) {
            ResetEvent(reply);
            HWND owner=nullptr;POINT point{};std::vector<std::wstring> paths;
            const bool valid=ReadShellContextRequest(*message,owner,point,paths);
            const bool dock=message->operation==Operation::DockContextMenu;
            message->dockSelected=0;
            const DockShellMenuOptions options{message->dockActions,static_cast<DockShellMenuAction>(message->dockMaterial),
                                               message->dockEnglish!=0};
            bool shown=false;
            if(valid&&(!dock||(paths.size()==1&&ValidDockShellMenuOptions(options))))
                shown=ShowShellContextMenu(owner,point,paths,false,dock?options:DockShellMenuOptions{},
                    dock?&message->dockPhase:nullptr,dock?&message->dockSelected:nullptr);
            message->result=shown?Result::Ready:Result::Missing;
            if(!SetEvent(reply)){result=5;break;}
            lastActivity=GetTickCount64();
            continue;
        }
        if(status!=WAIT_OBJECT_0+2){result=6;break;}
        MSG queued{};
        while(PeekMessageW(&queued,nullptr,0,0,PM_REMOVE)) {
            if(queued.message==WM_QUIT){running=false;break;}
            TranslateMessage(&queued);DispatchMessageW(&queued);
        }
    }
    CoUninitialize();UnmapViewOfFile(message);
    CloseHandle(mapping);CloseHandle(request);CloseHandle(reply);CloseHandle(quit);
    return result;
}
void RestoreDesktopIconsOnCrash() {
    const HWND shellWindow=GetShellWindow();
    DWORD shellPid=0;
    if(!shellWindow||!GetWindowThreadProcessId(shellWindow,&shellPid)||!shellPid)return;
    struct Search { DWORD pid; std::vector<HWND> lists; } search{shellPid,{}};
    EnumWindows([](HWND hwnd,LPARAM data)->BOOL {
        auto& s=*reinterpret_cast<Search*>(data);
        DWORD pid=0;
        if(!GetWindowThreadProcessId(hwnd,&pid)||pid!=s.pid)return TRUE;
        wchar_t cls[64]{};
        if(!GetClassNameW(hwnd,cls,64)||(wcscmp(cls,L"Progman")!=0&&wcscmp(cls,L"WorkerW")!=0))return TRUE;
        const HWND view=FindWindowExW(hwnd,nullptr,L"SHELLDLL_DefView",nullptr);
        if(!view)return TRUE;
        HWND list=FindWindowExW(view,nullptr,L"SysListView32",nullptr);
        if(!list) {
            EnumChildWindows(view,[](HWND child,LPARAM out)->BOOL {
                wchar_t c[64]{};
                if(!*reinterpret_cast<HWND*>(out)&&GetClassNameW(child,c,64)&&wcscmp(c,L"SysListView32")==0) {
                    *reinterpret_cast<HWND*>(out)=child;
                    return FALSE;
                }
                return TRUE;
            },reinterpret_cast<LPARAM>(&list));
        }
        if(list)s.lists.push_back(list);
        return s.lists.size()<8;
    },reinterpret_cast<LPARAM>(&search));
    for(const HWND list:search.lists) {
        if(!IsWindow(list)||IsWindowVisible(list))continue;
        ShowWindowAsync(list,SW_SHOWNA);
        const ULONGLONG start=GetTickCount64();
        while(IsWindow(list)&&!IsWindowVisible(list)&&GetTickCount64()-start<500)Sleep(15);
    }
}
void RestoreTaskbarsOnCrash(const wchar_t* stateFilePath) {
    EnumWindows([](HWND window,LPARAM)->BOOL {
        constexpr wchar_t ownerMark[]=L"Lume.Taskbar.FullyHidden.v1";
        if(!lume::platform::windows::IsExplorerTaskbar(window))return TRUE;
        const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
        const bool marked=GetPropW(window,ownerMark)!=nullptr;
        bool alphaZero=false;
        if((style&(WS_EX_LAYERED|WS_EX_TRANSPARENT))==(WS_EX_LAYERED|WS_EX_TRANSPARENT)) {
            COLORREF key=0;BYTE alpha=255;DWORD flags=0;
            alphaZero=GetLayeredWindowAttributes(window,&key,&alpha,&flags)&&(flags&LWA_ALPHA)&&alpha==0;
        }
        if(!marked&&!alphaZero&&IsWindowVisible(window))return TRUE;
        constexpr LONG_PTR mask=WS_EX_LAYERED|WS_EX_TRANSPARENT;
        SetLastError(ERROR_SUCCESS);
        if (alphaZero) SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
        SetWindowLongPtrW(window,GWL_EXSTYLE,style&~mask);
        ShowWindowAsync(window,SW_SHOWNA);
        RemovePropW(window,ownerMark);
        SetWindowPos(window,HWND_TOPMOST,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_ASYNCWINDOWPOS);
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_FRAME);
        return TRUE;
    },0);
    // Also restore Windows' native system tray overflow window if HaloDesk crashed
    // during a brief silent tray-wake cloak.
    for (const auto* cls : {L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow"}) {
        const HWND overflow = FindWindowW(cls, nullptr);
        if (!overflow || !IsWindow(overflow)) continue;
        constexpr wchar_t cloakMark[] = L"Lume.TrayOverflow.Cloaked.v1";
        const auto style = GetWindowLongPtrW(overflow, GWL_EXSTYLE);
        const bool marked = GetPropW(overflow, cloakMark) != nullptr;
        bool alphaZero = false;
        if ((style & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT)) {
            COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
            alphaZero = GetLayeredWindowAttributes(overflow, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0;
        }
        if (!marked && !alphaZero) continue;
        constexpr LONG_PTR mask = WS_EX_LAYERED | WS_EX_TRANSPARENT;
        SetLayeredWindowAttributes(overflow, 0, 255, LWA_ALPHA);
        SetWindowLongPtrW(overflow, GWL_EXSTYLE, style & ~mask);
        RemovePropW(overflow, cloakMark);
        RedrawWindow(overflow, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
    }
    if(!stateFilePath||!*stateFilePath)return;
    std::ifstream input(stateFilePath,std::ios::binary);
    if(!input)return;
    const std::string content((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
    auto hasBool=[&](const char* key,const char* expected)->bool {
        const std::string needle=std::string("\"")+key+"\"";
        const auto pos=content.find(needle);
        if(pos==std::string::npos)return false;
        const auto colon=content.find(':',pos+needle.size());
        if(colon==std::string::npos)return false;
        std::size_t valueStart=colon+1;
        while(valueStart<content.size()&&(content[valueStart]==' '||content[valueStart]=='\t'||
              content[valueStart]=='\r'||content[valueStart]=='\n'))++valueStart;
        return content.compare(valueStart,std::strlen(expected),expected)==0;
    };
    if(hasBool("ownsAutoHide","true")&&hasBool("originalAutoHide","false")) {
        const HWND tray=lume::platform::windows::FindExplorerTaskbar();
        if(tray) {
            APPBARDATA data{};data.cbSize=sizeof(data);data.hWnd=tray;
            const auto current=SHAppBarMessage(ABM_GETSTATE,&data);
            if(current&ABS_AUTOHIDE) {
                data.lParam=static_cast<LPARAM>(current&~static_cast<UINT_PTR>(ABS_AUTOHIDE));
                SHAppBarMessage(ABM_SETSTATE,&data);
            }
        }
    }
}
int RunExitGuardWithEvent(DWORD parentPid,HANDLE cleanEvent,const wchar_t* taskbarStatePath) {
    if(!parentPid) {
        if(cleanEvent)CloseHandle(cleanEvent);
        return 2;
    }
    const HANDLE parent=OpenProcess(SYNCHRONIZE,FALSE,parentPid);
    if(!parent) {
        const bool clean=cleanEvent&&WaitForSingleObject(cleanEvent,0)==WAIT_OBJECT_0;
        if(cleanEvent)CloseHandle(cleanEvent);
        if(!clean&&cleanEvent) {
            RestoreDesktopIconsOnCrash();
            RestoreTaskbarsOnCrash(taskbarStatePath);
        }
        return 0;
    }
    SetProcessWorkingSetSizeEx(GetCurrentProcess(),static_cast<SIZE_T>(-1),static_cast<SIZE_T>(-1),0);
    bool cleanExit=false;
    if(cleanEvent) {
        const HANDLE handles[]{cleanEvent,parent};
        const DWORD wait=WaitForMultipleObjects(2,handles,FALSE,INFINITE);
        if(wait==WAIT_OBJECT_0)cleanExit=true;
        else if(wait==WAIT_OBJECT_0+1) {
            Sleep(100);
            cleanExit=WaitForSingleObject(cleanEvent,0)==WAIT_OBJECT_0;
        }
        CloseHandle(cleanEvent);
    } else {
        WaitForSingleObject(parent,INFINITE);
    }
    CloseHandle(parent);
    if(!cleanExit) {
        RestoreDesktopIconsOnCrash();
        RestoreTaskbarsOnCrash(taskbarStatePath);
    }
    return 0;
}
int RunExitGuard(DWORD parentPid,const wchar_t* cleanEventName,const wchar_t* taskbarStatePath) {
    if(!parentPid||!cleanEventName||!*cleanEventName)return 2;
    const HANDLE cleanEvent=OpenEventW(SYNCHRONIZE,FALSE,cleanEventName);
    return RunExitGuardWithEvent(parentPid,cleanEvent,taskbarStatePath);
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR,int) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    int count=0;auto** args=CommandLineToArgvW(GetCommandLineW(),&count);
#ifndef LUME_ICON_TEST_FIXTURE
    if(args&&count==4&&wcscmp(args[1],L"--usage-antigravity")==0) {
        const int result=lume::platform::windows::control_center::ServeUsageQuery(args[2],args[3]);
        LocalFree(args);
        return result;
    }
    if(args&&count==4&&wcscmp(args[1],L"--usage-orca")==0) {
        const int result=lume::platform::windows::control_center::ServeOrcaUsageQuery(args[2],args[3]);
        LocalFree(args);
        return result;
    }
#endif
    if(args&&count==3&&_wcsicmp(args[1],L"--open")==0) {
        // Hand the foreground right on to whatever the shell starts.
        AllowSetForegroundWindow(ASFW_ANY);
        const auto opened=lume::platform::windows::OpenShellTarget(args[2]);
        LocalFree(args);return opened?0:10;
    }
    if(args&&count>=6&&_wcsicmp(args[1],L"--context-menu")==0){
        const HWND owner=reinterpret_cast<HWND>(Inherited(args[2]));
        POINT point{};std::vector<std::wstring> paths;
        bool valid=owner&&ParseCoordinate(args[3],point.x)&&ParseCoordinate(args[4],point.y)&&
            count<=5+static_cast<int>(MaxShellContextPaths);
        for(int index=5;valid&&index<count;++index)paths.emplace_back(args[index]);
        LocalFree(args);
        if(!valid)return 2;
        return ShowShellContextMenu(owner,point,paths)?0:11;
    }
    if(args&&count>=4&&count<=5&&_wcsicmp(args[1],L"--exit-guard-handle")==0) {
        wchar_t* end=nullptr;
        const unsigned long pid=wcstoul(args[2],&end,10);
        const HANDLE cleanEvent=Inherited(args[3]);
        const std::wstring taskbarState=count==5?std::wstring(args[4]):std::wstring{};
        const bool valid=end&&!*end&&pid>0&&cleanEvent!=nullptr;
        LocalFree(args);
        if(!valid)return 2;
        return RunExitGuardWithEvent(static_cast<DWORD>(pid),cleanEvent,
            taskbarState.empty()?nullptr:taskbarState.c_str());
    }
    if(args&&count>=4&&count<=5&&_wcsicmp(args[1],L"--exit-guard")==0) {
        wchar_t* end=nullptr;
        const unsigned long pid=wcstoul(args[2],&end,10);
        const std::wstring eventName=args[3];
        const std::wstring taskbarState=count==5?std::wstring(args[4]):std::wstring{};
        const bool valid=end&&!*end&&pid>0&&!eventName.empty();
        LocalFree(args);
        if(!valid)return 2;
        return RunExitGuard(static_cast<DWORD>(pid),eventName.c_str(),
            taskbarState.empty()?nullptr:taskbarState.c_str());
    }
    if(args&&count==6&&_wcsicmp(args[1],L"--context-menu-server")==0) {
        const HANDLE mapping=Inherited(args[2]),request=Inherited(args[3]),
            reply=Inherited(args[4]),quit=Inherited(args[5]);
        LocalFree(args);
        return ServeShellContextMenuRequests(mapping,request,reply,quit);
    }
#ifdef LUME_ICON_TEST_FIXTURE
    if(args&&count>=3&&(_wcsicmp(args[1],L"--probe-context-menu")==0||_wcsicmp(args[1],L"--probe-dock-context-menu")==0)){
        std::vector<std::wstring> paths;
        const bool dock=_wcsicmp(args[1],L"--probe-dock-context-menu")==0;
        const bool valid=count<=2+static_cast<int>(MaxShellContextPaths);
        for(int index=2;valid&&index<count;++index)paths.emplace_back(args[index]);
        LocalFree(args);
        const DockShellMenuOptions options{lume::platform::windows::DockShellMenuBit(DockShellMenuAction::Settings),
                                           DockShellMenuAction::None,true};
        return valid&&ShowShellContextMenu(nullptr,{},paths,true,dock?options:DockShellMenuOptions{})?0:12;
    }
#endif
    if(!args||count!=5){if(args)LocalFree(args);return 2;}
    const HANDLE mapping=Inherited(args[1]),request=Inherited(args[2]),
        reply=Inherited(args[3]),quit=Inherited(args[4]);
    LocalFree(args);
    if(!mapping||!request||!reply||!quit)return 2;
    auto* message=static_cast<Message*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Message)));
    if(!message)return 3;
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))){UnmapViewOfFile(message);return 4;}
    int result=0;const HANDLE waits[]{quit,request};
    for(;;) {
        const auto status=WaitForMultipleObjects(2,waits,FALSE,INFINITE);
        if(status==WAIT_OBJECT_0)break;
        if(status!=WAIT_OBJECT_0+1){result=5;break;}
        if(message->magic!=Magic||message->version!=Version||
           message->operation!=Operation::Extract||message->pathLength<3||
           message->pathLength>=MaxPath||message->path[message->pathLength]!=L'\0'||
           !message->requestedSide||message->requestedSide>MaxSide||
           wcslen(message->path)!=message->pathLength){result=6;break;}
#ifdef LUME_ICON_TEST_FIXTURE
        // Compiled only into the disposable fault-injection fixture.
        const std::wstring_view path(message->path);
        if(path==L"C:\\blocked")Sleep(INFINITE);
        if(path==L"C:\\crash"){result=7;break;}
        if(path==L"C:\\malformed"){
            message->width=MaxSide+1;message->height=1;message->result=Result::Ready;
            SetEvent(reply);continue;
        }
#endif
        message->result=Extract(*message)?Result::Ready:Result::Missing;
        if(!SetEvent(reply)){result=8;break;}
    }
    CoUninitialize();UnmapViewOfFile(message);
    CloseHandle(mapping);CloseHandle(request);CloseHandle(reply);CloseHandle(quit);
    return result;
}
