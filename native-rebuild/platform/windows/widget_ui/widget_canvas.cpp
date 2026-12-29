#include "platform/windows/widget_ui/widget_canvas.h"
#include "platform/windows/widget_ui/ui_font.h"
#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <iterator>
#include <list>
#include <map>
#include <tuple>
#include <unordered_map>
namespace lume::platform::windows {
namespace {
template<class T> struct Com {
    T* value=nullptr;
    ~Com(){Reset();}
    Com()=default;Com(const Com&)=delete;Com& operator=(const Com&)=delete;
    T* operator->()const{return value;}
    void Reset(){if(value)value->Release();value=nullptr;}
    T** Put(){Reset();return &value;}
};
struct Factories {
    Com<ID2D1Factory> draw;
    Com<IDWriteFactory> write;
    Com<IWICImagingFactory> imaging;
    bool Initialize(){
        return SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,draw.Put()))&&
            SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),reinterpret_cast<IUnknown**>(write.Put())))&&
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(imaging.Put())));
    }
};
// These objects have apartment/thread affinity; no process-wide strong owner.
std::shared_ptr<Factories> AcquireFactories(){
    thread_local std::weak_ptr<Factories> shared;
    auto result=shared.lock();
    if(!result){result=std::make_shared<Factories>();if(!result->Initialize())return {};shared=result;}
    return result;
}
D2D1_RECT_F Rect(WidgetRect r){return D2D1::RectF(r.x,r.y,r.x+r.width,r.y+r.height);}
}
struct WidgetCanvas::State {
    std::shared_ptr<Factories> factories;
    Com<IWICBitmap> bitmap;
    Com<ID2D1RenderTarget> target;
    Com<ID2D1DeviceContext> context;
    Com<ID2D1SolidColorBrush> brush;
    Com<ID2D1LinearGradientBrush> gradient;
    std::tuple<std::uint32_t,float,std::uint32_t,float> gradientStops{};
    // Reuse the two ambient tints and white highlight as they move and fade.
    struct Glow {
        Com<ID2D1RadialGradientBrush> brush;
        std::uint32_t rgb=0;
        float center=0,edge=0;
    } glows[3];
    unsigned nextGlow=0;
    bool textShadow = true;
    Com<ID2D1StrokeStyle> dashedStroke;
    Com<IDWriteRenderingParams> serifRendering;
    using Key=std::tuple<float,WidgetTextWeight,WidgetTextAlign,bool,bool,bool>;
    using MetricKey=std::tuple<std::wstring,float,WidgetTextWeight,WidgetTextAlign,bool>;
    std::map<Key,std::unique_ptr<Com<IDWriteTextFormat>>> formats;
    static constexpr std::size_t MetricCacheCap=192;
    struct MetricEntry {
        MetricKey key;
        float width=0;
    };
    std::list<MetricEntry> metricLru;
    std::map<MetricKey,std::list<MetricEntry>::iterator> metricIndex;
    using WrappedKey=std::tuple<std::wstring,float,float,float,WidgetTextWeight,WidgetTextAlign>;
    struct WrappedLayout {
        WrappedKey key;
        Com<IDWriteTextLayout> layout;
        float height=0;
    };
    static constexpr std::size_t WrappedLayoutCacheCap=64;
    std::list<WrappedLayout> wrappedLru;
    std::map<WrappedKey,std::list<WrappedLayout>::iterator> wrappedIndex;
    struct SingleLineKey {
        std::wstring text;
        float width=0,height=0,size=0;
        WidgetTextWeight weight=WidgetTextWeight::Normal;
        WidgetTextAlign align=WidgetTextAlign::Left;
        bool chinese=false, symbol=false;
        bool operator==(const SingleLineKey& o)const{
            return weight==o.weight&&align==o.align&&chinese==o.chinese&&symbol==o.symbol&&
                width==o.width&&height==o.height&&size==o.size&&text==o.text;
        }
    };
    struct SingleLineKeyHash {
        std::size_t operator()(const SingleLineKey& k)const noexcept{
            const auto mix=[](std::size_t h,std::size_t v)noexcept{
                return h^(v+0x9e3779b97f4a7c15ull+(h<<6)+(h>>2));
            };
            const auto hashFloat=[](float v)noexcept{
                std::uint32_t bits=0;
                const float norm=(v==0.f)?0.f:v;
                std::memcpy(&bits,&norm,sizeof(bits));
                return std::hash<std::uint32_t>{}(bits);
            };
            std::size_t h=std::hash<std::wstring>{}(k.text);
            h=mix(h,hashFloat(k.width));
            h=mix(h,hashFloat(k.height));
            h=mix(h,hashFloat(k.size));
            h=mix(h,static_cast<std::size_t>(k.weight));
            h=mix(h,static_cast<std::size_t>(k.align));
            h=mix(h,k.chinese?1u:0u);
            h=mix(h,k.symbol?1u:0u);
            return h;
        }
    };
    struct SingleLineEntry {
        SingleLineKey key;
        Com<IDWriteTextLayout> layout;
        bool needsClip=true;
    };
    static constexpr std::size_t SingleLineCacheCap=128;
    std::list<SingleLineEntry> singleLineLru;
    std::unordered_map<SingleLineKey,std::list<SingleLineEntry>::iterator,SingleLineKeyHash> singleLineIndex;
    struct ResourceVariant {
        unsigned width=0,height=0;
        std::unique_ptr<Com<ID2D1Bitmap>> bitmap;
    };
    struct ResourceImage {
        unsigned width=0,height=0;
        std::vector<ResourceVariant> variants;
    };
    std::map<unsigned,ResourceImage> images;
    static constexpr unsigned PreparedImageTtlFrames=4;
    struct Image {
        std::shared_ptr<const WidgetBitmap> pixels;
        std::unique_ptr<Com<ID2D1Bitmap>> bitmap;
        bool used = false;
        std::weak_ptr<const WidgetBitmap> weakPixels{};
        unsigned ttl = PreparedImageTtlFrames;
    };
    std::unordered_map<const WidgetBitmap*,Image> preparedImages;
    std::vector<Image> frameImages;
    unsigned width=0,height=0,dpi=0;
    unsigned clearX=0,clearY=0,clearWidth=0,clearHeight=0;
    bool drawing=false;
    float scale=1,offsetX=0,offsetY=0;
    unsigned clips=0;
    std::uint64_t generation=0;
    ~State(){if(drawing){while(clips){target->PopAxisAlignedClip();--clips;}target->EndDraw();}}
    void Color(std::uint32_t rgb,float alpha){brush->SetColor(D2D1::ColorF(rgb,std::clamp(alpha,0.f,1.f)));}
    IDWriteTextFormat* Format(float size,WidgetTextWeight weight,WidgetTextAlign align,std::wstring_view text,bool serif=false,bool symbol=false){
        const bool chinese=ui_font::IsChinese(text);
        const Key key{size,weight,align,chinese,serif,symbol};
        auto found=formats.find(key);
        if(found==formats.end()){
            if(formats.size()>=48)formats.clear();
            auto format=std::make_unique<Com<IDWriteTextFormat>>();
            // Lining figures keep every day/count digit on the same baseline.
            const auto face=symbol?L"Segoe MDL2 Assets":serif?(chinese?L"SimSun":L"Times New Roman"):ui_font::Family(text);
            if(FAILED(factories->write->CreateTextFormat(face,nullptr,static_cast<DWRITE_FONT_WEIGHT>(weight),
                DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"zh-CN",format->Put())))return nullptr;
            (*format)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            (*format)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            (*format)->SetTextAlignment(align==WidgetTextAlign::Center?DWRITE_TEXT_ALIGNMENT_CENTER:align==WidgetTextAlign::Right?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING);
            found=formats.emplace(key,std::move(format)).first;
        }
        return found->second->value;
    }
    const WrappedLayout* Wrapped(const std::wstring& text,float wrapWidth,float maxHeight,float size,
                                 WidgetTextWeight weight,WidgetTextAlign align){
        const WrappedKey key{text,wrapWidth,maxHeight,size,weight,align};
        if(const auto found=wrappedIndex.find(key);found!=wrappedIndex.end()){
            if(found->second!=wrappedLru.begin())
                wrappedLru.splice(wrappedLru.begin(),wrappedLru,found->second);
            return &(*found->second);
        }
        const auto format=Format(size,weight,align,text);if(!format)return nullptr;
        Com<IDWriteTextLayout> layout;DWRITE_TEXT_METRICS textMetrics{};
        if(FAILED(factories->write->CreateTextLayout(text.data(),static_cast<UINT32>(text.size()),format,
                wrapWidth,maxHeight>0?maxHeight:100000.f,layout.Put()))||
           FAILED(layout->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK))||
           FAILED(layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR)))return nullptr;
        if(maxHeight>0){
            Com<IDWriteInlineObject> ellipsis;
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
            if(FAILED(factories->write->CreateEllipsisTrimmingSign(format,ellipsis.Put()))||
               FAILED(layout->SetTrimming(&trimming,ellipsis.value)))return nullptr;
        }
        if(FAILED(layout->GetMetrics(&textMetrics)))return nullptr;
        if(wrappedLru.size()>=WrappedLayoutCacheCap){
            wrappedIndex.erase(wrappedLru.back().key);
            wrappedLru.pop_back();
        }
        wrappedLru.emplace_front();
        auto& entry=wrappedLru.front();
        entry.key=key;
        entry.layout.value=layout.value;
        layout.value=nullptr;
        entry.height=textMetrics.height;
        wrappedIndex.emplace(entry.key,wrappedLru.begin());
        return &entry;
    }
    const SingleLineEntry* SingleLine(const std::wstring& text,float maxWidth,float maxHeight,float size,
                                      WidgetTextWeight weight,WidgetTextAlign align,bool symbol=false){
        const bool chinese=ui_font::IsChinese(text);
        SingleLineKey key{text,maxWidth==0.f?0.f:maxWidth,maxHeight==0.f?0.f:maxHeight,
                          size==0.f?0.f:size,weight,align,chinese,symbol};
        if(const auto found=singleLineIndex.find(key);found!=singleLineIndex.end()){
            if(found->second!=singleLineLru.begin())
                singleLineLru.splice(singleLineLru.begin(),singleLineLru,found->second);
            return &(*found->second);
        }
        const auto format=Format(size,weight,align,text,false,symbol);if(!format)return nullptr;
        Com<IDWriteTextLayout> layout;
        if(FAILED(factories->write->CreateTextLayout(text.data(),static_cast<UINT32>(text.size()),
                format,maxWidth,maxHeight,layout.Put())))return nullptr;
        bool needsClip=true;
        DWRITE_TEXT_METRICS tm{};
        DWRITE_OVERHANG_METRICS ov{};
        if(SUCCEEDED(layout->GetMetrics(&tm))&&SUCCEEDED(layout->GetOverhangMetrics(&ov))){
            needsClip=ov.left>0.f||ov.top>0.f||ov.right>0.f||ov.bottom>0.f||
                      tm.widthIncludingTrailingWhitespace>maxWidth||tm.height>maxHeight;
        }
        if(singleLineLru.size()>=SingleLineCacheCap){
            singleLineIndex.erase(singleLineLru.back().key);
            singleLineLru.pop_back();
        }
        singleLineLru.emplace_front();
        auto& entry=singleLineLru.front();
        entry.key=std::move(key);
        entry.layout.value=layout.value;
        layout.value=nullptr;
        entry.needsClip=needsClip;
        singleLineIndex.emplace(entry.key,singleLineLru.begin());
        return &entry;
    }
    bool EndFrame(){
        if(!drawing)return false;
        while(clips){target->PopAxisAlignedClip();--clips;}
        drawing=false;
        if(FAILED(target->EndDraw())){
            images.clear();preparedImages.clear();frameImages.clear();
            context.Reset();target.Reset();brush.Reset();
            clearX=0;clearY=0;clearWidth=width;clearHeight=height;
            return false;
        }
        for(auto it=preparedImages.begin();it!=preparedImages.end();){
            if(it->second.used){
                it->second.ttl=PreparedImageTtlFrames;
                ++it;
            }else if(it->second.weakPixels.expired()||it->second.ttl<=1){
                it=preparedImages.erase(it);
            }else{
                --it->second.ttl;
                ++it;
            }
        }
        frameImages.erase(std::remove_if(frameImages.begin(),frameImages.end(),
            [](const auto& image){return !image.used;}),frameImages.end());
        return true;
    }
};
WidgetCanvas::WidgetCanvas():state_(std::make_unique<State>()){}
WidgetCanvas::~WidgetCanvas()=default;
bool WidgetCanvas::Begin(float width,float height,unsigned dpi){
    auto& s=*state_;
    if(s.drawing||!dpi||dpi>768||!std::isfinite(width)||!std::isfinite(height)||width<=0||height<=0)return false;
    const double pixelWidth=std::round(static_cast<double>(width)*dpi/96),pixelHeight=std::round(static_cast<double>(height)*dpi/96);
    if(pixelWidth<1||pixelHeight<1||pixelWidth>8192||pixelHeight>8192||pixelWidth*pixelHeight>16777216)return false;
    if(!s.factories){s.factories=AcquireFactories();if(!s.factories)return false;}
    const auto w=static_cast<unsigned>(pixelWidth),h=static_cast<unsigned>(pixelHeight);
    if(!s.target.value||s.width!=w||s.height!=h||s.dpi!=dpi){
        s.gradient.Reset();
        for(auto& glow:s.glows)glow.brush.Reset();
        s.images.clear();s.preparedImages.clear();s.frameImages.clear();s.brush.Reset();s.context.Reset();s.target.Reset();s.bitmap.Reset();
        auto properties=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),static_cast<float>(dpi),static_cast<float>(dpi));
        if(FAILED(s.factories->imaging->CreateBitmap(w,h,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,s.bitmap.Put()))||
           FAILED(s.factories->draw->CreateWicBitmapRenderTarget(s.bitmap.value,properties,s.target.Put()))||
           FAILED(s.target->CreateSolidColorBrush(D2D1::ColorF(1,1,1,1),s.brush.Put()))){
            s.brush.Reset();s.context.Reset();s.target.Reset();s.bitmap.Reset();return false;
        }
        if(FAILED(s.target->QueryInterface(__uuidof(ID2D1DeviceContext),reinterpret_cast<void**>(s.context.Put()))))
            s.context.Reset();
        s.width=w;s.height=h;s.dpi=dpi;s.clearX=0;s.clearY=0;s.clearWidth=w;s.clearHeight=h;++s.generation;
    }
    s.scale=1;s.offsetX=s.offsetY=0;
    s.target->BeginDraw();s.target->SetTransform(D2D1::Matrix3x2F::Identity());
    if(s.clearX>0||s.clearY>0||s.clearWidth<s.width||s.clearHeight<s.height){
        if(s.clearWidth>0&&s.clearHeight>0){
            const float invScale=96.f/static_cast<float>(s.dpi);
            const float maxDipW=std::ceil(static_cast<float>(s.width)*invScale)+1.f;
            const float maxDipH=std::ceil(static_cast<float>(s.height)*invScale)+1.f;
            const float dipL=std::clamp(std::floor(static_cast<float>(s.clearX)*invScale),0.f,maxDipW);
            const float dipT=std::clamp(std::floor(static_cast<float>(s.clearY)*invScale),0.f,maxDipH);
            const float dipR=std::clamp(std::ceil(static_cast<float>(s.clearX+s.clearWidth)*invScale)+1.f,dipL,maxDipW);
            const float dipB=std::clamp(std::ceil(static_cast<float>(s.clearY+s.clearHeight)*invScale)+1.f,dipT,maxDipH);
            s.target->PushAxisAlignedClip(D2D1::RectF(dipL,dipT,dipR,dipB),D2D1_ANTIALIAS_MODE_ALIASED);
            s.target->Clear(D2D1::ColorF(0,0,0,0));
            s.target->PopAxisAlignedClip();
        }
    }else{
        s.target->Clear(D2D1::ColorF(0,0,0,0));
    }
    s.clearX=0;s.clearY=0;s.clearWidth=s.width;s.clearHeight=s.height;
    for(auto& [ptr,image]:s.preparedImages){(void)ptr;image.used=false;}
    for(auto& image:s.frameImages)image.used=false;
    s.textShadow=true;
    s.target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);s.drawing=true;
    return true;
}
bool WidgetCanvas::Finish(WidgetBitmap& out){
    auto& s=*state_;
    if(!s.EndFrame())return false;
    out.width = s.width;
    out.height = s.height;
    // CopyPixels overwrites the entire frame. Keep the existing storage on same-size draws.
    out.pixels.resize(static_cast<std::size_t>(s.width) * s.height);
    if (SUCCEEDED(s.bitmap->CopyPixels(nullptr, s.width * 4, static_cast<UINT>(out.pixels.size() * 4),
                                      reinterpret_cast<BYTE*>(out.pixels.data())))) return true;
    std::fill(out.pixels.begin(), out.pixels.end(), 0);
    return false;
}
bool WidgetCanvas::FinishTo(void* pixels,unsigned width,unsigned height){
    auto& s=*state_;
    if(!s.EndFrame())return false;
    if(!pixels||width!=s.width||height!=s.height)return false;
    const auto bytes=static_cast<std::size_t>(s.width)*s.height*4;
    if(SUCCEEDED(s.bitmap->CopyPixels(nullptr,s.width*4,static_cast<UINT>(bytes),static_cast<BYTE*>(pixels))))return true;
    std::memset(pixels,0,bytes);
    return false;
}
bool WidgetCanvas::FinishInto(void* dstBgra,unsigned dstStrideBytes,unsigned liveWidth,unsigned liveHeight,bool clearOutside){
    auto& s=*state_;
    if(!s.EndFrame())return false;
    if(!dstBgra||!liveWidth||!liveHeight)return false;
    const unsigned copyW=(std::min)(liveWidth,s.width);
    const unsigned copyH=(std::min)(liveHeight,s.height);
    if(!copyW||!copyH)return false;
    const std::size_t rowBytes=static_cast<std::size_t>(copyW)*4u;
    if(dstStrideBytes<rowBytes)return false;
    const std::uint64_t totalBytes=static_cast<std::uint64_t>(dstStrideBytes)*copyH;
    if(totalBytes>static_cast<std::uint64_t>(UINT_MAX))return false;
    const WICRect region{0,0,static_cast<INT>(copyW),static_cast<INT>(copyH)};
    auto* dst=static_cast<BYTE*>(dstBgra);
    if(SUCCEEDED(s.bitmap->CopyPixels(&region,dstStrideBytes,static_cast<UINT>(totalBytes),dst))){
        // Next Begin() only needs to clear the live rect (+4 px AA/shadow slack).
        s.clearX=0;
        s.clearY=0;
        s.clearWidth=(std::min)(s.width,copyW+4u);
        s.clearHeight=(std::min)(s.height,copyH+4u);
        if(clearOutside){
            if(dstStrideBytes>rowBytes){
                const std::size_t tail=static_cast<std::size_t>(dstStrideBytes)-rowBytes;
                for(unsigned row=0;row<copyH;++row)
                    std::memset(dst+static_cast<std::size_t>(row)*dstStrideBytes+rowBytes,0,tail);
            }
            for(unsigned row=copyH;row<liveHeight;++row)
                std::memset(dst+static_cast<std::size_t>(row)*dstStrideBytes,0,dstStrideBytes);
        }
        return true;
    }
    const unsigned clearRows=clearOutside?liveHeight:copyH;
    for(unsigned row=0;row<clearRows;++row)
        std::memset(dst+static_cast<std::size_t>(row)*dstStrideBytes,0,clearOutside?dstStrideBytes:rowBytes);
    return false;
}
bool WidgetCanvas::FinishRectInto(void* dstBgra,unsigned dstStrideBytes,
                                  WidgetPixelRect copyRect,WidgetPixelRect nextClearRect){
    auto& s=*state_;
    if(!s.EndFrame())return false;
    if(!dstBgra)return false;
    const auto clampRect=[&](WidgetPixelRect r,unsigned pad){
        if(r.width==0||r.height==0)return WidgetPixelRect{};
        const std::uint64_t rx=r.x;
        const std::uint64_t ry=r.y;
        const std::uint64_t rRight=rx+r.width;
        const std::uint64_t rBottom=ry+r.height;
        const std::uint64_t sw=s.width;
        const std::uint64_t sh=s.height;
        const std::uint64_t l=rx>pad?rx-pad:0;
        const std::uint64_t t=ry>pad?ry-pad:0;
        const std::uint64_t ri=(std::min)(sw,rRight+pad);
        const std::uint64_t bo=(std::min)(sh,rBottom+pad);
        if(l>=ri||t>=bo)return WidgetPixelRect{};
        return WidgetPixelRect{static_cast<unsigned>(l),static_cast<unsigned>(t),
                               static_cast<unsigned>(ri-l),static_cast<unsigned>(bo-t)};
    };
    const WidgetPixelRect copy=clampRect(copyRect,0u);
    const WidgetPixelRect nextClear=clampRect(nextClearRect,4u);
    if(copy.width>0&&copy.height>0){
        const std::uint64_t minStride=(static_cast<std::uint64_t>(copy.x)+copy.width)*4u;
        if(dstStrideBytes<minStride)return false;
        const std::uint64_t cbBufferSize=static_cast<std::uint64_t>(dstStrideBytes)*(copy.height-1u)+
                                         static_cast<std::uint64_t>(copy.width)*4u;
        if(cbBufferSize>static_cast<std::uint64_t>(UINT_MAX))return false;
        const WICRect region{static_cast<INT>(copy.x),static_cast<INT>(copy.y),
                             static_cast<INT>(copy.width),static_cast<INT>(copy.height)};
        auto* dst=static_cast<BYTE*>(dstBgra)+static_cast<std::size_t>(copy.y)*dstStrideBytes+
                  static_cast<std::size_t>(copy.x)*4u;
        if(FAILED(s.bitmap->CopyPixels(&region,dstStrideBytes,static_cast<UINT>(cbBufferSize),dst))){
            const std::size_t rowBytes=static_cast<std::size_t>(copy.width)*4u;
            for(unsigned row=0;row<copy.height;++row)
                std::memset(dst+static_cast<std::size_t>(row)*dstStrideBytes,0,rowBytes);
            s.clearX=0;s.clearY=0;s.clearWidth=s.width;s.clearHeight=s.height;
            return false;
        }
    }
    s.clearX=nextClear.x;s.clearY=nextClear.y;s.clearWidth=nextClear.width;s.clearHeight=nextClear.height;
    return true;
}
unsigned WidgetCanvas::SurfaceWidth() const{return state_->width;}
unsigned WidgetCanvas::SurfaceHeight() const{return state_->height;}
void WidgetCanvas::Symbol(wchar_t glyph, WidgetRect r, float size, std::uint32_t rgb, float alpha) {
    auto& s = *state_;
    if (!s.drawing || !glyph || !(size > 0 && r.width > 0 && r.height > 0)) return;
    const auto* entry = s.SingleLine(std::wstring(1, glyph), r.width, r.height, size,
                                     WidgetTextWeight::Normal, WidgetTextAlign::Center, true);
    if (!entry) return;
    s.Color(rgb, alpha);
    s.target->DrawTextLayout(D2D1::Point2F(r.x, r.y), entry->layout.value, s.brush.value, D2D1_DRAW_TEXT_OPTIONS_NONE);
}
void WidgetCanvas::SetTextShadow(bool enabled){state_->textShadow=enabled;}
void WidgetCanvas::Text(const std::wstring& text,WidgetRect r,float size,std::uint32_t rgb,float alpha,bool semibold,WidgetTextAlign align){
    Text(text,r,size,rgb,alpha,semibold?WidgetTextWeight::Semibold:WidgetTextWeight::Normal,align);
}
void WidgetCanvas::Text(const std::wstring& text,WidgetRect r,float size,std::uint32_t rgb,float alpha,WidgetTextWeight weight,WidgetTextAlign align){
    auto& s=*state_;
    if(!s.drawing||text.empty()||!std::isfinite(r.x)||!std::isfinite(r.y)||
       !std::isfinite(r.width)||!std::isfinite(r.height)||r.width<=0||r.height<=0||
       !std::isfinite(size)||size<=0)return;
    const auto* entry=s.SingleLine(text,r.width,r.height,size,weight,align);
    if(!entry)return;
    // Reuse one cached IDWriteTextLayout for both drop-shadow and foreground passes.
    const auto draw=[&](WidgetRect box, std::uint32_t color, float opacity){
        if(entry->needsClip)s.target->PushAxisAlignedClip(Rect(box),D2D1_ANTIALIAS_MODE_ALIASED);
        s.Color(color,opacity);
        s.target->DrawTextLayout(D2D1::Point2F(box.x,box.y),entry->layout.value,s.brush.value,D2D1_DRAW_TEXT_OPTIONS_NONE);
        if(entry->needsClip)s.target->PopAxisAlignedClip();
    };
    if(s.textShadow){auto shadow=r;shadow.y+=1.f;draw(shadow,0,.12f*alpha);}
    draw(r,rgb,alpha);
}
void WidgetCanvas::SerifText(const std::wstring& text,WidgetRect r,float size,std::uint32_t rgb,float alpha,WidgetTextWeight weight,WidgetTextAlign align){
    auto& s=*state_;if(!s.drawing||text.empty()||r.width<=0||r.height<=0||!std::isfinite(size)||size<=0)return;
    const auto format=s.Format(size,weight,align,text,true);if(!format)return;
    // Default small-size serif rendering can change glyph coverage when an
    // integer-pixel move is represented as fractional DIPs (e.g. 144 DPI).
    // Keep the print face on one natural symmetric rasterization path, and
    // restore the caller's parameters so ordinary UI fonts remain unchanged.
    if(!s.serifRendering.value){
        Com<IDWriteRenderingParams> defaults;
        if(SUCCEEDED(s.factories->write->CreateRenderingParams(defaults.Put())))
            s.factories->write->CreateCustomRenderingParams(defaults->GetGamma(),defaults->GetEnhancedContrast(),0,
                DWRITE_PIXEL_GEOMETRY_FLAT,DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,s.serifRendering.Put());
    }
    Com<IDWriteRenderingParams> previous;
    s.target->GetTextRenderingParams(previous.Put());
    if(s.serifRendering.value)s.target->SetTextRenderingParams(s.serifRendering.value);
    s.Color(rgb,alpha);
    s.target->DrawText(text.data(),static_cast<UINT32>(text.size()),format,Rect(r),s.brush.value,D2D1_DRAW_TEXT_OPTIONS_CLIP);
    s.target->SetTextRenderingParams(previous.value);
}
void WidgetCanvas::FoldText(const std::wstring& text,WidgetRect bounds,float size,float hingeY,float verticalScale,
                           std::uint32_t rgb,float alpha,WidgetTextWeight weight,WidgetTextAlign align){
    auto& s=*state_;
    if(!s.drawing||!std::isfinite(hingeY)||!std::isfinite(verticalScale)||verticalScale<=.01f)return;
    D2D1_MATRIX_3X2_F previous;s.target->GetTransform(&previous);
    s.target->SetTransform(D2D1::Matrix3x2F::Scale(1,std::min(1.f,verticalScale),D2D1::Point2F(0,hingeY))*previous);
    Text(text,bounds,size,rgb,alpha,weight,align);
    s.target->SetTransform(previous);
}
float WidgetCanvas::MeasureText(const std::wstring& text,float size,bool semibold){
    return MeasureText(text,size,semibold?WidgetTextWeight::Semibold:WidgetTextWeight::Normal);
}
float WidgetCanvas::MeasureText(const std::wstring& text,float size,WidgetTextWeight weight){
    auto& s=*state_;if(!s.drawing||text.empty()||!std::isfinite(size)||size<=0)return 0;
    const auto key=State::MetricKey{text,size,weight,WidgetTextAlign::Left,ui_font::IsChinese(text)};
    if(const auto found=s.metricIndex.find(key);found!=s.metricIndex.end()){
        if(found->second!=s.metricLru.begin())
            s.metricLru.splice(s.metricLru.begin(),s.metricLru,found->second);
        return found->second->width;
    }
    const auto format=s.Format(size,weight,WidgetTextAlign::Left,text);if(!format)return 0;
    Com<IDWriteTextLayout> layout;DWRITE_TEXT_METRICS metrics{};
    if(FAILED(s.factories->write->CreateTextLayout(text.data(),static_cast<UINT32>(text.size()),format,100000,10000,layout.Put()))||
       FAILED(layout->GetMetrics(&metrics)))return 0;
    const auto value=metrics.widthIncludingTrailingWhitespace;
    if(s.metricLru.size()>=State::MetricCacheCap){
        s.metricIndex.erase(s.metricLru.back().key);
        s.metricLru.pop_back();
    }
    s.metricLru.emplace_front(State::MetricEntry{key,value});
    s.metricIndex.emplace(s.metricLru.front().key,s.metricLru.begin());
    return value;
}
float WidgetCanvas::MeasureWrappedText(const std::wstring& text,float width,float size,WidgetTextWeight weight,WidgetTextAlign align){
    auto& s=*state_;
    if(!s.drawing||text.empty()||!std::isfinite(width)||width<=0||!std::isfinite(size)||size<=0)return 0;
    const auto layout=s.Wrapped(text,width,0,size,weight,align);
    return layout?layout->height:0;
}
void WidgetCanvas::WrappedText(const std::wstring& text,WidgetRect r,float size,std::uint32_t rgb,float alpha,
                               WidgetTextWeight weight,WidgetTextAlign align,bool trim){
    auto& s=*state_;
    if(!s.drawing||text.empty()||!std::isfinite(r.x)||!std::isfinite(r.y)||
       !std::isfinite(r.width)||r.width<=0||!std::isfinite(r.height)||r.height<=0||
       !std::isfinite(size)||size<=0||!std::isfinite(alpha)||alpha<=0)return;
    const auto layout=s.Wrapped(text,r.width,trim?r.height:0,size,weight,align);if(!layout)return;
    s.target->PushAxisAlignedClip(Rect(r),D2D1_ANTIALIAS_MODE_ALIASED);
    s.Color(0,.12f*alpha);
    s.target->DrawTextLayout(D2D1::Point2F(r.x,r.y+1),layout->layout.value,s.brush.value,D2D1_DRAW_TEXT_OPTIONS_CLIP);
    s.Color(rgb,alpha);
    s.target->DrawTextLayout(D2D1::Point2F(r.x,r.y),layout->layout.value,s.brush.value,D2D1_DRAW_TEXT_OPTIONS_CLIP);
    s.target->PopAxisAlignedClip();
}
void WidgetCanvas::ScrollText(const std::wstring& text,WidgetRect viewport,float size,float offset,std::uint32_t rgb,float alpha){
    auto& s=*state_;if(!s.drawing||viewport.width<=0||viewport.height<=0||!std::isfinite(offset))return;
    const float width=std::max(viewport.width,MeasureText(text,size));
    offset=std::clamp(offset,0.f,std::max(0.f,width-viewport.width));
    s.target->PushAxisAlignedClip(Rect(viewport),D2D1_ANTIALIAS_MODE_ALIASED);
    Text(text,{viewport.x-offset,viewport.y,width,viewport.height},size,rgb,alpha);
    s.target->PopAxisAlignedClip();
}
bool WidgetCanvas::PushClip(WidgetRect bounds){
    auto& s=*state_;
    if(!s.drawing||!std::isfinite(bounds.x)||!std::isfinite(bounds.y)||
       !std::isfinite(bounds.width)||!std::isfinite(bounds.height)||bounds.width<0||bounds.height<0)return false;
    s.target->PushAxisAlignedClip(Rect(bounds),D2D1_ANTIALIAS_MODE_ALIASED);++s.clips;return true;
}
void WidgetCanvas::Offset(float dx,float dy){
    auto& s=*state_;if(!s.drawing||!std::isfinite(dx)||!std::isfinite(dy))return;
    s.offsetX=dx;s.offsetY=dy;
    s.target->SetTransform(D2D1::Matrix3x2F(s.scale,0,0,s.scale,dx*s.scale,dy*s.scale));
}
void WidgetCanvas::Scale(float value){
    auto& s=*state_;if(!s.drawing||!std::isfinite(value)||value<=0)return;
    s.scale=value;
    s.target->SetTransform(D2D1::Matrix3x2F(value,0,0,value,s.offsetX*value,s.offsetY*value));
}
void WidgetCanvas::PopClip(){
    auto& s=*state_;if(!s.drawing||!s.clips)return;
    s.target->PopAxisAlignedClip();--s.clips;
}
void WidgetCanvas::Rounded(WidgetRect r,float radius,std::uint32_t rgb,float alpha){
    auto& s=*state_;if(!s.drawing||r.width<=0||r.height<=0)return;
    s.Color(rgb,alpha);s.target->FillRoundedRectangle(D2D1::RoundedRect(Rect(r),radius,radius),s.brush.value);
}
void WidgetCanvas::VerticalGradient(WidgetRect r, float radius, std::uint32_t top, float topAlpha,
                                    std::uint32_t bottom, float bottomAlpha){
    auto& s=*state_;
    if(!s.drawing||r.width<=0||r.height<=0)return;
    const auto start=D2D1::Point2F(r.x,r.y), end=D2D1::Point2F(r.x,r.y+r.height);
    const auto key=std::make_tuple(top,topAlpha,bottom,bottomAlpha);
    if(!s.gradient.value||key!=s.gradientStops){
        const D2D1_GRADIENT_STOP colors[]{{0.f,D2D1::ColorF(top,topAlpha)},{1.f,D2D1::ColorF(bottom,bottomAlpha)}};
        Com<ID2D1GradientStopCollection> stops;
        if(FAILED(s.target->CreateGradientStopCollection(colors,2,stops.Put()))||
           FAILED(s.target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(start,end),stops.value,s.gradient.Put()))){
            Rounded(r,radius,top,topAlpha);return;
        }
        s.gradientStops=key;
    }else{
        s.gradient->SetStartPoint(start);
        s.gradient->SetEndPoint(end);
    }
    s.target->FillRoundedRectangle(D2D1::RoundedRect(Rect(r),radius,radius),s.gradient.value);
}
void WidgetCanvas::RadialGlow(float cx,float cy,float rx,float ry,std::uint32_t rgb,
                              float centerAlpha,float edgeAlpha){
    auto& s=*state_;
    if(!s.drawing||!std::isfinite(cx)||!std::isfinite(cy)||!std::isfinite(rx)||!std::isfinite(ry)||
       rx<=0||ry<=0||!std::isfinite(centerAlpha)||!std::isfinite(edgeAlpha))return;
    centerAlpha=std::clamp(centerAlpha,0.f,1.f);
    edgeAlpha=std::clamp(edgeAlpha,0.f,1.f);
    const float opacity=std::max(centerAlpha,edgeAlpha);
    if(opacity==0)return;
    const float center=centerAlpha/opacity,edge=edgeAlpha/opacity;
    const auto origin=D2D1::Point2F(cx,cy);
    auto* glow=std::find_if(std::begin(s.glows),std::end(s.glows),[&](const State::Glow& entry){
        return entry.brush.value&&entry.rgb==rgb&&entry.center==center&&entry.edge==edge;
    });
    if(glow==std::end(s.glows)){
        glow=&s.glows[s.nextGlow++%std::size(s.glows)];
        // Sample a Gaussian, tapering to the requested opacity at the edge.
        const auto color=[&](float weight){return D2D1::ColorF(rgb,edge+(center-edge)*weight);};
        const D2D1_GRADIENT_STOP colors[]{
            {0,color(1)},{.125f,color(.94f)},{.25f,color(.78f)},{.375f,color(.57f)},
            {.5f,color(.37f)},{.625f,color(.21f)},{.75f,color(.105f)},{.875f,color(.045f)},{1,color(0)}};
        Com<ID2D1GradientStopCollection> stops;
        if(FAILED(s.target->CreateGradientStopCollection(colors,static_cast<UINT32>(std::size(colors)),stops.Put()))||
           FAILED(s.target->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(
               origin,D2D1::Point2F(),rx,ry),stops.value,glow->brush.Put())))return;
        glow->rgb=rgb;glow->center=center;glow->edge=edge;
    }
    auto& brush=glow->brush;
    brush->SetCenter(origin);
    brush->SetRadiusX(rx);
    brush->SetRadiusY(ry);
    brush->SetOpacity(opacity);
    s.target->FillEllipse(D2D1::Ellipse(origin,rx,ry),brush.value);
}
void WidgetCanvas::StrokeRounded(WidgetRect r,float radius,std::uint32_t rgb,float alpha,float thickness){
    auto& s=*state_;if(!s.drawing||r.width<=0||r.height<=0||thickness<=0)return;
    s.Color(rgb,alpha);
    s.target->DrawRoundedRectangle(D2D1::RoundedRect(Rect(r),radius,radius),s.brush.value,thickness);
}
void WidgetCanvas::DashedRounded(WidgetRect r,float radius,std::uint32_t rgb,float alpha,float thickness){
    auto& s=*state_;if(!s.drawing||r.width<=0||r.height<=0||thickness<=0)return;
    if(!s.dashedStroke.value){
        const float dashes[]{4,3};
        const auto style=D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,D2D1_LINE_JOIN_ROUND,10,D2D1_DASH_STYLE_CUSTOM,0);
        if(FAILED(s.factories->draw->CreateStrokeStyle(style,dashes,2,s.dashedStroke.Put())))return;
    }
    s.Color(rgb,alpha);
    s.target->DrawRoundedRectangle(D2D1::RoundedRect(Rect(r),radius,radius),s.brush.value,thickness,s.dashedStroke.value);
}
void WidgetCanvas::Ellipse(WidgetRect r,std::uint32_t rgb,float alpha){
    auto& s=*state_;if(!s.drawing||r.width<=0||r.height<=0)return;
    s.Color(rgb,alpha);
    s.target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.x+r.width/2,r.y+r.height/2),r.width/2,r.height/2),s.brush.value);
}
void WidgetCanvas::AnnularSector(float centerX,float centerY,float innerRadius,float outerRadius,
                                float startDegrees,float sweepDegrees,std::uint32_t rgb,float alpha){
    auto& s=*state_;
    if(!s.drawing||!std::isfinite(centerX)||!std::isfinite(centerY)||
       !std::isfinite(innerRadius)||!std::isfinite(outerRadius)||
       !std::isfinite(startDegrees)||!std::isfinite(sweepDegrees)||!std::isfinite(alpha)||
       innerRadius<0||outerRadius<=innerRadius||sweepDegrees<=0||sweepDegrees>360)return;
    Com<ID2D1PathGeometry> geometry;Com<ID2D1GeometrySink> sink;
    if(FAILED(s.factories->draw->CreatePathGeometry(geometry.Put()))||FAILED(geometry->Open(sink.Put())))return;
    startDegrees=std::remainder(startDegrees,360.f);
    const auto point=[&](float radius,float degrees){
        const float angle=degrees*3.14159265358979323846f/180;
        return D2D1::Point2F(centerX+std::sin(angle)*radius,centerY-std::cos(angle)*radius);
    };
    const int arcs=static_cast<int>(std::ceil(sweepDegrees/180));
    const float step=sweepDegrees/arcs;
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    sink->BeginFigure(point(outerRadius,startDegrees),D2D1_FIGURE_BEGIN_FILLED);
    for(int i=1;i<=arcs;++i)sink->AddArc(D2D1::ArcSegment(point(outerRadius,startDegrees+i*step),
        D2D1::SizeF(outerRadius,outerRadius),0,D2D1_SWEEP_DIRECTION_CLOCKWISE,D2D1_ARC_SIZE_SMALL));
    if(innerRadius>0){
        sink->AddLine(point(innerRadius,startDegrees+sweepDegrees));
        for(int i=arcs-1;i>=0;--i)sink->AddArc(D2D1::ArcSegment(point(innerRadius,startDegrees+i*step),
            D2D1::SizeF(innerRadius,innerRadius),0,D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,D2D1_ARC_SIZE_SMALL));
    }else sink->AddLine(D2D1::Point2F(centerX,centerY));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if(FAILED(sink->Close()))return;
    s.Color(rgb,alpha);s.target->FillGeometry(geometry.value,s.brush.value);
}
void WidgetCanvas::Polygon(const std::vector<float>& points,std::uint32_t rgb,float alpha,float round){
    auto& s=*state_;
    if(!s.drawing||points.size()<6||points.size()%2||!std::isfinite(alpha)||!std::isfinite(round)||round<0)return;
    for(const float value:points)if(!std::isfinite(value))return;
    Com<ID2D1PathGeometry> geometry;Com<ID2D1GeometrySink> sink;
    if(FAILED(s.factories->draw->CreatePathGeometry(geometry.Put()))||FAILED(geometry->Open(sink.Put())))return;
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    sink->BeginFigure(D2D1::Point2F(points[0],points[1]),D2D1_FIGURE_BEGIN_FILLED);
    for(std::size_t i=2;i<points.size();i+=2)sink->AddLine(D2D1::Point2F(points[i],points[i+1]));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if(FAILED(sink->Close()))return;
    s.Color(rgb,alpha);
    if(round<=0){s.target->FillGeometry(geometry.value,s.brush.value);return;}
    // Fill and outline in one layer so the overlap is not drawn twice.
    Com<ID2D1StrokeStyle> stroke;
    if(FAILED(s.factories->draw->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,D2D1_LINE_JOIN_ROUND),nullptr,0,stroke.Put()))){s.target->FillGeometry(geometry.value,s.brush.value);return;}
    Com<ID2D1PathGeometry> outline;Com<ID2D1GeometrySink> widened;
    if(SUCCEEDED(s.factories->draw->CreatePathGeometry(outline.Put()))&&SUCCEEDED(outline->Open(widened.Put()))&&
       SUCCEEDED(geometry->Widen(round,stroke.value,nullptr,D2D1_DEFAULT_FLATTENING_TOLERANCE,widened.value))&&
       SUCCEEDED(widened->Close())){
        Com<ID2D1PathGeometry> merged;Com<ID2D1GeometrySink> union_;
        if(SUCCEEDED(s.factories->draw->CreatePathGeometry(merged.Put()))&&SUCCEEDED(merged->Open(union_.Put()))&&
           SUCCEEDED(geometry->CombineWithGeometry(outline.value,D2D1_COMBINE_MODE_UNION,nullptr,union_.value))&&
           SUCCEEDED(union_->Close())){s.target->FillGeometry(merged.value,s.brush.value);return;}
    }
    s.target->FillGeometry(geometry.value,s.brush.value);
}
void WidgetCanvas::Line(float x,float y,float endX,float endY,std::uint32_t rgb,float alpha,float thickness){
    auto& s=*state_;if(!s.drawing)return;
    s.Color(rgb,alpha);s.target->DrawLine(D2D1::Point2F(x,y),D2D1::Point2F(endX,endY),s.brush.value,thickness);
}
std::uint64_t WidgetCanvas::SurfaceGeneration() const{return state_->generation;}
std::size_t WidgetCanvas::CachedImages() const{return state_->images.size();}
std::size_t WidgetCanvas::CachedImageVariants() const{
    std::size_t count=0;for(const auto& entry:state_->images)count+=entry.second.variants.size();return count;
}
std::size_t WidgetCanvas::CachedBitmaps() const{
    std::size_t active=0;
    for(const auto& [ptr,image]:state_->preparedImages){
        (void)ptr;
        if(image.used)++active;
    }
    return active;
}
bool WidgetCanvas::ImageBitmap(std::shared_ptr<const WidgetBitmap> pixels,WidgetRect bounds,float opacity,float radius,bool highQuality){
    auto& s=*state_;
    if(!s.drawing||!pixels||!pixels->width||!pixels->height||pixels->width>256||pixels->height>256||
       pixels->pixels.size()!=static_cast<std::size_t>(pixels->width)*pixels->height||
       !std::isfinite(bounds.width)||!std::isfinite(bounds.height)||bounds.width<=0||bounds.height<=0||!std::isfinite(opacity))return false;
    const WidgetBitmap* key=pixels.get();
    auto found=s.preparedImages.find(key);
    if(found!=s.preparedImages.end()&&found->second.weakPixels.lock().get()!=key){
        s.preparedImages.erase(found);
        found=s.preparedImages.end();
    }
    // The cache budget limits retention, not how many visible icons one
    // frame can draw. Keep overflow bitmaps only for their draw call.
    constexpr std::size_t capacity=128;
    std::unique_ptr<Com<ID2D1Bitmap>> transient;
    if(found==s.preparedImages.end()){
        if(s.preparedImages.size()>=capacity){
            auto victim=s.preparedImages.end();
            for(auto it=s.preparedImages.begin();it!=s.preparedImages.end();++it){
                if(!it->second.used&&(victim==s.preparedImages.end()||it->second.ttl<victim->second.ttl))
                    victim=it;
            }
            if(victim!=s.preparedImages.end())s.preparedImages.erase(victim);
        }
        auto image=std::make_unique<Com<ID2D1Bitmap>>();
        const auto props=D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        if(FAILED(s.target->CreateBitmap(D2D1::SizeU(pixels->width,pixels->height),pixels->pixels.data(),
            pixels->width*4,props,image->Put())))return false;
        if(s.preparedImages.size()<capacity){
            State::Image entry;
            entry.weakPixels=pixels;
            entry.bitmap=std::move(image);
            found=s.preparedImages.emplace(key,std::move(entry)).first;
        }else transient=std::move(image);
    }
    if(!transient){
        found->second.used=true;
        found->second.ttl=State::PreparedImageTtlFrames;
    }
    auto* bitmap=transient?transient->value:found->second.bitmap->value;
    const auto size=bitmap->GetSize();
    const float scale=std::min(bounds.width/size.width,bounds.height/size.height);
    const float width=size.width*scale,height=size.height*scale;
    bounds.x+=(bounds.width-width)/2;bounds.y+=(bounds.height-height)/2;
    bounds.width=width;bounds.height=height;
    const auto alpha=std::clamp(opacity,0.f,1.f);const auto destination=Rect(bounds);
    if(radius>0){
        Com<ID2D1BitmapBrush> imageBrush;
        const auto brushProperties=D2D1::BrushProperties(alpha,
            D2D1::Matrix3x2F::Scale(scale,scale)*D2D1::Matrix3x2F::Translation(bounds.x,bounds.y));
        if(SUCCEEDED(s.target->CreateBitmapBrush(bitmap,D2D1::BitmapBrushProperties(),brushProperties,imageBrush.Put()))){
            radius=std::min(radius,std::min(width,height)/2);
            s.target->FillRoundedRectangle(D2D1::RoundedRect(destination,radius,radius),imageBrush.value);
            return true;
        }
    }
    // Icons are cached a little larger than drawn; high-quality cubic keeps
    // them sharp when settled, while interactive animation and 1:1 draws use
    // linear filtering to stay well within a high-refresh frame budget.
    const float physicalW=width*static_cast<float>(s.dpi)/96.f;
    const float physicalH=height*static_cast<float>(s.dpi)/96.f;
    const bool exactPixelSize=std::abs(physicalW-size.width)<.75f&&std::abs(physicalH-size.height)<.75f;
    if(highQuality&&!exactPixelSize&&s.context.value)
        s.context->DrawBitmap(bitmap,&destination,alpha,D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,nullptr,nullptr);
    else s.target->DrawBitmap(bitmap,destination,alpha,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    return true;
}
bool WidgetCanvas::ImageFrame(std::shared_ptr<const WidgetBitmap> pixels,WidgetRect bounds,float opacity,bool highQuality){
    auto& s=*state_;
    if(!s.drawing||!pixels||!pixels->width||!pixels->height||pixels->width>8192||pixels->height>8192||
       static_cast<std::uint64_t>(pixels->width)*pixels->height>16777216||
       pixels->pixels.size()!=static_cast<std::size_t>(pixels->width)*pixels->height||
       !std::isfinite(bounds.x)||!std::isfinite(bounds.y)||!std::isfinite(bounds.width)||!std::isfinite(bounds.height)||
       bounds.width<=0||bounds.height<=0||!std::isfinite(opacity))return false;
    auto found=std::find_if(s.frameImages.begin(),s.frameImages.end(),[&](const auto& image){return image.pixels==pixels;});
    if(found==s.frameImages.end()){
        if(s.frameImages.size()>=3){
            const auto unused=std::find_if(s.frameImages.begin(),s.frameImages.end(),[](const auto& image){return !image.used;});
            if(unused==s.frameImages.end())return false;
            s.frameImages.erase(unused);
        }
        auto image=std::make_unique<Com<ID2D1Bitmap>>();
        const auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        if(FAILED(s.target->CreateBitmap(D2D1::SizeU(pixels->width,pixels->height),pixels->pixels.data(),pixels->width*4,props,image->Put())))return false;
        s.frameImages.push_back({std::move(pixels),std::move(image),true});found=std::prev(s.frameImages.end());
    }
    found->used=true;
    if(highQuality&&s.context.value){
        s.context->DrawBitmap(found->bitmap->value,Rect(bounds),std::clamp(opacity,0.f,1.f),
            D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,nullptr,nullptr);
        return true;
    }
    s.target->DrawBitmap(found->bitmap->value,Rect(bounds),std::clamp(opacity,0.f,1.f),D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    return true;
}
bool WidgetCanvas::ImageResource(unsigned id,WidgetRect bounds){
    auto& s=*state_;
    if(!s.drawing||!id||id>65535||!std::isfinite(bounds.x)||!std::isfinite(bounds.y)||
        !std::isfinite(bounds.width)||!std::isfinite(bounds.height)||bounds.width<=0||bounds.height<=0||
        !std::isfinite(bounds.x+bounds.width)||!std::isfinite(bounds.y+bounds.height))return false;
    auto found=s.images.find(id);
    if(found==s.images.end()&&s.images.size()>=16)return false;
    UINT sourceWidth=found==s.images.end()?0:found->second.width;
    UINT sourceHeight=found==s.images.end()?0:found->second.height;
    UINT rasterWidth=0,rasterHeight=0;
    WidgetRect destination;
    const auto fit=[&]{
        const float sourceW=static_cast<float>(sourceWidth),sourceH=static_cast<float>(sourceHeight);
        const float scale=std::min(bounds.width/sourceW,bounds.height/sourceH);
        const float width=sourceW*scale,height=sourceH*scale;
        destination={bounds.x+(bounds.width-width)/2,bounds.y+(bounds.height-height)/2,width,height};
        // Filtering works on physical pixels. Fractional DIP bounds need the
        // next whole pixel; D2D only performs the final subpixel placement.
        rasterWidth=static_cast<UINT>(std::clamp(std::ceil(static_cast<double>(width)*s.dpi/96),1.0,static_cast<double>(sourceWidth)));
        rasterHeight=static_cast<UINT>(std::clamp(std::ceil(static_cast<double>(height)*s.dpi/96),1.0,static_cast<double>(sourceHeight)));
    };
    ID2D1Bitmap* image=nullptr;
    if(found!=s.images.end()){
        fit();
        for(const auto& variant:found->second.variants)
            if(variant.width==rasterWidth&&variant.height==rasterHeight){image=variant.bitmap->value;break;}
    }
    if(!image){
        const auto module=GetModuleHandleW(nullptr);
        const auto resource=FindResourceW(module,MAKEINTRESOURCEW(id),RT_RCDATA);
        const DWORD bytes=resource?SizeofResource(module,resource):0;
        const auto data=resource?LoadResource(module,resource):nullptr;
        auto* buffer=data?static_cast<BYTE*>(LockResource(data)):nullptr;
        if(!buffer||!bytes||bytes>1024*1024)return false;
        Com<IWICStream> stream;Com<IWICBitmapDecoder> decoder;
        Com<IWICBitmapFrameDecode> frame;Com<IWICFormatConverter> converter;Com<IWICBitmapScaler> scaler;
        if(FAILED(s.factories->imaging->CreateStream(stream.Put()))||
            FAILED(stream->InitializeFromMemory(buffer,bytes))||
            FAILED(s.factories->imaging->CreateDecoderFromStream(stream.value,nullptr,WICDecodeMetadataCacheOnLoad,decoder.Put()))||
            FAILED(decoder->GetFrame(0,frame.Put()))||FAILED(frame->GetSize(&sourceWidth,&sourceHeight))||
            !sourceWidth||!sourceHeight||sourceWidth>1024||sourceHeight>1024||
            FAILED(s.factories->imaging->CreateFormatConverter(converter.Put()))||
            FAILED(converter->Initialize(frame.value,GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return false;
        fit();
        IWICBitmapSource* pixels=converter.value;
        if(rasterWidth<sourceWidth||rasterHeight<sourceHeight){
            // Fant integrates source-pixel coverage while shrinking. Convert
            // to premultiplied alpha first so transparent RGB cannot fringe.
            if(FAILED(s.factories->imaging->CreateBitmapScaler(scaler.Put()))||
                FAILED(scaler->Initialize(pixels,rasterWidth,rasterHeight,WICBitmapInterpolationModeFant)))return false;
            pixels=scaler.value;
        }
        auto bitmap=std::make_unique<Com<ID2D1Bitmap>>();
        const auto properties=D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        if(FAILED(s.target->CreateBitmapFromWicBitmap(pixels,&properties,bitmap->Put())))return false;
        if(found==s.images.end())found=s.images.emplace(id,State::ResourceImage{sourceWidth,sourceHeight,{}}).first;
        auto& variants=found->second.variants;
        if(variants.size()==2)variants.erase(variants.begin());
        image=bitmap->value;
        variants.push_back({rasterWidth,rasterHeight,std::move(bitmap)});
    }
    s.target->DrawBitmap(image,Rect(destination),1,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    return true;
}
}
