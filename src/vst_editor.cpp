#include "vst_editor.hpp"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include <objidl.h>
#include <propidl.h>
#include <gdiplus.h>
#include <commdlg.h>
#include <dlgs.h>
#include <cstring>
#include <windowsx.h>
namespace te {
namespace {
using namespace Steinberg;
using namespace Steinberg::Vst;
std::wstring className(HWND window) {
    wchar_t w[256]{};GetClassNameW(window,w,DWORD(std::size(w)));return w;
}
std::string title(HWND w) {
    wchar_t text[260]{};GetWindowTextW(w,text,DWORD(std::size(text)));return utf8(text);
}
RECT bounds(HWND w) {RECT r{};GetWindowRect(w,&r);return r;}
bool processWindow(HWND w) {
    DWORD pid=0;GetWindowThreadProcessId(w,&pid);return pid==GetCurrentProcessId();
}
HWND childAt(HWND window,POINT screen) {
    if(!window||!processWindow(window))return nullptr;
    for(int nesting=0;nesting<12;++nesting) {
        POINT pt=screen;ScreenToClient(window,&pt);
        auto child=ChildWindowFromPointEx(window,pt,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT);
        if(!child||child==window||!processWindow(child))break;
        window=child;
    }
    return window;
}
void post(HWND w,UINT m,WPARAM a=0,LPARAM b=0) {
    require(w&&processWindow(w)&&PostMessageW(w,m,a,b),"Cannot send input to this plug-in window");
}
constexpr DWORD CaptureFill=0x0019ac73;
struct CaptureSurface {
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bitmap=nullptr;
    HGDIOBJ previous=nullptr;
    DWORD* pixels=nullptr;
    int width,height;
    CaptureSurface(int w,int h):width(w),height(h) {
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=w;info.bmiHeader.biHeight=-h;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
        void* data=nullptr;
        bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&data,nullptr,0);
        pixels=static_cast<DWORD*>(data);
        if(dc&&bitmap)previous=SelectObject(dc,bitmap);
    }
    ~CaptureSurface() {
        if(previous&&previous!=HGDI_ERROR)SelectObject(dc,previous);
        if(bitmap)DeleteObject(bitmap);
        if(dc)DeleteDC(dc);
    }
    bool valid()const{return dc&&pixels&&previous&&previous!=HGDI_ERROR;}
    void clear(){GdiFlush();std::fill_n(pixels,size_t(width)*height,CaptureFill);}
    bool hasContent(RECT area) const {
        GdiFlush();
        const int left=std::clamp<int>(area.left,0,width),right=std::clamp<int>(area.right,left,width);
        const int top=std::clamp<int>(area.top,0,height),bottom=std::clamp<int>(area.bottom,top,height);
        DWORD first=CaptureFill;
        for(int y=top;y<bottom;++y)for(int x=left;x<right;++x) {
            const DWORD pixel=pixels[size_t(y)*width+x]&0xffffff;
            if(pixel==CaptureFill)continue;
            if(first==CaptureFill)first=pixel;
            else if(first!=pixel)return true;
        }
        return false;
    }
};
RECT clientInCapture(HWND w,const RECT& origin) {
    RECT client{};GetClientRect(w,&client);
    POINT start{};ClientToScreen(w,&start);
    OffsetRect(&client,start.x-origin.left,start.y-origin.top);
    return client;
}
void captureChildren(HWND parent,HDC dc,const RECT& origin,RECT clip,int depth=0) {
    if(depth>=16)return;
    // Draw bottom-to-top and preserve parent clipping for embedded native views.
    auto first=GetWindow(parent,GW_CHILD);
    for(HWND child=first?GetWindow(first,GW_HWNDLAST):nullptr;
        child;child=GetWindow(child,GW_HWNDPREV)) {
        if(!IsWindowVisible(child)||!processWindow(child))continue;
        auto area=clientInCapture(child,origin);RECT visible{};
        if(!IntersectRect(&visible,&clip,&area))continue;
        const int width=area.right-area.left,height=area.bottom-area.top;
        if(width>0&&height>0&&width<=2400&&height<=1800) {
            CaptureSurface frame(width,height);
            if(frame.valid()) {
                RECT local{0,0,width,height};frame.clear();
                DWORD_PTR ignored=0;
                SendMessageTimeoutW(child,WM_PRINTCLIENT,WPARAM(frame.dc),PRF_CLIENT|PRF_ERASEBKGND,
                    SMTO_ABORTIFHUNG|SMTO_BLOCK,150,&ignored);
                if(!frame.hasContent(local)) {
                    frame.clear();
                    PrintWindow(child,frame.dc,3); // Client only, with rendered content.
                }
                if(!frame.hasContent(local)) {
                    frame.clear();
                    if(auto childDC=GetDC(child)) {
                        BitBlt(frame.dc,0,0,width,height,childDC,0,0,SRCCOPY);
                        ReleaseDC(child,childDC);
                    }
                }
                if(frame.hasContent(local)) {
                    BitBlt(dc,visible.left,visible.top,visible.right-visible.left,visible.bottom-visible.top,
                        frame.dc,visible.left-area.left,visible.top-area.top,SRCCOPY);
                }
            }
        }
        captureChildren(child,dc,origin,visible,depth+1);
    }
}
std::pair<std::string,const char*> png(HWND window,const RECT& origin,int w,int h) {
    using namespace Gdiplus;
    GdiplusStartupInput cfg;ULONG_PTR cookie=0;
    require(GdiplusStartup(&cookie,&cfg,nullptr)==Ok,"Cannot start PNG encoder");
    struct GraphicsShutdown {ULONG_PTR cookie;~GraphicsShutdown(){GdiplusShutdown(cookie);}} gd{cookie};
    CaptureSurface surface(w,h);
    require(surface.valid(),"Cannot allocate plug-in screenshot");
    auto client=clientInCapture(window,origin);
    // PrintWindow can report success while painting only a blank client and the caption.
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    surface.clear();
    const char* method="print-window";
    PrintWindow(window,surface.dc,2);
    if(!surface.hasContent(client)) {
        PrintWindow(window,surface.dc,0);
        captureChildren(window,surface.dc,origin,client);
        method="native-child";
        if(!surface.hasContent(client)) {
            surface.clear();
            auto windowDC=GetWindowDC(window);
            if(windowDC) {
                BitBlt(surface.dc,0,0,w,h,windowDC,0,0,SRCCOPY);
                ReleaseDC(window,windowDC);
            }
            method="window-dc";
        }
    }
    require(surface.hasContent(client),"The VST3 editor returned a blank image on its private desktop. Try again after it loads, or use the plug-in parameters or manual editor.");
    // Replace unpainted pixels with a neutral background before PNG encoding.
    for(size_t i=0;i<size_t(w)*h;++i)if((surface.pixels[i]&0xffffff)==CaptureFill)surface.pixels[i]=0x00ffffff;
    SelectObject(surface.dc,surface.previous);surface.previous=nullptr;
    Bitmap img(surface.bitmap,nullptr);
    const CLSID format{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    IStream* ptr=nullptr;
    require(CreateStreamOnHGlobal(nullptr,TRUE,&ptr)==S_OK,"Cannot create PNG stream");
    struct Ref {IStream* p;~Ref(){p->Release();}} stream{ptr};
    require(img.Save(ptr,&format,nullptr)==Ok,"Cannot encode plug-in screenshot");
    STATSTG stats{};HGLOBAL memory=nullptr;
    require(ptr->Stat(&stats,STATFLAG_NONAME)==S_OK&&GetHGlobalFromStream(ptr,&memory)==S_OK,"Cannot read PNG stream");
    auto bytes=GlobalLock(memory);
    require(bytes&&stats.cbSize.QuadPart<=32*1024*1024,"PNG stream exceeds screenshot limit");
    try {
        auto encoded=b64({static_cast<const char*>(bytes),size_t(stats.cbSize.QuadPart)});
        GlobalUnlock(memory);return {std::move(encoded),method};
    } catch(...) {GlobalUnlock(memory);throw;}
}
}
struct VstEditor::Impl:IPlugFrame {
    HWND window=nullptr,focused=nullptr,observed=nullptr;
    IPlugView* view=nullptr;
    bool attached=false;
    RECT last{};
    std::string imageId;
    explicit Impl(IEditController* controller,bool human) {
        require(controller,"Plug-in has no edit controller");
        view=controller->createView(ViewType::kEditor);
        require(view,"Plug-in has no native VST3 editor");
        try {
            require(view->isPlatformTypeSupported(kPlatformTypeHWND)==kResultOk,"Plug-in does not support Windows HWND");
            WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"TBDA.Private.PlugIn";
            wc.lpfnWndProc=[](HWND h,UINT m,WPARAM w,LPARAM l)->LRESULT {
                if(m==WM_CLOSE){ShowWindow(h,SW_HIDE);return 0;}
                return DefWindowProcW(h,m,w,l);
            };wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
            wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);RegisterClassW(&wc);
            window=CreateWindowW(wc.lpszClassName,L"TBDA VST3 editor",WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
                50,50,720,480,nullptr,nullptr,wc.hInstance,nullptr);
            require(window,"Cannot create the plug-in virtual window");
            view->setFrame(this);
            ViewRect r(0,0,720,480);
            if(view->getSize(&r)==kResultOk)resize(&r);
            require(view->attached(window,kPlatformTypeHWND)==kResultOk,"Plug-in rejected editor attachment");
            attached=true;ShowWindow(window,human?SW_SHOWNORMAL:SW_SHOWNOACTIVATE);UpdateWindow(window);
        }catch(...){close();throw;}
    }
    ~Impl(){close();}
    void close() {
        if(view){if(attached)view->removed();view->setFrame(nullptr);view->release();view=nullptr;}
        if(window)DestroyWindow(window);
    }
    tresult PLUGIN_API queryInterface(const TUID i,void** out) override {
        *out=nullptr;
        if(std::memcmp(i,IPlugFrame_iid,16)&&std::memcmp(i,FUnknown_iid,16))return kNoInterface;
        *out=static_cast<IPlugFrame*>(this);return kResultOk;
    }
    uint32 PLUGIN_API addRef()override{return 2;}
    uint32 PLUGIN_API release()override{return 1;}
    void resize(ViewRect* size) {
        RECT r{0,0,std::clamp<long>(size->getWidth(),64,2200),std::clamp<long>(size->getHeight(),64,1500)};
        AdjustWindowRectEx(&r,GetWindowLongW(window,GWL_STYLE),FALSE,GetWindowLongW(window,GWL_EXSTYLE));
        SetWindowPos(window,nullptr,0,0,r.right-r.left,r.bottom-r.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    }
    tresult PLUGIN_API resizeView(IPlugView* editor,ViewRect* size)override {
        if(editor!=view||!size||size->getWidth()<1||size->getHeight()<1||size->getWidth()>2200||size->getHeight()>1500)return kInvalidArgument;
        resize(size);return editor->onSize(size);
    }
    HWND dialog() const {
        struct Search {HWND editor,found;};
        Search s{window,nullptr};
        EnumWindows([](HWND w,LPARAM param)->BOOL {
            auto& x=*reinterpret_cast<Search*>(param);
            if(w==x.editor||!IsWindowVisible(w)||!processWindow(w))return TRUE;
            auto c=className(w);
            if(GetWindow(w,GW_OWNER)==x.editor||c==L"#32770"){x.found=w;return FALSE;}
            return TRUE;
        },LPARAM(&s));
        return s.found;
    }
    HWND target() const {auto d=dialog();return d?d:window;}
};
VstEditor::VstEditor(Steinberg::Vst::IEditController* c,bool human):state(std::make_unique<Impl>(c,human)){}
void VstEditor::show(){ShowWindow(state->window,SW_SHOWNORMAL);SetForegroundWindow(state->window);}
VstEditor::~VstEditor()=default;
bool VstEditor::hasDialog()const{return state->dialog()!=nullptr;}
J VstEditor::screenshot() {
    auto& s=*state;auto w=s.target();auto r=bounds(w);
    int width=r.right-r.left,height=r.bottom-r.top;
    require(width>0&&width<=2400&&height>0&&height<=1800,"Plug-in window exceeds screenshot size");
    s.imageId.clear();
    auto [image,method]=png(w,r,width,height);s.observed=w;s.last=r;s.imageId=token();
    return {{"imageBase64",std::move(image)},{"captureMethod",method},{"width",width},{"height",height},{"imageId",s.imageId},{"dialog",w!=s.window},{"title",title(w)}};
}
J VstEditor::action(const J& a) {
    auto& s=*state;auto kind=str(a,"action");auto w=s.target();
    require(!s.imageId.empty()&&str(a,"imageId")==s.imageId&&w==s.observed,"Capture a fresh screenshot before sending input");
    auto r=bounds(w);
    require(EqualRect(&r,&s.last),"Window moved or resized; capture a fresh screenshot");
    if(kind=="text"||kind=="key") {
        auto destination=s.focused&&IsWindow(s.focused)&&processWindow(s.focused)&&(s.focused==w||IsChild(w,s.focused))?s.focused:w;
        if(kind=="text") {
            auto text=wide(str(a,"text","",4096));
            for(wchar_t c:text)post(destination,WM_CHAR,c,1);
        } else {
            const auto key=str(a,"key");
            static const std::map<std::string,int> supported{{"enter",VK_RETURN},{"escape",VK_ESCAPE},{"tab",VK_TAB},
                {"backspace",VK_BACK},{"delete",VK_DELETE},{"left",VK_LEFT},{"right",VK_RIGHT},{"up",VK_UP},{"down",VK_DOWN},{"space",VK_SPACE}};
            require(supported.contains(key),"Unsupported key");
            if(w!=s.window&&key=="enter")post(w,WM_COMMAND,MAKEWPARAM(IDOK,BN_CLICKED),LPARAM(GetDlgItem(w,IDOK)));
            else if(w!=s.window&&key=="escape")post(w,WM_COMMAND,MAKEWPARAM(IDCANCEL,BN_CLICKED),LPARAM(GetDlgItem(w,IDCANCEL)));
            else {post(destination,WM_KEYDOWN,supported.at(key),1);post(destination,WM_KEYUP,supported.at(key),0xc0000001u);}
        }
        return {{"sent",true}};
    }
    POINT at{r.left+long(integer(a,"x",-1,0,r.right-r.left-1)),r.top+long(integer(a,"y",-1,0,r.bottom-r.top-1))};
    require(a.contains("x")&&a.contains("y"),"Mouse action requires screenshot x and y");
    auto target=childAt(w,at);require(target,"Click is outside the plug-in window");
    auto local=[&](HWND wnd,POINT p){ScreenToClient(wnd,&p);return MAKELPARAM(p.x,p.y);};
    auto xy=local(target,at);
    if(kind=="move")post(target,WM_MOUSEMOVE,0,xy);
    else if(kind=="scroll")post(target,WM_MOUSEWHEEL,MAKEWPARAM(0,WORD(short(integer(a,"delta",120,-1200,1200)))),MAKELPARAM(at.x,at.y));
    else {
        auto buttonName=str(a,"button","left");require(buttonName=="left"||buttonName=="right","button must be left or right");
        bool right=buttonName=="right";auto down=right?WM_RBUTTONDOWN:WM_LBUTTONDOWN;
        auto up=right?WM_RBUTTONUP:WM_LBUTTONUP;auto mask=right?MK_RBUTTON:MK_LBUTTON;
        require(kind=="click"||kind=="double_click"||kind=="drag","Unsupported mouse action");
        POINT finish=at;
        if(kind=="drag") {
            require(a.contains("toX")&&a.contains("toY"),"Drag requires toX and toY");
            finish={r.left+long(integer(a,"toX",0,0,r.right-r.left-1)),r.top+long(integer(a,"toY",0,0,r.bottom-r.top-1))};
        }
        s.focused=target;SetFocus(target);post(target,WM_MOUSEMOVE,0,xy);post(target,down,mask,xy);
        if(kind=="drag") {
            for(int step=1;step<=12;++step) {
                POINT q{at.x+(finish.x-at.x)*step/12,at.y+(finish.y-at.y)*step/12};
                post(target,WM_MOUSEMOVE,mask,local(target,q));
            }
            xy=local(target,finish);
        }
        post(target,up,0,xy);
        if(kind=="double_click"){post(target,right?WM_RBUTTONDBLCLK:WM_LBUTTONDBLCLK,mask,xy);post(target,up,0,xy);}
    }
    return {{"sent",true}};
}
J VstEditor::selectFile(const fs::path& p) {
    require(fs::is_regular_file(p),"The selected plug-in file does not exist");
    auto w=state->dialog();
    require(w&&className(w)==L"#32770","Open the plug-in's Windows File Open dialog first");
    struct Search {HWND found=nullptr;};
    Search x;
    EnumChildWindows(w,[](HWND child,LPARAM param)->BOOL {
        auto& s=*reinterpret_cast<Search*>(param);
        if(className(child)!=L"Edit"||!IsWindowVisible(child)||!IsWindowEnabled(child))return TRUE;
        auto parent=GetParent(child);
        if(GetDlgCtrlID(child)==edt1||GetDlgCtrlID(parent)==cmb13||GetDlgCtrlID(GetParent(parent))==cmb13) {
            s.found=child;return FALSE;
        }
        return TRUE;
    },LPARAM(&x));
    require(x.found,"The active dialog does not expose the standard File name field");
    require(SetWindowTextW(x.found,p.c_str()),"Cannot set the File name field");
    post(w,WM_COMMAND,MAKEWPARAM(IDOK,BN_CLICKED),LPARAM(GetDlgItem(w,IDOK)));
    return {{"submitted",true},{"path",name(p)}};
}
}
