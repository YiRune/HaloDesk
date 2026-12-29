#include "apps/shell/organizer_session_impl.h"
namespace lume::shell {
using namespace platform::windows;
using namespace organizer_session_internal;
namespace {
bool ItemHit(OrganizerHit hit){return hit.kind==OrganizerHit::Kind::Item;}
bool SameHit(OrganizerHit a,OrganizerHit b){return a.kind==b.kind&&a.index==b.index;}
bool SameShellParent(const std::vector<std::string>& paths){
    if(paths.size()<2)return true;
    const auto first=std::filesystem::path(Wide(paths.front())).parent_path().lexically_normal().wstring();
    if(first.empty())return false;
    return std::all_of(paths.begin()+1,paths.end(),[&](const auto& path){
        const auto parent=std::filesystem::path(Wide(path)).parent_path().lexically_normal().wstring();
        return !parent.empty()&&CompareStringOrdinal(first.c_str(),-1,parent.c_str(),-1,TRUE)==CSTR_EQUAL;
    });
}
std::wstring WindowText(HWND hwnd){
    const auto length=GetWindowTextLengthW(hwnd);
    if(length<0||length>1024)return {};
    std::wstring value(static_cast<std::size_t>(length)+1,L'\0');
    value.resize(static_cast<std::size_t>(GetWindowTextW(hwnd,value.data(),length+1)));
    return value;
}
}
void OrganizerSession::Impl::Entry::DestroyEditor(){
    const auto old=editor;editor=nullptr;
    if(old&&IsWindow(old)){KillTimer(old,EditorCaretTimer);DestroyWindow(old);}
    if(font){DeleteObject(font);font=nullptr;}
    editorBlack.Release();editorWhite.Release();
    view.titleEditing=false;view.searchEditing=false;view.editingItem.reset();composing=false;
    editorDpi=0;editorCaretInterval=0;editorPaintPending=false;editorPainting=false;editorCaretVisible=true;
}
void OrganizerSession::Impl::Entry::RequestEditorPaint(bool resetCaret){
    if(!editor||editorPainting)return;
    if(resetCaret)editorCaretVisible=true;
    if(!editorPaintPending)editorPaintPending=PostMessageW(editor,PresentEditorMessage,0,0)!=FALSE;
}
bool OrganizerSession::Impl::Entry::PresentEditor(){
    if(!editor||editorPainting)return false;
    RECT rect{};GetClientRect(editor,&rect);const int width=rect.right,height=rect.bottom;
    if(width<=0||height<=0)return false;
    if(!editorBlack.Ensure(width,height)||!editorWhite.Ensure(width,height))return false;
    const bool focused=GetFocus()==editor&&!composing;
    const auto blink=GetCaretBlinkTime();
    const UINT interval=focused&&blink&&blink!=INFINITE?std::max(250u,blink):0;
    if(interval!=editorCaretInterval){
        KillTimer(editor,EditorCaretTimer);editorCaretInterval=interval;editorCaretVisible=true;
        if(interval)SetTimer(editor,EditorCaretTimer,interval,nullptr);
    }
    editorPainting=true;
    // As with the native todo inputs, retain the real EDIT HWND and
    // derive foreground alpha from its black/white WM_PRINTCLIENT passes.
    for(int pass=0;pass<2;++pass){
        auto& dib=pass?editorWhite:editorBlack;editorMatte=pass?RGB(255,255,255):RGB(0,0,0);
        FillRect(dib.dc,&rect,static_cast<HBRUSH>(GetStockObject(pass?WHITE_BRUSH:BLACK_BRUSH)));
        CallWindowProcW(editorProcedure,editor,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dib.dc),PRF_CLIENT|PRF_ERASEBKGND);
        if(editorKind==SearchEditor&&!GetWindowTextLengthW(editor)&&!composing){
            RECT text{};SendMessageW(editor,EM_GETRECT,0,reinterpret_cast<LPARAM>(&text));
            text.top=rect.top;text.bottom=rect.bottom;
            const BYTE channel=pass?255:153;
            direct_write::Style style;style.size=12.f*(editorDpi?editorDpi:96)/96.f;
            direct_write::Draw(dib.dc,L"搜索名称或关键词",text,RGB(channel,channel,channel),style);
        }
        GUITHREADINFO caret{};caret.cbSize=sizeof(caret);
        if(focused&&editorCaretVisible&&GetGUIThreadInfo(GetCurrentThreadId(),&caret)&&caret.hwndCaret==editor)
            FillRect(dib.dc,&caret.rcCaret,static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    }
    editorPainting=false;GdiFlush();
    const float scale=static_cast<float>(editorDpi?editorDpi:96)/96;
    const float radius=(editorKind==TitleEditor||editorKind==ItemEditor)?std::min({5.f*scale,width*.5f,height*.5f}):0.f;
    if(radius<=0.f){
        const std::size_t count=static_cast<std::size_t>(width)*height;
        for(std::size_t index=0;index<count;++index){
            const auto b=editorBlack.pixels[index],w=editorWhite.pixels[index];
            const int a0=255-static_cast<int>(w&255u)+static_cast<int>(b&255u);
            const int a1=255-static_cast<int>((w>>8)&255u)+static_cast<int>((b>>8)&255u);
            const int a2=255-static_cast<int>((w>>16)&255u)+static_cast<int>((b>>16)&255u);
            const int alpha=std::clamp(std::max({a0,a1,a2}),0,255);
            if(alpha==0){editorBlack.pixels[index]=0x01000000u;continue;}
            const auto c0=static_cast<std::uint32_t>(std::min(static_cast<int>(b&255u),alpha));
            const auto c1=static_cast<std::uint32_t>(std::min(static_cast<int>((b>>8)&255u),alpha));
            const auto c2=static_cast<std::uint32_t>(std::min(static_cast<int>((b>>16)&255u),alpha));
            editorBlack.pixels[index]=(static_cast<std::uint32_t>(alpha)<<24)|(c2<<16)|(c1<<8)|c0;
        }
    }else{
        const auto coverage=[&](float x,float y,float inset){
            const float r=std::max(0.f,radius-inset);
            const float dx=std::max({r-(x-inset),x-(width-inset-r),0.f});
            const float dy=std::max({r-(y-inset),y-(height-inset-r),0.f});
            return std::clamp(r+.5f-std::hypot(dx,dy),0.f,1.f);
        };
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){
            const auto index=static_cast<std::size_t>(y)*width+x;
            const auto b=editorBlack.pixels[index],w=editorWhite.pixels[index];int alpha=0;
            for(const int shift:{0,8,16})
                alpha=std::max(alpha,255-static_cast<int>((w>>shift)&255)+static_cast<int>((b>>shift)&255));
            alpha=std::clamp(alpha,0,255);
            const float outer=coverage(x+.5f,y+.5f,0);
            const float border=(1-coverage(x+.5f,y+.5f,scale))*.25f;
            const int framedAlpha=static_cast<int>(std::lround(255*border+alpha*(1-border)));
            auto pixel=static_cast<std::uint32_t>(std::lround(framedAlpha*outer))<<24;
            for(const int shift:{0,8,16})
                pixel|=static_cast<std::uint32_t>(std::lround(std::min(static_cast<int>((b>>shift)&255),alpha)*(1-border)*outer+255*border*outer))<<shift;
            if(outer==1.f&&!(pixel>>24))pixel=0x01000000u;
            editorBlack.pixels[index]=pixel;
        }
    }
    POINT origin{};SIZE size{width,height};BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    return UpdateLayeredWindow(editor,nullptr,nullptr,&size,editorBlack.dc,&origin,0,&blend,ULW_ALPHA)!=FALSE;
}
void OrganizerSession::Impl::Entry::PositionEditor(){
    if(!editor||!window.Handle())return;
    const auto layout=Layout();
    WidgetRect rect{};
    if(editorKind==ItemEditor){
        const auto found=std::find_if(layout.cells.begin(),layout.cells.end(),
            [&](const auto& cell){return renameItemIndex&&cell.index==*renameItemIndex;});
        if(found==layout.cells.end()){FinishItemRename(false);return;}
        const float eh=24.f;
        const bool isList=found->bounds.width>found->bounds.height*1.8f;
        float ex=0.f,ey=0.f,ew=0.f;
        if(isList){
            const float lead=std::min(found->bounds.height+12.f,found->bounds.width*.4f);
            ex=found->bounds.x+lead;
            ew=std::max(80.f,found->bounds.width-lead-8.f);
            ey=found->bounds.y+(found->bounds.height-eh)*.5f;
        }else{
            ew=std::max(found->bounds.width+12.f,92.f);
            ex=std::clamp(found->bounds.x+(found->bounds.width-ew)*.5f,
                layout.viewport.x+4.f,std::max(layout.viewport.x+4.f,layout.viewport.x+layout.viewport.width-ew-4.f));
            ey=std::clamp(found->bounds.y+found->bounds.height-32.f,
                layout.viewport.y+2.f,std::max(layout.viewport.y+2.f,layout.viewport.y+layout.viewport.height-eh-2.f));
        }
        rect={ex,ey,ew,eh};
    }else{
        rect=editorKind!=TitleEditor?layout.searchInput:layout.tabs.empty()?layout.title:layout.tabStrip;
    }
    const auto dpi=GetDpiForWindow(window.Handle());const auto scale=static_cast<float>(dpi?dpi:96)/96.f;
    POINT origin{static_cast<LONG>(rect.x*scale),static_cast<LONG>(rect.y*scale)};
    ClientToScreen(window.Handle(),&origin);
    SetWindowPos(editor,nullptr,origin.x,origin.y,static_cast<int>(rect.width*scale),
        static_cast<int>(rect.height*scale),SWP_NOACTIVATE|SWP_NOZORDER);
    if(editorDpi!=(dpi?dpi:96)){
        editorDpi=dpi?dpi:96;
        const auto replacement=CreateFontW(-MulDiv(editorKind==TitleEditor?14:12,static_cast<int>(editorDpi),96),
            0,0,0,editorKind==TitleEditor?FW_SEMIBOLD:FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            // Subpixel ClearType assumes an opaque known background;
            // grayscale coverage stays neutral over the live glass.
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,ui_font::Family(L"整理"));
        if(replacement){
            SendMessageW(editor,WM_SETFONT,reinterpret_cast<WPARAM>(replacement),FALSE);
            if(font)DeleteObject(font);
            font=replacement;
        }
        const int padding=(editorKind==TitleEditor||editorKind==ItemEditor)?MulDiv(3,static_cast<int>(editorDpi),96):0;
        SendMessageW(editor,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(padding,padding));
    }
    RequestEditorPaint();
}
bool OrganizerSession::Impl::Entry::BeginItemRename(std::size_t index){
    if(!window.Handle()||Collapsed())return false;
    const auto* c=Collection();
    if(!c||index>=c->items.size())return false;
    const auto& item=c->items[index];
    if(IsManagedShellLocationShortcut(item.path))return false;
    const std::filesystem::path oldPath(Wide(item.path));
    std::error_code ec;
    if(oldPath.empty()||!std::filesystem::exists(oldPath,ec)||ec)return false;
    const bool isDir=std::filesystem::is_directory(oldPath,ec)&&!ec;
    const std::wstring filename=oldPath.filename().wstring();
    if(filename.empty())return false;
    std::wstring editText=filename;
    std::wstring hiddenExt;
    int selectEnd=static_cast<int>(editText.size());
    if(!isDir){
        const std::wstring ext=oldPath.extension().wstring();
        if(_wcsicmp(ext.c_str(),L".lnk")==0||_wcsicmp(ext.c_str(),L".url")==0){
            editText=oldPath.stem().wstring();
            hiddenExt=ext;
            selectEnd=static_cast<int>(editText.size());
        }else if(!ext.empty()&&ext.size()<filename.size()){
            selectEnd=static_cast<int>(filename.size()-ext.size());
        }
    }
    view.unfold=1.f;
    FinishTitle(true);FinishItemRename(false);DestroyEditor();
    editorKind=ItemEditor;
    renameItemIndex=index;
    renameItemId=item.id;
    renameOldPath=oldPath.wstring();
    renameHiddenExt=std::move(hiddenExt);
    editor=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED,L"EDIT",editText.c_str(),
        WS_POPUP|ES_AUTOHSCROLL|ES_CENTER,0,0,1,1,window.Handle(),nullptr,owner.instance,nullptr);
    if(!editor){renameItemIndex.reset();renameItemId.clear();renameOldPath.clear();renameHiddenExt.clear();owner.error="editor";return false;}
    window_layer::Register(editor,window_layer::Kind::Editor,window.Handle());
    if(!direct_write_edit::Attach(editor)){DestroyWindow(editor);editor=nullptr;renameItemIndex.reset();renameItemId.clear();renameOldPath.clear();renameHiddenExt.clear();owner.error="editor";return false;}
    view.editingItem=index;
    SetPropW(editor,L"LumeOrganizerEditor",reinterpret_cast<HANDLE>(this));
    editorProcedure=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(editor,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(EditProcedure)));
    SendMessageW(editor,EM_SETLIMITTEXT,220,0);
    PositionEditor();
    if(!PresentEditor()){FinishItemRename(false);owner.error="editor";return false;}
    ShowWindow(editor,SW_SHOW);desktop_level::KeepAbove(editor,window.Handle());SetFocus(editor);
    SendMessageW(editor,EM_SETSEL,0,selectEnd);
    window.Paint();return true;
}
void OrganizerSession::Impl::Entry::FinishItemRename(bool commit){
    if(!editor||editorKind!=ItemEditor)return;
    std::wstring entered=WindowText(editor);
    const auto itemId=renameItemId;
    const auto oldWide=renameOldPath;
    const auto hiddenExt=renameHiddenExt;
    renameItemIndex.reset();renameItemId.clear();renameOldPath.clear();renameHiddenExt.clear();
    DestroyEditor();
    if(commit){
        while(!entered.empty()&&(entered.front()==L' '||entered.front()==L'\t'))entered.erase(entered.begin());
        while(!entered.empty()&&(entered.back()==L' '||entered.back()==L'\t'||entered.back()==L'.'))entered.pop_back();
        bool badName=entered.empty()||entered==L"."||entered==L"..";
        for(const wchar_t ch:entered){
            if(ch<32||wcschr(L"\\/:*?\"<>|",ch)){badName=true;break;}
        }
        if(!badName&&!oldWide.empty()){
            const std::filesystem::path oldPath(oldWide);
            const std::wstring targetName=entered+hiddenExt;
            const std::filesystem::path newPath=oldPath.parent_path()/targetName;
            if(CompareStringOrdinal(oldPath.c_str(),-1,newPath.c_str(),-1,TRUE)!=CSTR_EQUAL){
                if(MoveFileExW(oldPath.c_str(),newPath.c_str(),0)){
                    const auto newUtf8=OrganizerUtf8(newPath.wstring());
                    const auto normalized=organizer::NormalizeLocalPath(newUtf8);
                    if(normalized){
                        const auto content=ContentId();
                        const std::string normalizedPath=*normalized;
                        const bool ok=owner.Apply([&](organizer::State& state){
                            if(auto* col=organizer::Find(state,content)){
                                for(auto& it:col->items){
                                    if(it.id==itemId){
                                        it.path=normalizedPath;
                                        it.name=organizer::DisplayName(normalizedPath,it.kind);
                                        break;
                                    }
                                }
                            }
                        });
                        RefreshIcons();
                        owner.Publish(!ok);
                    }
                }
            }
        }
    }
    window.Paint();
}
bool OrganizerSession::Impl::Entry::BeginEditor(UINT kind){
    if(!window.Handle())return false;
    view.unfold=1.f; // The separate edit HWND uses the settled layout.
    if(editor&&editorKind==kind){SetFocus(editor);return true;}
    FinishTitle(true);DestroyEditor();editorKind=kind;
    auto* c=Collection();if(!c)return false;
    const auto text=kind==TitleEditor?Wide(c->title):Wide(view.query);
    // An owned popup EDIT is composited separately from UpdateLayeredWindow.
    // It supplies standard selection, clipboard, accessibility and IME.
    editor=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED,L"EDIT",text.c_str(),
        WS_POPUP|ES_AUTOHSCROLL|(kind==SearchEditor?ES_CENTER:0),0,0,1,1,window.Handle(),nullptr,owner.instance,nullptr);
    if(!editor){owner.error="editor";return false;}
    window_layer::Register(editor,window_layer::Kind::Editor,window.Handle());
    if(!direct_write_edit::Attach(editor)){DestroyWindow(editor);editor=nullptr;owner.error="editor";return false;}
    SetPropW(editor,L"LumeOrganizerEditor",reinterpret_cast<HANDLE>(this));
    editorProcedure=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(editor,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(EditProcedure)));
    // Titles allow 80 code points; an 80-unit edit never overflows.
    SendMessageW(editor,EM_SETLIMITTEXT,kind==TitleEditor?organizer::MaxTitleLength:200,0);
    view.titleEditing=kind==TitleEditor;view.searchEditing=kind==SearchEditor;PositionEditor();
    if(!PresentEditor()){DestroyEditor();owner.error="editor";return false;}
    ShowWindow(editor,SW_SHOW);desktop_level::KeepAbove(editor,window.Handle());SetFocus(editor);
    if(kind==TitleEditor)SendMessageW(editor,EM_SETSEL,0,-1);
    window.Paint();return true;
}
LRESULT CALLBACK OrganizerSession::Impl::Entry::EditProcedure(HWND hwnd,UINT message,WPARAM w,LPARAM l){
    auto* e=reinterpret_cast<Entry*>(GetPropW(hwnd,L"LumeOrganizerEditor"));
    if(!e)return DefWindowProcW(hwnd,message,w,l);
    const auto original=e->editorProcedure;
    if(message==PresentEditorMessage){e->editorPaintPending=false;e->PresentEditor();return 0;}
    if(message==WM_TIMER&&w==EditorCaretTimer){e->editorCaretVisible=!e->editorCaretVisible;e->RequestEditorPaint();return 0;}
    if(message==WM_PAINT){PAINTSTRUCT paint{};BeginPaint(hwnd,&paint);EndPaint(hwnd,&paint);e->RequestEditorPaint();return 0;}
    if(message==WM_ERASEBKGND)return 1;
    if(message==WM_IME_STARTCOMPOSITION)e->composing=true;
    if(message==WM_IME_ENDCOMPOSITION)e->composing=false;
    if(message==WM_KEYDOWN&&!e->composing&&(w==VK_RETURN||w==VK_ESCAPE)){
        if(e->editorKind==TitleEditor)e->FinishTitle(w==VK_RETURN);
        else if(e->editorKind==ItemEditor)e->FinishItemRename(w==VK_RETURN);
        else{e->CloseSearch();const auto* c=e->Collection();if(w==VK_RETURN&&c&&!c->items.empty())e->view.selected=0;}
        if(e->window.Handle()){SetFocus(e->window.Handle());e->window.Paint();}
        return 0;
    }
    if(message==WM_KILLFOCUS){
        if(e->editorKind==TitleEditor)e->FinishTitle(true);
        else if(e->editorKind==ItemEditor)e->FinishItemRename(true);
        if(e->window.Handle())PostMessageW(e->window.Handle(),WM_COMMAND,CheckFocus,0);
        if(!IsWindow(hwnd))return 0;
    }
    const auto result=CallWindowProcW(original,hwnd,message,w,l);
    if(message==WM_NCDESTROY){KillTimer(hwnd,EditorCaretTimer);RemovePropW(hwnd,L"LumeOrganizerEditor");return result;}
    if(e->editor==hwnd&&e->editorKind==SearchEditor&&
        (message==WM_CHAR||message==WM_SETTEXT||message==WM_PASTE||message==WM_CUT||
         message==WM_CLEAR||message==WM_UNDO||message==EM_REPLACESEL||message==WM_IME_COMPOSITION||message==WM_IME_ENDCOMPOSITION)){
        e->view.query=OrganizerUtf8(WindowText(hwnd));e->view.scroll=0;e->SyncVisualScroll();e->pressed.reset();e->Filter();e->RefreshIcons();e->window.Paint();
    }
    if(e->editor==hwnd){
        switch(message){
        case WM_SETTEXT:case WM_SETFONT:case WM_SIZE:case WM_SETFOCUS:case WM_KILLFOCUS:
        case WM_CHAR:case WM_KEYDOWN:case WM_KEYUP:case WM_LBUTTONDOWN:case WM_LBUTTONUP:
        case WM_HSCROLL:case WM_VSCROLL:case EM_SETSEL:case EM_REPLACESEL:
        case WM_CUT:case WM_PASTE:case WM_CLEAR:case WM_UNDO:
        case WM_IME_STARTCOMPOSITION:case WM_IME_COMPOSITION:case WM_IME_ENDCOMPOSITION:
            e->RequestEditorPaint(true);break;
        case WM_MOUSEMOVE:if(w&MK_LBUTTON)e->RequestEditorPaint(true);break;
        default:break;
        }
    }
    return result;
}
void OrganizerSession::Impl::Entry::FinishTitle(bool commit){
    if(!editor||editorKind!=TitleEditor)return;
    const auto text=OrganizerUtf8(WindowText(editor));
    DestroyEditor();
    if(commit){
        const auto* c=Collection();
        const auto title=organizer::SanitizeTitle(text);
        const auto content=ContentId();
        if(c&&title&&*title!=c->title){
            const bool ok=owner.Apply([&](auto& state){organizer::Rename(*organizer::Find(state,content),*title);});
            owner.Publish(!ok);
        }else if(c&&!title){owner.error="invalid";owner.Publish(true);}
    }
    window.Paint();
}
void OrganizerSession::Impl::Entry::CloseSearch(){
    if(!view.searchOpen&&!(editor&&editorKind==SearchEditor))return;
    if(editorKind==SearchEditor)DestroyEditor();
    view.searchOpen=false;view.query.clear();view.filtered=false;view.visible.clear();view.scroll=searchRestoreScroll;SyncVisualScroll();
    pressed.reset();RefreshIcons();window.Paint();
}
void OrganizerSession::Impl::Entry::ToggleSearch(){
    if(Collapsed())return;
    if(view.searchOpen){CloseSearch();SetFocus(window.Handle());return;}
    FinishTitle(true);searchRestoreScroll=view.scroll;view.searchOpen=true;
    BeginEditor(SearchEditor);RefreshIcons();window.Paint();
}
void OrganizerSession::Impl::Entry::ExpandTemporarily(bool focus){
    if(!Collapsed())return;
    view.temporaryExpanded=true;
    if(!Configure()){
        view.temporaryExpanded=false;Configure();owner.error="runtime";owner.Publish(true);return;
    }
    if(focus)SetFocus(window.Handle());
    window.Paint();
}
void OrganizerSession::Impl::Entry::CollapseTemporary(){
    if(!view.temporaryExpanded)return;
    CloseSearch();FinishTitle(true);view.temporaryExpanded=false;Configure();
}
void OrganizerSession::Impl::Entry::CheckLostFocus(){
    if(stopping||owner.applying||menu||externalDrop)return;
    const auto focus=GetFocus();
    if(focus==window.Handle()||(editor&&(focus==editor||IsChild(editor,focus))))return;
    ClearSelection();pointer.reset();
    if(view.temporaryExpanded){
        CollapseTemporary();
    }else if(view.searchOpen)CloseSearch();  // clicked elsewhere, e.g. the desktop
    window.Paint();
}
void OrganizerSession::Impl::Entry::Open(std::size_t index){
    const auto* c=Collection();if(!c||index>=c->items.size())return;
    const auto itemPath=Wide(c->items[index].path);
    if(GetFileAttributesW(itemPath.c_str())!=INVALID_FILE_ATTRIBUTES){
        // Start the program before any repaint (closing the search redraws).
        const bool opened=owner.open(window.Handle(),itemPath);
        if(view.searchOpen)CloseSearch();
        if(!opened){owner.error="open";owner.Publish(true);}
        return;
    }
    CloseSearch();
    // The shell host would fail silently; offer to drop the stale entry.
    const auto name=Wide(c->items[index].name);const auto itemId=c->items[index].id;
    const auto text=L"“"+name+L"”已不存在，可能已被删除或移动。\n是否从收纳中移除？";
    if(MessageBoxW(window.Handle(),text.c_str(),L"桌面收纳",MB_YESNO|MB_ICONQUESTION)==IDYES){
        const auto* current=Collection();
        for(std::size_t i=0;current&&i<current->items.size();++i)
            if(current->items[i].id==itemId){Remove(i);break;}
    }else{owner.error="target";owner.Publish(true);}
}
void OrganizerSession::Impl::Entry::Remove(std::size_t index){
    const auto* c=Collection();if(!c||index>=c->items.size())return;
    const auto itemId=c->items[index].id,content=ContentId();
    // Indices shift after removal; keep keyboard focus on the same item.
    const auto focus=view.selected&&*view.selected<c->items.size()&&*view.selected!=index?
        c->items[*view.selected].id:std::string{};
    pressed.reset();dragging=false;if(GetCapture()==window.Handle())ReleaseCapture();
    const bool ok=owner.Apply([&](auto& state){organizer::RemoveItem(state,content,itemId);});
    if(ok){
        view.selected.reset();c=Collection();
        for(std::size_t i=0;c&&!focus.empty()&&i<c->items.size();++i)if(c->items[i].id==focus)view.selected=i;
        SyncSelection();window.Paint();
    }
    owner.Publish(!ok);
}
void OrganizerSession::Impl::Entry::RemoveSelection(){RemoveIds(interaction.Selected());}
void OrganizerSession::Impl::Entry::RemoveIds(const std::vector<std::string>& ids,std::string content){
    if(ids.empty()||!Collection())return;
    pressed.reset();dragging=false;if(GetCapture()==window.Handle())ReleaseCapture();
    if(content.empty())content=ContentId();
    const bool ok=owner.Apply([&](auto& state){
        for(const auto& item:ids)organizer::RemoveItem(state,content,item);
    });
    if(ok){interaction.Clear();view.selected.reset();SyncSelection();}
    owner.Publish(!ok);
}
std::vector<std::string> OrganizerSession::Impl::Entry::SelectedPaths() const {
    std::vector<std::string> paths;
    const auto* c=Collection();
    if(!c)return paths;
    const auto& selected=interaction.Selected();
    if(selected.empty()){
        if(view.selected && *view.selected<c->items.size())paths.push_back(c->items[*view.selected].path);
    }else{
        const std::set<std::string> ids(selected.begin(),selected.end());
        for(const auto& item:c->items)if(ids.count(item.id))paths.push_back(item.path);
    }
    return paths;
}
void OrganizerSession::Impl::Entry::DeleteIcons(const std::vector<std::string>& paths){
    auto& session=owner;
    if(session.applying || session.stopped ||
        std::any_of(paths.begin(),paths.end(),IsManagedShellLocationShortcut) ||
        !session.desktopSource.CanRecycle(paths))return;
    const HWND hwnd=window.Handle();
    const auto subject=paths.size()==1
        ? L"桌面上的“"+std::filesystem::u8path(paths.front()).filename().wstring()+L"”"
        : L"选中的 "+std::to_wstring(paths.size())+L" 个桌面项目";
    const auto prompt=L"要将"+subject+L"移入回收站吗？\n\n移入回收站后，可以从回收站恢复。";
    // Both the confirmation and the Shell operation pump window messages.
    session.applying=true;
    const int choice=MessageBoxW(hwnd,prompt.c_str(),L"移入回收站",MB_OKCANCEL|MB_ICONWARNING|MB_DEFBUTTON2);
    if(choice!=IDOK || !IsWindow(hwnd) || session.stopped){
        session.applying=false;
        return;
    }
    const auto removed=session.desktopSource.Recycle(hwnd,paths);
    session.applying=false;
    if(!IsWindow(hwnd) || session.stopped)return;
    std::set<std::string> keys;
    for(const auto& removedPath:removed)keys.insert(PathKey(removedPath));
    if(!keys.empty() && !owner.Apply([&](auto& state){
        for(auto& collection:state.collections){
            auto& items=collection.items;
            items.erase(std::remove_if(items.begin(),items.end(),[&](const auto& item){
                return keys.count(PathKey(item.path))!=0;
            }),items.end());
        }
    })){owner.desktopSource.Refresh();owner.Publish(true);return;}
    const bool failed=removed.size()!=paths.size();
    if(failed)owner.error="recycle";
    owner.desktopSource.Refresh();owner.Publish(failed);
}
void OrganizerSession::Impl::Entry::Command(UINT command){
    if(owner.stopped||owner.applying)return;
    if(command==CheckFocus){CheckLostFocus();return;}
    if(command==MergeCommand){owner.FinishMerge();return;}
    if(interaction.Dragging()||marquee)CancelDrag();
    if(command==LumeWidgetMenu::OrganizerDeleteIcon){DeleteIcons(SelectedPaths());return;}
    if(command==LumeWidgetMenu::OrganizerRemoveIcon){
        if(!interaction.Selected().empty())RemoveSelection();else if(view.selected)Remove(*view.selected);
        return;
    }
    if(command==3){owner.Create(*this);return;}
    if(command==11){owner.Select(id);if(owner.openSettings)owner.openSettings();return;}
    if(command==1){owner.Close(*this);return;}
    if(command==LumeWidgetMenu::AcrylicCommand){owner.Native(*this,WidgetAction::Acrylic,window.Bounds());return;}
    if(command==LumeWidgetMenu::OrganizerMaterialNone){owner.Native(*this,WidgetAction::Transparent,window.Bounds());return;}
    if(command==8||command==9){owner.Native(*this,command==8?WidgetAction::Liquid:WidgetAction::Frosted,window.Bounds());return;}
    if(command==10){owner.Native(*this,WidgetAction::Reset,window.Bounds());return;}
    if(command==12){owner.Native(*this,WidgetAction::Lock,window.Bounds());return;}
    if(command==4||command==5){
        FinishTitle(false);CloseSearch();
        const bool temporary=view.temporaryExpanded;view.temporaryExpanded=false;
        const bool ok=owner.Apply([&](auto& state){
            organizer::Find(state,id)->mode=command==4?organizer::Mode::Collapsed:organizer::Mode::Expanded;
        });
        if(!ok&&temporary){view.temporaryExpanded=true;Configure();}
        owner.Publish(!ok);return;
    }
    if(command!=6&&command!=7)return;
    const bool ok=owner.Apply([&](auto& state){
        auto* c=organizer::Find(state,id);
        c->layout=command==6?organizer::Layout::List:organizer::Layout::Icons;
    });
    owner.Publish(!ok);
}
void OrganizerSession::Impl::Entry::Menu(LPARAM l){
    POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    const bool keyboardInvocation=point.x==-1&&point.y==-1;
    if(keyboardInvocation)GetCursorPos(&point);
    MenuAt(point,keyboardInvocation);
}
void OrganizerSession::Impl::Entry::MenuAt(POINT point,bool keyboardInvocation){
    if(menu)return;
    if(pressed||interaction.Dragging()||marquee)CancelDrag();
    pointer.reset();hover.reset();window.Paint();
    const auto* c=Collection();if(!c)return;
    // On an icon (or the Menu key with one focused) the menu acts on it:
    // a click outside the current selection selects just that icon.
    bool item=false;std::optional<std::size_t> itemIndex;
    if(keyboardInvocation){
        item=view.selected.has_value()||!interaction.Selected().empty();
        if(view.selected&&*view.selected<c->items.size())itemIndex=*view.selected;
        else if(!interaction.Selected().empty()){
            const auto& focused=interaction.Selected().back();
            for(std::size_t i=0;i<c->items.size();++i)if(c->items[i].id==focused){itemIndex=i;break;}
        }
    }
    else{
        POINT client=point;ScreenToClient(window.Handle(),&client);
        const auto p=ClientPoint(window.Handle(),MAKELPARAM(client.x,client.y));const auto b=window.Bounds();
        const auto hit=HitOrganizer(static_cast<float>(b.width),static_cast<float>(b.height),*c,p.x,p.y,view);
        if(hit.kind==OrganizerHit::Kind::Item){
            item=true;itemIndex=hit.index;
            if(!interaction.IsSelected(c->items[hit.index].id))SelectFocus(hit.index);
            window.Paint();
        }
    }
    if(item){
        auto paths=SelectedPaths();
        if(paths.empty())return;
        const auto index=itemIndex&&*itemIndex<c->items.size()?*itemIndex:
            static_cast<std::size_t>(std::find_if(c->items.begin(),c->items.end(),[&](const auto& entry){
                return entry.path==paths.front();
            })-c->items.begin());
        if(index>=c->items.size())return;
        if(IsManagedShellLocationShortcut(c->items[index].path)){
            // Treat the link as a system reference, not an editable cache file.
            if(paths.size()!=1){SelectFocus(index);window.Paint();}
            const auto itemId=c->items[index].id;
            const auto tabId=c->id;
            menu=true;
            const auto command=LumeWidgetMenu::ShowOrganizerSystemItem(window.Handle(),point);
            menu=false;
            if(owner.stopped||stopping||owner.applying||ContentId()!=tabId)return;
            if(command==LumeWidgetMenu::OrganizerRemoveIcon)RemoveIds({itemId});
            else if(command==LumeWidgetMenu::OrganizerOpenSystemItem){
                const auto* active=Collection();
                if(!active)return;
                const auto found=std::find_if(active->items.begin(),active->items.end(),[&](const auto& entry){return entry.id==itemId;});
                if(found!=active->items.end())Open(static_cast<std::size_t>(found-active->items.begin()));
            }
            return;
        }
        // Explorer builds multi-item menus from a single parent.
        if(paths.size()>1&&(!SameShellParent(paths)||
            std::any_of(paths.begin(),paths.end(),IsManagedShellLocationShortcut))){
            SelectFocus(index);window.Paint();paths={c->items[index].path};
        }
        std::vector<std::wstring> shellPaths;shellPaths.reserve(paths.size());
        for(const auto& itemPath:paths)shellPaths.push_back(Wide(itemPath));
        menu=true;
        const bool shown=owner.shellContextMenu(window.Handle(),point,shellPaths);
        if(!shown&&paths.size()>1){
            SelectFocus(index);window.Paint();
            owner.shellContextMenu(window.Handle(),point,{Wide(c->items[index].path)});
        }
        menu=false;
        return;
    }
    const auto tabId=c->id;
    Gdiplus::GdiplusStartupInput input;ULONG_PTR token=0;
    if(Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok)return;
    menu=true;
    const auto command=LumeWidgetMenu::ShowOrganizer(window.Handle(),point,
        c->mode==organizer::Mode::Collapsed,c->layout==organizer::Layout::List,c->frosted,c->locked,c->transparent,true,c->acrylic);
    menu=false;Gdiplus::GdiplusShutdown(token);
    if(command==1){if(ContentId()==tabId)owner.Close(*this,true);}
    else Command(command);
}
void OrganizerSession::Impl::Entry::HideNameTip(){
    if(!nameTip||nameTipHit.kind==OrganizerHit::Kind::None)return;
    nameTipHit={};
    TTTOOLINFOW tool{};tool.cbSize=TTTOOLINFOW_V2_SIZE;tool.hwnd=window.Handle();tool.uId=1;
    SendMessageW(nameTip,TTM_TRACKACTIVATE,FALSE,reinterpret_cast<LPARAM>(&tool));
}
bool OrganizerSession::Impl::Entry::CanShowNameTip(OrganizerHit hit)const{
    const auto* collection=Collection();
    return collection&&(!ItemHit(hit)||collection->showNames)&&
        !pressed&&!marquee&&!externalDrop&&!editor&&!menu&&GetCapture()==nullptr&&
        (ItemHit(hit)||hit.kind==OrganizerHit::Kind::Title||hit.kind==OrganizerHit::Kind::Tab);
}
void OrganizerSession::Impl::Entry::ShowNameTip(HWND hwnd,OrganizerHit hit,LPARAM location){
    const auto* collection=Collection();
    if(!collection||!CanShowNameTip(hit)||!IsWindowVisible(hwnd))return;
    std::wstring name;
    if(ItemHit(hit)&&hit.index<collection->items.size())name=Wide(collection->items[hit.index].name);
    else if(hit.kind==OrganizerHit::Kind::Tab&&hit.index<view.tabs.size())name=view.tabs[hit.index];
    else if(hit.kind==OrganizerHit::Kind::Title&&view.tabs.empty())name=Wide(collection->title);
    if(name.empty())return;

    POINT cursor{GET_X_LPARAM(location),GET_Y_LPARAM(location)};
    ClientToScreen(hwnd,&cursor);
    if(WindowFromPoint(cursor)!=hwnd)return;
    TTTOOLINFOW tool{};tool.cbSize=TTTOOLINFOW_V2_SIZE;tool.hwnd=hwnd;tool.uId=1;
    if(!nameTip){
        INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES};
        if(!InitCommonControlsEx(&controls))return;
        nameTip=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE,TOOLTIPS_CLASSW,nullptr,
            WS_POPUP|TTS_NOPREFIX|TTS_ALWAYSTIP,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,
            hwnd,nullptr,owner.instance,nullptr);
        if(!nameTip)return;
        tool.uFlags=TTF_TRACK|TTF_ABSOLUTE|TTF_TRANSPARENT;
        if(!window_layer::Register(nameTip,window_layer::Kind::Popup,hwnd)||
            !SendMessageW(nameTip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tool))){
            DestroyWindow(nameTip);nameTip=nullptr;return;
        }
    }
    const auto dpi=static_cast<int>(GetDpiForWindow(hwnd));
    nameTipText=std::move(name);tool.lpszText=nameTipText.data();
    SendMessageW(nameTip,TTM_SETMAXTIPWIDTH,0,MulDiv(480,dpi,96));
    SendMessageW(nameTip,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&tool));
    SendMessageW(nameTip,TTM_TRACKPOSITION,0,MAKELPARAM(cursor.x+MulDiv(12,dpi,96),cursor.y+MulDiv(20,dpi,96)));
    nameTipHit=hit;
    SendMessageW(nameTip,TTM_TRACKACTIVATE,TRUE,reinterpret_cast<LPARAM>(&tool));
}
std::optional<LRESULT> OrganizerSession::Impl::Entry::HandleTimer(HWND hwnd, WPARAM w) {
    if(w==IconRetryTimer){
        if(!iconRetryArmed)return 0;
        KillTimer(hwnd,IconRetryTimer);
        iconRetryArmed=false;iconRetryAt=0;
        if(!window.ContentVisible()||stopping||owner.stopped)return 0;
        // The cache owns the five- and thirty-second cooldowns and
        // per-path attempt limit. Successful icons are never reloaded.
        SharedOrganizerIconCache().RetryMissing();
        PlanIconRetry(window.ContentVisible());
        return 0;
    }
    if(w==ScrollBarFadeTimer){
        KillTimer(hwnd,ScrollBarFadeTimer);
        if(!scrollBarHover&&!scrollBarDragging&&scrollBarAlpha>0.f){
            if(!reducedMotion&&lastMotionTime<=0.0)lastMotionTime=NowSeconds()-.008;
            window.Paint();
        }
        return 0;
    }
    if(w==DropHoverTimer){
        if(!dropHoverPending)return 0;
        if(GetTickCount64()<dropHoverDue)return 0;
        KillTimer(hwnd,DropHoverTimer);dropHoverPending=false;
        if(!externalDrop||dropHoverTarget.empty())return 0;
        if(dropHoverTarget!=ContentId()){
            const auto tabs=organizer::Tabs(owner.state,id);
            for(std::size_t i=0;i<tabs.size();++i)if(tabs[i]->id==dropHoverTarget){Activate(i);break;}
        }
        if(Collapsed()){ExpandTemporarily(false);dropExpanded=view.temporaryExpanded;}
        return 0;
    }
    if(w==TabPressTimer){
        KillTimer(hwnd,TabPressTimer);
        if(pressed&&pressed->kind==OrganizerHit::Kind::Tab&&!dragging&&view.tabs.size()>1){
            view.liftedTab=pressed->index;dragging=true;SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
            POINT cursor{};GetCursorPos(&cursor);ScreenToClient(hwnd,&cursor);
            TrackLiftedTab(hwnd,MAKELPARAM(cursor.x,cursor.y));window.Paint();
        }
        return 0;
    }
    return {};
}
std::optional<LRESULT> OrganizerSession::Impl::Entry::HandleKey(UINT message, WPARAM w, LPARAM l) {
    if(w==VK_ESCAPE&&(interaction.Dragging()||marquee||pressed)){CancelDrag();return 0;}
    if(interaction.Dragging()||marquee)return 0;
    if(w==VK_ESCAPE&&view.searchOpen){CloseSearch();return 0;}
    if(w==VK_ESCAPE&&view.temporaryExpanded){CollapseTemporary();return 0;}
    if(Collapsed()&&(w==VK_RETURN||w==VK_SPACE)){ExpandTemporarily();return 0;}
    if(w=='A'&&(GetKeyState(VK_CONTROL)&0x8000)){
        interaction.SelectAll(ItemIds(true));SyncSelection();if(!view.selection.empty())view.selected=view.selection.front();
        window.Paint();return 0;
    }
    if(w=='F'&&(GetKeyState(VK_CONTROL)&0x8000)){if(!view.searchOpen)ToggleSearch();else if(editor)SetFocus(editor);return 0;}
    if(w==VK_APPS||(w==VK_F10&&(GetKeyState(VK_SHIFT)&0x8000))){Menu(MAKELPARAM(-1,-1));return 0;}
    if((w==VK_RETURN||w==VK_F2)&&titleFocused){BeginEditor(TitleEditor);return 0;}
    if(w==VK_F2&&view.selected){BeginItemRename(*view.selected);return 0;}
    if((w==VK_RETURN||w==VK_SPACE)&&view.selected){Open(*view.selected);return 0;}
    if(w==VK_DELETE&&!interaction.Selected().empty()){RemoveSelection();return 0;}
    if(w==VK_TAB&&(GetKeyState(VK_CONTROL)&0x8000)){CycleTab((GetKeyState(VK_SHIFT)&0x8000)!=0);return 0;}
    if(w==VK_TAB){
        const auto visible=VisibleIndices();
        if(!view.selected&&!titleFocused)titleFocused=true;
        else if(titleFocused){titleFocused=false;if(!visible.empty())view.selected=visible.front();}
        else{
            const auto found=std::find(visible.begin(),visible.end(),*view.selected);
            if(found!=visible.end()&&found+1!=visible.end())view.selected=*(found+1);
            else{view.selected.reset();titleFocused=true;}
        }
        if(view.selected)SelectFocus(*view.selected);else{interaction.Clear();SyncSelection();}
        RevealSelection();window.Paint();return 0;
    }
    if((w==VK_LEFT||w==VK_RIGHT||w==VK_UP||w==VK_DOWN)&&view.selected){
        const auto* c=Collection();const auto selected=*view.selected;
        const bool back=w==VK_LEFT||w==VK_UP;
        const bool alt=(GetKeyState(VK_MENU)&0x8000)||
            (message==WM_SYSKEYDOWN&&(l&(static_cast<LPARAM>(1)<<29)));
        if(alt&&!view.filtered&&
            (w==VK_LEFT||w==VK_RIGHT||Collapsed())){
            if((back&&selected>0)||(!back&&selected+1<c->items.size())){
                std::vector<std::string> ids;for(const auto& item:c->items)ids.push_back(item.id);
                const auto next=back?selected-1:selected+1;std::swap(ids[selected],ids[next]);
                const auto content=ContentId();
                const bool ok=owner.Apply([&](auto& state){organizer::Reorder(*organizer::Find(state,content),ids);});
                if(ok)SelectFocus(next);
                owner.Publish(!ok);
            }
        }else{
            const auto visible=VisibleIndices();
            const auto found=std::find(visible.begin(),visible.end(),selected);
            if(found!=visible.end()){
                if(back&&found!=visible.begin())SelectFocus(*(found-1),false,(GetKeyState(VK_SHIFT)&0x8000)!=0);
                else if(!back&&found+1!=visible.end())SelectFocus(*(found+1),false,(GetKeyState(VK_SHIFT)&0x8000)!=0);
            }
        }
        RevealSelection();window.Paint();return 0;
    }
    return {};
}
LRESULT OrganizerSession::Impl::Entry::HandleFileDrop(HDROP drop) {
    struct FinishDrop {HDROP handle;~FinishDrop(){DragFinish(handle);}} finish{drop};
    const UINT count=DragQueryFileW(drop,0xffffffff,nullptr,0);
    bool valid=true;std::size_t pathBytes=0;std::vector<std::string> paths;
    paths.reserve(std::min<std::size_t>(count,256));
    for(UINT i=0;valid&&i<count;++i){
        const UINT length=DragQueryFileW(drop,i,nullptr,0);
        if(!length||length>32767){valid=false;break;}
        std::wstring value(length+1,L'\0');
        if(DragQueryFileW(drop,i,value.data(),length+1)!=length){valid=false;break;}
        value.resize(length);const auto text=OrganizerUtf8(value);
        constexpr auto overhead=1+2*sizeof(std::string);
        const auto remaining=organizer::MaxStateBytes-pathBytes;
        if(text.empty()||remaining<overhead||text.size()>remaining-overhead){valid=false;break;}
        pathBytes+=text.size()+overhead;paths.push_back(text);
    }
    const bool ok=valid&&owner.AddPaths(ContentId(),paths);if(!valid)owner.error="invalid";
    owner.Publish(!ok);return 0;
}
std::optional<LRESULT> OrganizerSession::Impl::Entry::Event(HWND hwnd,UINT message,WPARAM w,LPARAM l){
    if(owner.stopped||stopping||!Collection())return {};
    static const UINT dragImageMessage=RegisterWindowMessageW(DI_GETDRAGIMAGE);
    if(dragImageMessage&&message==dragImageMessage)
        return ExportDragImage(reinterpret_cast<SHDRAGIMAGE*>(l))?TRUE:FALSE;
    const auto hitAt=[&]{
        const auto b=window.Bounds();
        const auto [x,y]=ClientPoint(hwnd,l);
        auto hit=HitOrganizer(static_cast<float>(b.width),static_cast<float>(b.height),*Collection(),x,y,view);
        if(view.folding&&hit.kind!=OrganizerHit::Kind::Tab)return OrganizerHit{OrganizerHit::Kind::Header,0};
        // Every empty margin can drag the window, including its sides
        // and footer. Route them through the same click/drag handling.
        if(hit.kind==OrganizerHit::Kind::None&&(Collapsed()||!InViewport({x,y})))hit={OrganizerHit::Kind::Header,0};
        return hit;
    };
    if(message==WM_MOUSEHOVER){ShowNameTip(hwnd,hitAt(),l);return 0;}
    switch(message){
    case WM_SIZE:case WM_MOVE:case WM_DPICHANGED:case WM_MOUSELEAVE:case WM_KILLFOCUS:
    case WM_MOUSEWHEEL:case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:case WM_CONTEXTMENU:case WM_KEYDOWN:
        HideNameTip();
        break;
    }
    if(message==WM_SETTINGCHANGE){
        RefreshMotionSettings();
        if(reducedMotion&&(view.folding||view.unfold<1.f))Configure();
        else window.Paint();
        return {};
    }
    if(message==WM_TIMER)return HandleTimer(hwnd,w);
    if(message==NativeWidgetWindow::FrameMessage){
        // Release the vblank latch only AFTER this frame finishes painting,
        // so a 240 Hz FrameClock cannot re-post FrameMessage mid-Paint
        // and starve lower-priority Win32 input messages (WM_MOUSEWHEEL / WM_MOUSEMOVE).
        struct ConsumeGuard {
            FrameClock& clock;
            ~ConsumeGuard(){clock.Consumed();}
        } consume{motionClock};
        if(!motionClockActive)return 0;
        DrainPendingWheel(hwnd);
        StepMotionFrame();return 0;
    }
    if(message==WM_CONTEXTMENU){Menu(l);return 0;}
    if(message==organizer_icon_ipc::ContextMenuFinishedMessage){owner.desktopSource.Refresh();return 0;}
    if(message==WM_COMMAND){
        const auto command=LOWORD(w);
        if(command==CheckFocus||command==MergeCommand||command==LumeWidgetMenu::OrganizerMaterialNone||
            (command>=1&&command<=LumeWidgetMenu::OrganizerDeleteIcon)){Command(command);return 0;}
    }
    if(message==WM_CTLCOLOREDIT&&editor&&reinterpret_cast<HWND>(l)==editor){
        const auto dc=reinterpret_cast<HDC>(w);SetTextColor(dc,RGB(255,255,255));
        // Original organizer inputs: transparent search, white 6% title.
        const BYTE channel=editorMatte?255:editorKind==TitleEditor?15:0;
        const auto color=RGB(channel,channel,channel);SetBkColor(dc,color);SetDCBrushColor(dc,color);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    if(message==WM_GETMINMAXINFO){
        auto* limits=reinterpret_cast<MINMAXINFO*>(l);const auto dpi=static_cast<int>(GetDpiForWindow(hwnd));
        const bool compact=Collapsed()&&!view.folding;
        limits->ptMinTrackSize={MulDiv(compact?OrganizerCollapsedWidth:ExpandedMinWidth,dpi?dpi:96,96),
            MulDiv(compact?OrganizerCollapsedHeight:ExpandedMinHeight,dpi?dpi:96,96)};
        limits->ptMaxTrackSize={MulDiv(compact?OrganizerCollapsedWidth:ExpandedMaxWidth,dpi?dpi:96,96),
            MulDiv(compact?OrganizerCollapsedHeight:ExpandedMaxHeight,dpi?dpi:96,96)};
        return 0;
    }
    if(message==WM_MOVE&&windowMoving){POINT cursor{};GetCursorPos(&cursor);owner.HighlightMerge(*this,cursor);}
    if(message==WM_SIZE||message==WM_MOVE||message==WM_DPICHANGED){
        PositionEditor();
        if(message==WM_DPICHANGED)RefreshIcons(HIWORD(w));
        else if(message==WM_SIZE)RefreshIcons();
        return {};
    }
    if(message==WM_KILLFOCUS){
        if(interaction.Dragging()||marquee)CancelDrag();
        scrollBarDragging=false;scrollBarHover=false;
        pointer.reset();PostMessageW(hwnd,WM_COMMAND,CheckFocus,0);window.Paint();return {};
    }
    if(message==WM_MOUSEWHEEL){
        bool changed=ApplyWheelDelta(hwnd,w,l);
        changed|=DrainPendingWheel(hwnd);
        if(!changed)return 0;
        const double now=NowSeconds();
        if(!motionClockActive||reducedMotion){
            if(!reducedMotion&&lastMotionTime<=0.0)lastMotionTime=now-.008;
            window.Paint();
        }else{
            pendingInteractivePaint=true;
        }
        return 0;
    }
    if(message==WM_LBUTTONDBLCLK){
        const auto hit=hitAt();lastClick=0;pressed.reset();
        if(hit.kind==OrganizerHit::Kind::Item){
            if(w&(MK_CONTROL|MK_SHIFT)){SelectFocus(hit.index,(w&MK_CONTROL)!=0,(w&MK_SHIFT)!=0);window.Paint();return 0;}
            // Launch first; selection and repaint follow so they never delay the program.
            titleFocused=false;Open(hit.index);SelectFocus(hit.index);window.Paint();return 0;
        }
        if(hit.kind==OrganizerHit::Kind::Title){BeginEditor(TitleEditor);return 0;}
        if(hit.kind==OrganizerHit::Kind::Tab){
            KillTimer(hwnd,TabPressTimer);view.liftedTab.reset();
            if(TabId(hit.index)!=ContentId())Activate(hit.index);
            BeginEditor(TitleEditor);return 0;
        }
    }
    if(message==WM_LBUTTONDOWN){
        FinishTitle(true);
        if(!Collapsed()){
            const auto point=ClientPoint(hwnd,l);
            const auto b=window.Bounds();
            const auto layout=LayoutOrganizer(static_cast<float>(b.width),static_cast<float>(b.height),*Collection(),view);
            if(ScrollBarHit(layout,point,static_cast<float>(b.width))){
                const auto& th=layout.scrollThumb;
                if(point.y>=th.y&&point.y<=th.y+th.height){
                    scrollBarDragOffset=point.y-th.y;
                }else{
                    scrollBarDragOffset=th.height*.5f;
                    DragScrollBarTo(point.y);
                }
                scrollBarDragging=true;scrollBarHover=true;pressed.reset();dragging=false;
                WakeScrollBar(NowSeconds());
                SetCapture(hwnd);SetFocus(hwnd);window.Paint();return 0;
            }
        }
        const auto hit=hitAt();
        if(hit.kind==OrganizerHit::Kind::Header||hit.kind==OrganizerHit::Kind::Title||hit.kind==OrganizerHit::Kind::Tab){
            ClearSelection();
            if(view.searchOpen)CloseSearch();
        }
        if(hit.kind==OrganizerHit::Kind::None&&view.searchOpen){
            ClearSelection();
            CloseSearch();
            SetFocus(hwnd);
            return 0;
        }
        if(hit.kind!=OrganizerHit::Kind::None){
            pressed=hit;pressPoint={GET_X_LPARAM(l),GET_Y_LPARAM(l)};dragging=false;
            pointer=ClientPoint(hwnd,l);clickCollapse=false;
            titleFocused=hit.kind==OrganizerHit::Kind::Title||hit.kind==OrganizerHit::Kind::Tab;
            if(hit.kind==OrganizerHit::Kind::Tab){
                GetCursorPos(&tabPressScreen);view.liftedTab.reset();tabPressTick=GetTickCount();
                if(view.tabs.size()>1)SetTimer(hwnd,TabPressTimer,TabPressMilliseconds,nullptr);
            }
            if(ItemHit(hit)){
                const bool control=(w&MK_CONTROL)!=0,shift=(w&MK_SHIFT)!=0;
                clickCollapse=!control&&!shift&&interaction.IsSelected(Collection()->items[hit.index].id);
                SelectFocus(hit.index,control,shift,true);titleFocused=false;
            }
            SetCapture(hwnd);SetFocus(hwnd);window.Paint();return 0;
        }
        const auto point=ClientPoint(hwnd,l);
        if(InViewport(point)&&!Collapsed()){
            pressPoint={GET_X_LPARAM(l),GET_Y_LPARAM(l)};pointer=point;dragging=false;lastClick=0;
            marqueeBase=(w&MK_CONTROL)?interaction.Selected():std::vector<std::string>{};
            if(!(w&MK_CONTROL))ClearSelection();
            marqueeStartScroll=view.scroll;
            marquee=WidgetRect{point.x,point.y,0,0};SetCapture(hwnd);SetFocus(hwnd);window.Paint();return 0;
        }
    }
    if(message==WM_MOUSEMOVE){
        pointer=ClientPoint(hwnd,l);
        if(scrollBarDragging){
            DragScrollBarTo(pointer->y);
            WakeScrollBar(NowSeconds());
            RequestVBlankPaint();
            return 0;
        }
        if(marquee){MarqueeSelection(*pointer);RequestVBlankPaint();return 0;}
        const auto hit=hitAt();
        if(!SameHit(hit,nameTipHit))HideNameTip();
        if(nameTipHit.kind==OrganizerHit::Kind::None&&CanShowNameTip(hit)){
            TRACKMOUSEEVENT track{sizeof(track),TME_HOVER,hwnd,HOVER_DEFAULT};
            TrackMouseEvent(&track);
        }
        if(pressed&&pressed->kind==OrganizerHit::Kind::Tab&&view.liftedTab){
            // A lifted tab follows the cursor with a card that says what
            // releasing will do: reorder, detach or merge.
            dragging=true;TrackLiftedTab(hwnd,l);SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
            RequestVBlankPaint();return 0;
        }
        const auto tabHover=hit.kind==OrganizerHit::Kind::Tab?std::optional<std::size_t>(hit.index):std::nullopt;
        if(view.hoverTab!=tabHover){view.hoverTab=tabHover;RequestVBlankPaint();}
        // While a tab press may still become a long press, tolerate hand
        // movement instead of starting the window move at once.
        const bool holding=pressed&&pressed->kind==OrganizerHit::Kind::Tab&&view.tabs.size()>1&&
            GetTickCount()-tabPressTick<TabPressMilliseconds;
        const auto dpi=static_cast<int>(GetDpiForWindow(hwnd)?GetDpiForWindow(hwnd):96);
        const int slopX=holding?MulDiv(TabPressSlop,dpi,96):GetSystemMetrics(SM_CXDRAG);
        const int slopY=holding?MulDiv(TabPressSlop,dpi,96):GetSystemMetrics(SM_CYDRAG);
        if(pressed&&(std::abs(GET_X_LPARAM(l)-pressPoint.x)>slopX||std::abs(GET_Y_LPARAM(l)-pressPoint.y)>slopY)){
            dragging=true;lastClick=0;
            const bool header=pressed->kind==OrganizerHit::Kind::Title||pressed->kind==OrganizerHit::Kind::Header||
                pressed->kind==OrganizerHit::Kind::Tab;
            if(header&&!Locked()){MoveWindow(hwnd,l);return 0;}
            if(header){KillTimer(hwnd,TabPressTimer);pressed.reset();ReleaseCapture();return 0;}
            if(pressed->kind==OrganizerHit::Kind::Item&&!view.filtered&&!interaction.Dragging()){
                dragPrimary=Collection()->items[pressed->index].id;
                dragOriginal=ItemIds();interaction.BeginDrag(dragOriginal,dragPrimary);SyncSelection();
                const auto layout=Layout();
                const auto found=std::find_if(layout.cells.begin(),layout.cells.end(),[&](const auto& cell){return cell.index==pressed->index;});
                const auto start=ClientPoint(hwnd,MAKELPARAM(pressPoint.x,pressPoint.y));
                dragOffset=found!=layout.cells.end()?OrganizerPoint{start.x-found->bounds.x,start.y-found->bounds.y}:OrganizerPoint{};
            }
        }
        if(interaction.Dragging()){
            // Leaving the window drags the files to other programs, as
            // from the desktop; the arrangement inside is left as it was.
            // Released over the desktop itself, the icons leave the organizer.
            POINT screen{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(hwnd,&screen);
            RECT frame{};GetWindowRect(hwnd,&frame);
            if(!PtInRect(&frame,screen)){
                // Over the desktop the icons stay with us, as on the Dock;
                // over a program they are handed to it as files.
                if(owner.overDesktop(screen)){ShowRemoveGhost(screen);return 0;}
                HideRemoveGhost();
                std::vector<std::wstring> paths;const auto ids=interaction.Dragged();
                if(const auto* c=Collection())
                    for(const auto& dragId:ids)
                        for(const auto& item:c->items)if(item.id==dragId){paths.push_back(Wide(item.path));break;}
                const auto sourceContent=ContentId();
                PrepareExportImage();
                CancelDrag();hover.reset();
                owner.exportDropCollection.reset();owner.exporting=true;
                const bool removed=owner.drag(hwnd,paths);
                owner.exporting=false;
                const bool returned=owner.exportDropCollection==sourceContent;
                owner.exportDropCollection.reset();
                exportImage={};
                // Returning to the source is accepted as a duplicate by
                // the receiver; it must not delete the original reference.
                // A hover may have switched tabs while Shell held the drag.
                if(removed&&!returned&&!owner.stopped&&!stopping)RemoveIds(ids,sourceContent);
                return 0;
            }
            HideRemoveGhost();
            PreviewDrag(*pointer);hover.reset();RequestVBlankPaint();return 0;
        }
        const auto b=window.Bounds();
        const bool nextBarHover=!Collapsed()&&!interaction.Dragging()&&!marquee&&
            ScrollBarHit(Layout(),*pointer,static_cast<float>(b.width));
        if(nextBarHover!=scrollBarHover){
            scrollBarHover=nextBarHover;
            if(scrollBarHover)WakeScrollBar(NowSeconds());
            RequestVBlankPaint();
        }
        const auto next=ItemHit(hit)?std::optional<std::size_t>(hit.index):std::nullopt;
        const auto* host=Host();
        const bool hoverMagnify=(!host||host->hoverMagnify)&&!Collapsed()&&InViewport(*pointer);
        if(hover!=next||hoverMagnify){
            hover=next;
            RequestVBlankPaint();
        }
        return {};
    }
    if(message==WM_CAPTURECHANGED){
        // A release reads the insertion slot before releasing capture.
        if(scrollBarDragging){scrollBarDragging=false;WakeScrollBar(NowSeconds());window.Paint();return {};}
        if(!pressed){HideTabGhost();owner.EndMergeHighlight();}
        if(interaction.Dragging()||marquee)CancelDrag();else{pressed.reset();dragging=false;}
        return {};
    }
    if(message==WM_MOUSELEAVE){
        hover.reset();view.hoverTab.reset();
        if(scrollBarHover&&!scrollBarDragging){scrollBarHover=false;scrollBarHoldUntil=NowSeconds()+.25;}
        if(!interaction.Dragging()&&!marquee)pointer.reset();
        window.Paint();return {};
    }
    if(message==WM_LBUTTONUP&&scrollBarDragging){
        scrollBarDragging=false;
        if(GetCapture()==hwnd)ReleaseCapture();
        WakeScrollBar(NowSeconds());
        window.Paint();return 0;
    }
    if(message==WM_LBUTTONUP&&marquee){
        MarqueeSelection(ClientPoint(hwnd,l));marquee.reset();marqueeBase.clear();
        if(GetCapture()==hwnd)ReleaseCapture();
        window.Paint();return 0;
    }
    if(message==WM_LBUTTONUP&&pressed){
        const auto hit=hitAt(),down=*pressed;const bool moved=dragging;
        if(interaction.Dragging()&&RemoveGhostShown()){
            const auto ids=interaction.Dragged();CancelDrag();RemoveIds(ids);lastClick=0;return 0;
        }
        if(interaction.Dragging()){
            pointer=ClientPoint(hwnd,l);PreviewDrag(*pointer);CommitDrag(InViewport(*pointer));lastClick=0;return 0;
        }
        const auto slot=view.tabInsert;
        pressed.reset();dragging=false;if(GetCapture()==hwnd)ReleaseCapture();
        KillTimer(hwnd,TabPressTimer);
        if(down.kind==OrganizerHit::Kind::Tab&&view.liftedTab){
            const auto from=*view.liftedTab;const auto tabId=TabId(from);view.liftedTab.reset();lastClick=0;
            HideTabGhost();
            POINT cursor{};GetCursorPos(&cursor);owner.EndMergeHighlight();window.Paint();
            if(tabId.empty())return 0;
            if(const auto* target=owner.MergeTargetAt(*this,cursor))owner.RequestMerge(tabId,target->id,true);
            else if(slot)owner.MoveTab(tabId,*slot>from?*slot-1:*slot);
            else if(!WindowContains(cursor))owner.Detach(*this,tabId,cursor);
            return 0;
        }
        if(moved){
            return 0;
        }
        if(!SameHit(hit,down)){lastClick=0;return 0;}
        if(Collapsed()&&(hit.kind==OrganizerHit::Kind::Title||hit.kind==OrganizerHit::Kind::Header||hit.kind==OrganizerHit::Kind::Tab)){
            if(hit.kind==OrganizerHit::Kind::Tab&&TabId(hit.index)!=ContentId())Activate(hit.index);
            lastClick=0;ExpandTemporarily();return 0;
        }
        if(hit.kind==OrganizerHit::Kind::Item&&clickCollapse){SelectFocus(hit.index);window.Paint();}
        if(hit.kind==OrganizerHit::Kind::Item&&(w&(MK_CONTROL|MK_SHIFT))){lastClick=0;return 0;}
        if(hit.kind==OrganizerHit::Kind::Search){lastClick=0;ToggleSearch();return 0;}
        if(hit.kind==OrganizerHit::Kind::Header){lastClick=0;return 0;}
        if(hit.kind==OrganizerHit::Kind::Tab&&TabId(hit.index)!=ContentId()){
            lastClick=GetTickCount();lastHit=hit;lastPoint={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            Activate(hit.index);return 0;
        }
        // Also works with hosts registered before CS_DBLCLKS was enabled.
        const DWORD now=GetTickCount();
        const bool twice=lastClick&&SameHit(hit,lastHit)&&now-lastClick<=GetDoubleClickTime()&&
            std::abs(GET_X_LPARAM(l)-lastPoint.x)<=GetSystemMetrics(SM_CXDOUBLECLK)&&
            std::abs(GET_Y_LPARAM(l)-lastPoint.y)<=GetSystemMetrics(SM_CYDOUBLECLK);
        lastClick=now;lastHit=hit;lastPoint={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if(twice){
            lastClick=0;
            if(hit.kind==OrganizerHit::Kind::Item)Open(hit.index);
            else if(hit.kind==OrganizerHit::Kind::Title||hit.kind==OrganizerHit::Kind::Tab)BeginEditor(TitleEditor);
        }
        return 0;
    }
    if(message==WM_KEYDOWN||message==WM_SYSKEYDOWN)return HandleKey(message,w,l);
    if(message==WM_DROPFILES)return HandleFileDrop(reinterpret_cast<HDROP>(w));
    return {};
}
}
