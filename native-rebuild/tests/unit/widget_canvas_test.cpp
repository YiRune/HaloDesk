#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
using namespace lume::platform::windows;
void Expect(bool value,const char* message){if(!value){std::cerr<<message<<'\n';std::exit(1);}}
int main(){
    Expect(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"COM startup");
    {
        WidgetCanvas canvas;WidgetBitmap bitmap;
        Expect(canvas.SurfaceGeneration()==0,"construction creates no surface");
        Expect(canvas.Begin(340,216,96),"transparent foreground begins at original performance size");
        canvas.Rounded({20,60,100,4},2,0x58b3ff);
        Expect(canvas.Finish(bitmap)&&bitmap.width==340&&bitmap.height==216,"DIP dimensions at 96 dpi");
        Expect(bitmap.pixels[0]==0,"canvas does not draw an opaque material");
        Expect((bitmap.pixels[62*340+50]>>24)==255,"foreground meter is visible");
        const auto generation=canvas.SurfaceGeneration();
        for(int i=0;i<10;++i){
            Expect(canvas.Begin(340,216,96),"repeat drawing");
            canvas.Text(L"CPU 25%",{20,20,200,24},21);
            Expect(canvas.Finish(bitmap),"finish cached drawing");
        }
        Expect(canvas.SurfaceGeneration()==generation,"one-second samples reuse the surface");
        Expect(bitmap.pixels[62*340+50]==0,"new sample clears previous foreground");
        Expect(canvas.Begin(340,216,96),"scaled workspace drawing begins");
        canvas.Scale(.5f);canvas.Offset(20,10);
        canvas.PushClip({0,0,30,20});canvas.Rounded({0,0,80,80},0,0x58b3ff);canvas.PopClip();
        Expect(canvas.Finish(bitmap),"scaled and translated workspace finishes");
        Expect(bitmap.pixels[8*340+15]!=0&&bitmap.pixels[8*340+5]==0&&bitmap.pixels[8*340+30]==0,
               "scale applies equally to content, logical offset and clip geometry");
        Expect(canvas.Begin(340,216,96),"radial light drawing begins");
        canvas.Scale(.5f);canvas.Offset(20,10);
        Expect(canvas.PushClip({20,0,64,60}),"light clip accepted");
        canvas.RadialGlow(41,31,40,20,0x38bdf8,.8f);
        canvas.PopClip();
        canvas.RadialGlow(141,31,20,20,0x38bdf8,.4f);
        Expect(canvas.Finish(bitmap),"radial lights finish");
        const auto opacity=[&](unsigned x,unsigned y){return bitmap.pixels[y*bitmap.width+x]>>24;};
        Expect(opacity(30,20)>190&&opacity(30,20)>opacity(40,20)&&opacity(40,20)>0&&
               opacity(19,20)==0&&opacity(30,31)==0&&opacity(80,20)>95&&opacity(80,20)<110,
               "elliptical falloff respects transform, clip and reused brush opacity");
        Expect(canvas.Begin(340,216,96),"ordinary drawing follows a scaled workspace");
        canvas.Rounded({20,10,10,10},0,0xffffff);Expect(canvas.Finish(bitmap),"ordinary drawing finishes");
        Expect(bitmap.pixels[15*340+25]==0xffffffff&&bitmap.pixels[7*340+12]==0&&canvas.SurfaceGeneration()==generation,
               "begin resets workspace transform without reallocating the retained surface");
        Expect(canvas.Begin(160,80,96),"scroll drawing begins");
        const float measured=canvas.MeasureText(L"祭祀、出行、嫁娶、冠笄、安床",12);
        Expect(measured>60&&measured<400,"measure full ordered activity text");
        canvas.ScrollText(L"祭祀、出行、嫁娶、冠笄、安床",{60,20,60,24},12,40);
        Expect(canvas.Finish(bitmap),"clipped text finishes");
        unsigned ink=0;
        for(unsigned y=0;y<80;++y)for(unsigned x=0;x<160;++x){
            if(x<60||x>=120||y<20||y>=44)Expect(bitmap.pixels[y*160+x]==0,"scrolled text cannot paint outside viewport");
            else if(bitmap.pixels[y*160+x])++ink;
        }
        Expect(ink>0,"scroll viewport contains visible original text");
        Expect(canvas.Begin(340,216,144)&&canvas.Finish(bitmap),"DPI resize");
        Expect(bitmap.width==510&&bitmap.height==324,"DPI uses physical pixels");
        Expect(canvas.SurfaceGeneration()==generation+2,"scroll canvas and DPI each replace the surface once");
        Expect(!canvas.Begin(-1,216,96)&&!canvas.Begin(340,216,0),"invalid dimensions rejected");
        Expect(!canvas.Begin(1000000,1000000,96),"unbounded allocation rejected");
        const auto icon=std::make_shared<const WidgetBitmap>(WidgetBitmap{2,2,
            {0xffff0000,0xffff0000,0xffff0000,0xffff0000}});
        Expect(canvas.Begin(160,80,96),"prepared image begins");
        Expect(canvas.ImageBitmap(icon,{20,10,48,48})&&canvas.ImageBitmap(icon,{80,10,48,48}),
            "prepared image reused at two positions");
        Expect(canvas.CachedBitmaps()==1,"identity cache does not duplicate immutable image");
        Expect(canvas.Finish(bitmap)&&bitmap.pixels[20*160+30]==0xffff0000,
            "prepared BGRA image painted with correct color and alpha");
        Expect(canvas.Begin(160,80,96)&&canvas.Finish(bitmap)&&canvas.CachedBitmaps()==0,
            "unused prepared images released after a frame");
        std::vector<std::shared_ptr<const WidgetBitmap>> dense;
        Expect(canvas.Begin(160,80,96),"dense icon grid begins");
        for(unsigned i=0;i<144;++i){
            dense.push_back(std::make_shared<const WidgetBitmap>(WidgetBitmap{1,1,{0xff117733}}));
            Expect(canvas.ImageBitmap(dense.back(),{float(i%16)*8,float(i/16)*8,8,8}),
                "visible icons past the bitmap cache limit still draw");
        }
        Expect(canvas.CachedBitmaps()<=128&&canvas.Finish(bitmap)&&
               bitmap.pixels[4*160+4]==0xff117733&&bitmap.pixels[68*160+124]==0xff117733,
               "both ends of the dense grid paint without growing the bitmap cache");
        const auto frame=std::make_shared<const WidgetBitmap>(WidgetBitmap{400,300,
            std::vector<std::uint32_t>(400*300,0xffff0000)});
        Expect(canvas.Begin(160,80,96),"retained UI frame begins");
        Expect(!canvas.ImageBitmap(frame,{0,0,160,80}),"icon size bound remains enforced");
        Expect(canvas.ImageFrame(frame,{0,0,160,80},.5f),"full UI frame draws above the icon size bound");
        Expect(canvas.Finish(bitmap)&&((bitmap.pixels[0]>>24)&255)>=126&&((bitmap.pixels[0]>>24)&255)<=129,
               "UI frame opacity is applied to premultiplied pixels");
        Expect(canvas.Begin(160,80,96)&&canvas.ImageFrame(frame,{0,0,160,80})&&canvas.Finish(bitmap)&&
               bitmap.pixels[0]==0xffff0000,"retained UI frame stretches to destination without aspect-fit margins");
        Expect(canvas.Begin(160,80,96),"nested viewport drawing begins");
        const auto clipGeneration=canvas.SurfaceGeneration();
        Expect(canvas.PushClip({20,10,60,40}),"outer viewport accepted");
        canvas.Rounded({0,0,160,80},0,0xff0000);
        Expect(canvas.PushClip({30,20,10,10}),"nested viewport accepted");
        canvas.Rounded({0,0,160,80},0,0x00ff00);
        canvas.PopClip();
        canvas.Rounded({70,40,40,20},0,0x0000ff);
        Expect(canvas.Finish(bitmap),"finish balances remaining clip");
        Expect(bitmap.pixels[15*160+25]==0xffff0000&&bitmap.pixels[25*160+35]==0xff00ff00&&
               bitmap.pixels[45*160+75]==0xff0000ff&&bitmap.pixels[45*160+95]==0,
               "nested clip intersects pixels and pop restores outer viewport");
        Expect(canvas.Begin(160,80,96),"next frame after clip");
        canvas.Rounded({0,0,160,80},0,0xffffff);
        Expect(canvas.Finish(bitmap)&&bitmap.pixels[0]==0xffffffff&&canvas.SurfaceGeneration()==clipGeneration,
               "clip does not leak into next frame or allocate a second surface");
    }
    {
        WidgetCanvas canvas;WidgetBitmap singleLine,wrapped,bitmap;
        const std::wstring original=L"CPU 25% · 提醒";
        Expect(canvas.Begin(240,220,96),"baseline text before wrapped layouts");
        const float originalWidth=canvas.MeasureText(original,14.5f,WidgetTextWeight::Semibold);
        canvas.Text(original,{20,10,190,28},14.5f,0xffffff,1,WidgetTextWeight::Semibold);
        Expect(canvas.Finish(singleLine),"single-line baseline finishes");

        const std::wstring chinese=L"北京未来几小时可能降温，请适当添衣，出门前留意最新天气变化。";
        Expect(canvas.Begin(240,220,96),"wrapped Chinese text begins");
        const float chineseWide=canvas.MeasureWrappedText(chinese,200,14.5f);
        const float chineseNarrow=canvas.MeasureWrappedText(chinese,90,14.5f);
        Expect(chineseWide>0&&chineseNarrow>chineseWide+14,
               "narrow Chinese content has a full measured multiline height");
        canvas.WrappedText(chinese,{20,16,90,68},14.5f);
        Expect(canvas.Finish(wrapped),"wrapped Chinese content finishes");
        unsigned chineseInk=0;
        for(unsigned y=0;y<220;++y)for(unsigned x=0;x<240;++x){
            const auto pixel=wrapped.pixels[y*240+x];
            if(x<20||x>=110||y<16||y>=84)Expect(pixel==0,"wrapped text stays inside its clipped viewport");
            else if(pixel)++chineseInk;
        }
        Expect(chineseInk>0,"clipped Chinese viewport contains visible text");

        Expect(canvas.Begin(240,220,96),"explicit line breaks begin");
        const float oneLine=canvas.MeasureWrappedText(L"第一行",160,14.5f);
        const float twoLines=canvas.MeasureWrappedText(L"第一行\n第二行",160,14.5f);
        Expect(twoLines>oneLine+10,"explicit newline contributes a second complete measured line");
        canvas.WrappedText(L"第一行\n第二行",{20,20,160,80},14.5f);
        Expect(canvas.Finish(bitmap),"explicit line breaks finish");
        unsigned firstLineInk=0,secondLineInk=0;
        for(unsigned y=20;y<100;++y)for(unsigned x=20;x<180;++x){
            if(!bitmap.pixels[y*240+x])continue;
            if(static_cast<float>(y)<20+oneLine)++firstLineInk;else ++secondLineInk;
        }
        Expect(firstLineInk>0&&secondLineInk>0,"both lines paint from the top of the text block");

        Expect(canvas.Begin(240,220,96),"unbroken English text begins");
        const std::wstring unbroken(100,L'W');
        const float englishWide=canvas.MeasureWrappedText(unbroken,200,14.5f);
        const float englishNarrow=canvas.MeasureWrappedText(unbroken,60,14.5f);
        Expect(englishNarrow>englishWide+14&&englishNarrow>oneLine*3,
               "a long word without spaces wraps instead of overflowing horizontally");
        canvas.WrappedText(unbroken,{30,15,60,120},14.5f);
        Expect(canvas.Finish(bitmap),"unbroken English text finishes");
        unsigned lowerInk=0;
        for(unsigned y=0;y<220;++y)for(unsigned x=0;x<240;++x){
            const auto pixel=bitmap.pixels[y*240+x];
            if(x<30||x>=90||y<15||y>=135)Expect(pixel==0,"emergency word wrapping preserves the viewport bounds");
            else if(pixel&&static_cast<float>(y)>=15+oneLine)++lowerInk;
        }
        Expect(lowerInk>0,"unbroken text remains visible on later wrapped lines");

        for(unsigned index=0;index<72;++index){
            Expect(canvas.Begin(240,220,96),"independent wrapped cache entry begins");
            const auto text=std::to_wstring(index)+L"\n"+chinese;
            Expect(canvas.MeasureWrappedText(text,130,14.5f)>oneLine,"each distinct block has a complete measured height");
            canvas.WrappedText(text,{20,16,130,100},14.5f);
            Expect(canvas.Finish(bitmap),"distinct wrapped cache entry finishes");
        }
        Expect(canvas.Begin(240,220,96),"wrapped layout rebuilds after bounded LRU turnover");
        Expect(std::abs(canvas.MeasureWrappedText(chinese,90,14.5f)-chineseNarrow)<.001f,
               "cache turnover preserves the complete Chinese text metrics");
        canvas.WrappedText(chinese,{20,16,90,68},14.5f);
        Expect(canvas.Finish(bitmap)&&bitmap.pixels==wrapped.pixels,
               "cache turnover reproduces the same clipped wrapped pixels");

        for(unsigned index=0;index<220;++index){
            Expect(canvas.Begin(240,60,96),"metric and single-line LRU turnover begins");
            const auto label=L"Item "+std::to_wstring(index);
            Expect(canvas.MeasureText(label,12.f)>10.f,"metric LRU returns valid width");
            canvas.Text(label,{8,8,200,24},12.f);
            Expect(canvas.Finish(bitmap),"single-line LRU draw finishes");
        }
        Expect(canvas.Begin(240,220,96),"single-line text after wrapped and LRU turnover");
        Expect(std::abs(canvas.MeasureText(original,14.5f,WidgetTextWeight::Semibold)-originalWidth)<.001f,
               "wrapped layout alignment and LRU turnover cannot mutate single-line metrics");
        canvas.Text(original,{20,10,190,28},14.5f,0xffffff,1,WidgetTextWeight::Semibold);
        Expect(canvas.Finish(bitmap)&&bitmap.pixels==singleLine.pixels,
               "wrapped text, LRU turnover and clipping leave existing single-line pixels unchanged");
    }
    {
        WidgetCanvas canvas;WidgetBitmap frame;
        Expect(canvas.Begin(200,160,96),"folded text starts on a retained canvas");
        canvas.Scale(.5f);canvas.Offset(20,10);canvas.PushClip({20,20,160,60});
        canvas.FoldText(L"12",{20,20,160,120},80,80,.45f,0xffffff,1,WidgetTextWeight::Bold);
        canvas.PopClip();canvas.Rounded({0,0,6,6},0,0x00aaff);
        canvas.Scale(1);canvas.Offset(0,0);canvas.Rounded({185,145,5,5},0,0xffffff);
        Expect(canvas.Finish(frame),"folded text finishes");
        Expect(frame.pixels[6*200+11]==0xff00aaff&&frame.pixels[147*200+187]==0xffffffff,
               "fold restores both the workspace transform and later ordinary drawing");
        unsigned ink=0;
        for(unsigned y=0;y<160;++y)for(unsigned x=0;x<200;++x){
            const bool glyph=x>=20&&x<100&&y>=15&&y<45;
            const bool marker=(x>=10&&x<13&&y>=5&&y<8)||(x>=185&&x<190&&y>=145&&y<150);
            if(glyph&&frame.pixels[y*200+x])++ink;
            else if(!glyph&&!marker)Expect(frame.pixels[y*200+x]==0,"folded glyphs respect the caller's clip");
        }
        Expect(ink>0,"folded text remains visible within its transformed viewport");
    }
    {
        WidgetCanvas canvas;WidgetBitmap reference,translated;
        for(const unsigned dpi:{96u,144u,192u}){
            Expect(canvas.Begin(100,30,dpi),"serif translation reference begins");
            canvas.SerifText(L"嫁娶",{20,4,40,20},11.5f,0x287f65,1,WidgetTextWeight::Bold);
            Expect(canvas.Finish(reference),"serif translation reference finishes");
            Expect(canvas.Begin(100,30,dpi),"serif translated frame begins");
            canvas.Offset(96.f/static_cast<float>(dpi),0);
            canvas.SerifText(L"嫁娶",{20,4,40,20},11.5f,0x287f65,1,WidgetTextWeight::Bold);
            Expect(canvas.Finish(translated),"serif translated frame finishes");
            unsigned ink=0;
            for(unsigned y=0;y<reference.height;++y)for(unsigned x=1;x<reference.width;++x){
                const auto a=reference.pixels[y*reference.width+x-1],b=translated.pixels[y*translated.width+x];
                if(a)++ink;
                for(const unsigned shift:{0u,8u,16u,24u})
                    Expect(std::abs(static_cast<int>((a>>shift)&255)-static_cast<int>((b>>shift)&255))<=3,
                           "integer-pixel translation preserves small serif glyph coverage at each DPI");
            }
            Expect(ink>0,"serif translation fixture contains actual printed glyphs");
        }
        Expect(canvas.Begin(180,40,144),"ordinary font reference begins");
        canvas.Text(L"Ordinary 中文 UI",{8,8,160,24},12,0xffffff);
        Expect(canvas.Finish(reference),"ordinary font reference finishes");
        Expect(canvas.Begin(180,40,144),"mixed font frame begins");
        canvas.SerifText(L"宜",{8,8,20,24},12,0xffffff,0);
        canvas.Text(L"Ordinary 中文 UI",{8,8,160,24},12,0xffffff);
        Expect(canvas.Finish(translated)&&translated.pixels==reference.pixels,
               "serif rendering parameters do not leak into ordinary UI text");
    }
    {
        WidgetCanvas canvas;WidgetBitmap frame;
        for(const unsigned dpi:{96u,120u,144u,192u})for(const float size:{38.f,54.f,82.f}){
            unsigned highest=1000,lowest=0,firstBaseline=1000,lastBaseline=0;
            for(wchar_t digit=L'0';digit<=L'9';++digit){
                Expect(canvas.Begin(120,120,dpi),"lining digit frame begins");
                canvas.SerifText(std::wstring(1,digit),{0,0,120,120},size,0xffffff,1,WidgetTextWeight::Bold);
                Expect(canvas.Finish(frame),"lining digit frame finishes");
                unsigned top=frame.height,bottom=0;
                for(unsigned y=0;y<frame.height;++y)for(unsigned x=0;x<frame.width;++x){
                    if((frame.pixels[y*frame.width+x]>>24)<128)continue;
                    top=std::min(top,y);bottom=std::max(bottom,y);
                }
                Expect(top<bottom,"every digit has visible ink");
                highest=std::min(highest,top);lowest=std::max(lowest,top);
                firstBaseline=std::min(firstBaseline,bottom);lastBaseline=std::max(lastBaseline,bottom);
            }
            const unsigned tolerance=(dpi+95)/96;
            Expect(lowest-highest<=tolerance&&lastBaseline-firstBaseline<=tolerance,
                   "all ten serif digits share cap height and baseline across widget sizes and DPI");
        }
    }
    {
        // FinishRectInto: partial copy, sentinel preservation, last-row tight bound,
        // next-Begin dirty-rect clearing at 96/144 DPI, and empty/OOB clamping.
        constexpr std::uint32_t sentinel=0xdeadbeefu;
        for(const unsigned dpi:{96u,144u}){
            WidgetCanvas canvas;
            const float dipW=200.f,dipH=120.f;
            Expect(canvas.Begin(dipW,dipH,dpi),"FinishRectInto frame 1 begins");
            const unsigned sw=canvas.SurfaceWidth(),sh=canvas.SurfaceHeight();
            const unsigned stride=sw*4u;
            const float scale=static_cast<float>(dpi)/96.f;
            const WidgetRect rect1{40.f,30.f,32.f,24.f};
            canvas.Rounded(rect1,0.f,0x33aa55);
            const WidgetPixelRect copy1{
                static_cast<unsigned>(std::floor(rect1.x*scale)),
                static_cast<unsigned>(std::floor(rect1.y*scale)),
                static_cast<unsigned>(std::ceil(rect1.width*scale)),
                static_cast<unsigned>(std::ceil(rect1.height*scale))
            };
            std::vector<std::uint32_t> dst(static_cast<std::size_t>(sw)*sh,sentinel);
            Expect(canvas.FinishRectInto(dst.data(),stride,copy1,copy1),"FinishRectInto partial copy succeeds");
            for(unsigned y=0;y<sh;++y)for(unsigned x=0;x<sw;++x){
                const bool inside=x>=copy1.x&&x<copy1.x+copy1.width&&y>=copy1.y&&y<copy1.y+copy1.height;
                if(!inside)Expect(dst[static_cast<std::size_t>(y)*sw+x]==sentinel,
                                  "FinishRectInto does not overwrite sentinel bytes outside copyRect");
            }
            const unsigned midX1=copy1.x+copy1.width/2,midY1=copy1.y+copy1.height/2;
            Expect(dst[static_cast<std::size_t>(midY1)*sw+midX1]==0xff33aa55u,
                   "FinishRectInto copies exact drawn pixels inside copyRect");

            // Frame 2: draw at a different location and copy the union; old location must clear to 0.
            Expect(canvas.Begin(dipW,dipH,dpi),"FinishRectInto frame 2 begins");
            const WidgetRect rect2{120.f,60.f,28.f,20.f};
            canvas.Rounded(rect2,0.f,0xff8800);
            const WidgetPixelRect copy2{
                static_cast<unsigned>(std::floor(rect2.x*scale)),
                static_cast<unsigned>(std::floor(rect2.y*scale)),
                static_cast<unsigned>(std::ceil(rect2.width*scale)),
                static_cast<unsigned>(std::ceil(rect2.height*scale))
            };
            const unsigned uL=std::min(copy1.x,copy2.x),uT=std::min(copy1.y,copy2.y);
            const unsigned uR=std::max(copy1.x+copy1.width,copy2.x+copy2.width);
            const unsigned uB=std::max(copy1.y+copy1.height,copy2.y+copy2.height);
            const WidgetPixelRect uni{uL,uT,uR-uL,uB-uT};
            std::fill(dst.begin(),dst.end(),sentinel);
            Expect(canvas.FinishRectInto(dst.data(),stride,uni,copy2),"FinishRectInto frame 2 union copy succeeds");
            Expect(dst[static_cast<std::size_t>(midY1)*sw+midX1]==0u,
                   "next Begin clears previous nextClearRect with zero ghost pixels");
            const unsigned midX2=copy2.x+copy2.width/2,midY2=copy2.y+copy2.height/2;
            Expect(dst[static_cast<std::size_t>(midY2)*sw+midX2]==0xffff8800u,
                   "new shape pixels are copied cleanly after partial clear");

            // Last-row tight boundary check: buffer ends exactly at (copyH-1)*stride + copyW*4.
            Expect(canvas.Begin(dipW,dipH,dpi),"FinishRectInto tight last-row frame begins");
            canvas.Rounded({dipW-16.f,dipH-16.f,16.f,16.f},0.f,0x00ccff);
            const WidgetPixelRect tail{sw-16u,sh-16u,16u,16u};
            const std::size_t tailOffset=static_cast<std::size_t>(tail.y)*stride+static_cast<std::size_t>(tail.x)*4u;
            const std::size_t tailTightBytes=static_cast<std::size_t>(stride)*(tail.height-1u)+static_cast<std::size_t>(tail.width)*4u;
            std::vector<std::uint8_t> tightBuf(tailOffset+tailTightBytes+4u,0xaa);
            Expect(canvas.FinishRectInto(tightBuf.data(),stride,tail,tail),"FinishRectInto tight last-row succeeds");
            std::uint32_t guard=0;
            std::memcpy(&guard,tightBuf.data()+tailOffset+tailTightBytes,sizeof(guard));
            Expect(guard==0xaaaaaaaau,"FinishRectInto does not write past exact last-row byte boundary");

            // Empty and out-of-bounds rects clamp safely.
            Expect(canvas.Begin(dipW,dipH,dpi),"FinishRectInto empty/OOB frame begins");
            canvas.Rounded({10.f,10.f,10.f,10.f},0.f,0xffffff);
            std::fill(dst.begin(),dst.end(),sentinel);
            Expect(canvas.FinishRectInto(dst.data(),stride,{0,0,0,0},{0,0,0,0}),
                   "FinishRectInto empty copy/clear returns true safely");
            Expect(dst[0]==sentinel,"FinishRectInto empty copy leaves destination untouched");

            Expect(canvas.Begin(dipW,dipH,dpi),"FinishRectInto OOB frame begins");
            canvas.Rounded({10.f,10.f,10.f,10.f},0.f,0xffffff);
            Expect(canvas.FinishRectInto(dst.data(),stride,{sw+50u,sh+50u,40u,40u},{sw-8u,sh-8u,64u,64u}),
                   "FinishRectInto out-of-bounds copy/clear clamps safely");
            Expect(dst[0]==sentinel,"FinishRectInto out-of-bounds copy leaves destination untouched");
            Expect(canvas.Begin(dipW,dipH,dpi),"FinishRectInto null-dst frame begins");
            Expect(!canvas.FinishRectInto(nullptr,stride,copy1,copy1),
                   "FinishRectInto rejects null destination");
        }
    }
    CoUninitialize();
    std::cout<<"widget canvas cache and transparent foreground passed\n";
}
