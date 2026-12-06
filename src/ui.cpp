#include "snap.hpp"
#include "transport.hpp"
#include "engine.hpp"
#include <objidl.h>
#include <propidl.h>
#include <gdiplus.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <iomanip>
namespace te {
namespace {
using namespace Gdiplus;
constexpr UINT Reply=WM_APP+10;
Color hue(DWORD x){return Color(255,BYTE(x>>16),BYTE(x>>8),BYTE(x));}
Color mix(Color a,Color b,float v) {
    auto t=[&](int x,int y){return BYTE(std::lround(std::lerp(float(x),float(y),v)));};
    return Color(255,t(a.GetR(),b.GetR()),t(a.GetG(),b.GetG()),t(a.GetB(),b.GetB()));
}
COLORREF rgb(Color c){return RGB(c.GetR(),c.GetG(),c.GetB());}
struct Theme {
    Color base,panel,recess,raised,line,grid,text,soft,muted,accent,mint,red;
    std::array<Color,6> colors;
    explicit Theme(bool white):
        base(hue(white?0xf6f3f1:0x17151c)),panel(hue(white?0xfffdfb:0x211e28)),recess(hue(white?0xf2eeec:0x1a1720)),
        raised(hue(white?0xebe5ec:0x2e2937)),line(hue(white?0xd8cfd9:0x3b3445)),grid(hue(white?0xe8e2e6:0x302b39)),
        text(hue(white?0x28212c:0xf2ebf4)),soft(hue(white?0x584d5e:0xc5b8cc)),muted(hue(white?0x706577:0xa395ae)),
        accent(hue(white?0x9e4760:0xf4aa97)),mint(hue(white?0x297061:0x86d7bd)),red(hue(white?0xaa3752:0xf68da4)),
        colors{hue(white?0xbb5d45:0xffac8f),hue(white?0x7d58b5:0xcab1f1),hue(white?0x347e69:0x88d7be),
            hue(white?0x9b6d1c:0xf0cc87),hue(white?0x496fa4:0x94b8ed),hue(white?0x8a527f:0xd2a2c7)}{}
};
struct Box {
    float x=0,y=0,w=0,h=0;
    RectF rect()const{return {x,y,w,h};}
    bool has(float a,float b)const{return a>=x&&a<x+w&&b>=y&&b<y+h;}
};
using Fonts=std::map<std::pair<int,int>,std::unique_ptr<Font>>;
struct Draw {
    Graphics g;
    Fonts& fonts;
    explicit Draw(HDC dc,float scale,Fonts& available):g(dc),fonts(available) {
        g.SetSmoothingMode(SmoothingModeAntiAlias);g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);g.ScaleTransform(scale,scale);
    }
    void fill(Box x,Color c){SolidBrush b(c);g.FillRectangle(&b,x.rect());}
    void line(float x,float y,float a,float b,Color c,float width=1){Pen p(c,width);g.DrawLine(&p,x,y,a,b);}
    void dot(float x,float y,float r,Color c){SolidBrush b(c);g.FillEllipse(&b,x-r,y-r,r*2,r*2);}
    void poly(std::initializer_list<PointF> p,Color c){SolidBrush b(c);g.FillPolygon(&b,p.begin(),int(p.size()));}
    void round(Box r,Color c,std::optional<Color> stroke={},float radius=8) {
        float d=std::min({radius*2,r.w,r.h});if(d<=0)return;
        GraphicsPath p;p.AddArc(r.x,r.y,d,d,180,90);p.AddArc(r.x+r.w-d,r.y,d,d,270,90);
        p.AddArc(r.x+r.w-d,r.y+r.h-d,d,d,0,90);p.AddArc(r.x,r.y+r.h-d,d,d,90,90);p.CloseFigure();
        SolidBrush b(c);g.FillPath(&b,&p);
        if(stroke){Pen l(*stroke);g.DrawPath(&l,&p);}
    }
    void text(std::wstring_view s,Box r,Color c,float size=13,bool bold=false,int align=0,bool mono=false) {
        if(s.empty()||r.w<=0||r.h<=0)return;
        auto key=std::pair{mono?2:bold?1:0,int(size)};
        auto& font=fonts[key];
        if(!font)font=std::make_unique<Font>(mono?L"Consolas":bold?L"Segoe UI Semibold":L"Segoe UI",size,FontStyleRegular,UnitPixel);
        StringFormat f;f.SetFormatFlags(StringFormatFlagsNoWrap);f.SetTrimming(StringTrimmingEllipsisCharacter);
        f.SetLineAlignment(StringAlignmentCenter);f.SetAlignment(static_cast<StringAlignment>(align));
        SolidBrush brush(c);g.DrawString(s.data(),int(s.size()),font.get(),r.rect(),&f,&brush);
    }
};
std::wstring fmt(double x,int places=1){std::wostringstream r;r<<std::fixed<<std::setprecision(places)<<x;return r.str();}
std::wstring val(const J& j,const char* k,std::string fallback=""){return wide(str(j,k,std::move(fallback),32768));}
std::wstring timecode(double sec){
    wchar_t v[30];swprintf(v,std::size(v),L"%02d:%02d.%03d",int(sec)/60,int(sec)%60,int(sec*1000)%1000);return v;
}
struct Result {std::string tool,error;J data;bool poll=false,cli=false,priority=false;};
struct Hit {Box box;std::function<void()> go;};
const J Empty=obj();
class Desk {
    HWND h=nullptr,input=nullptr,output=nullptr;
    Fonts fonts;
    HDC paintDC=nullptr;HBITMAP paintBits=nullptr;SIZE paintSize{};
    int hovered=-1;
    bool roll=false,rack=false,jsonView=false,lastPlaying=false;
    J selectedPayload=obj();
    int64_t audit=-1;
    HFONT font=nullptr;HBRUSH edit=nullptr;WNDPROC oldInput=nullptr;
    float W=1350,H=840,dpi=1,mx=-1,my=-1;
    J project=obj(),s=obj(),logs=arr(),metrics=obj();
    bool white=false,jp=false,cli=false,polling=false,busy=false,ready=false,initial=true,keyFocus=false,closeAfter=false;
    int firstBar=1,bars=16,firstTrack=0,historyOffset=0,focus=-1;
    int64_t serial=-1;
    std::string selected,clip,busyName;
    std::wstring notice,history,startFile,captureCommand;
    Box consoleView,consoleInput,rulerHit,pianoRuler,pianoGrid,pianoBounds,splitter;
    Tick rulerFrom=0,rulerTo=0,pianoFrom=0,pianoTo=0,pianoOrigin=0,pianoOffset=0,pianoLength=0,pendingSeek=-1;
    int pianoHigh=84,pianoLow=48,pitchScroll=0,zoom=1,chosenNote=-1,pianoShift=0,rackScroll=0;
    Tick pianoScroll=0,snapGrid=PPQ/4;
    bool snapEnabled=true;
    struct ClipHit {Box box;std::string track,id;Tick tick;};
    std::vector<ClipHit> clipHits;
    std::optional<ClipHit> clipDrag;
    float pianoHeight=230,dragX=0,dragY=0,dragHeight=0;
    struct NoteHit {Box box;int index;Tick tick,length;int key,velocity;};
    std::vector<NoteHit> noteHits;
    std::optional<NoteHit> noteDrag;
    bool resizeNote=false,scrub=false,resizeRoll=false,pianoScrub=false,follow=true;
    std::string pluginTarget,pluginRole;
    J clipDetail=obj();
    std::optional<fs::path> capturePath;
    std::vector<Hit> hits;
    Theme theme() const{return Theme(white);}
    std::wstring tr(const wchar_t* en,const wchar_t* ja)const{return jp?ja:en;}
    void draw(HDC);
    void nav(Draw&,const Theme&);
    void studio(Draw&,const Theme&);
    void arrangement(Draw&,const Theme&,Box);
    void mixer(Draw&,const Theme&,Box);
    void piano(Draw&,const Theme&,Box);
    void effects(Draw&,const Theme&,Box);
    void selectClip(const std::string&,const std::string&);
    void seek(Tick);
    Tick rulerTick(float x,bool piano)const;
    Tick snapTime(Tick)const;
    Tick snapNote(Tick)const;
    std::wstring snapLabel()const;
    void snapMenu();
    void showShortcuts();
    Tick rollTick(float x)const;
    void zoomPiano(bool);
    void noteCommand(std::string,const J& note=obj(),int index=-1);
    void transformMenu();
    void pickPlugin(std::string);
    void pickClass(const J&);
    void rackMenu(const J&,int,size_t);
    void showPlugin(std::string);
    void showJson(const J&);
    void restoreTerminal();
    void inspector(Draw&,const Theme&,Box);
    void terminal(Draw&,const Theme&);
    void footer(Draw&,const Theme&);
    void meter(Draw&,const Theme&,Box);
    void paint();
    void capture();
    void invalidate(){InvalidateRect(h,nullptr,FALSE);}
    bool playing()const{return s.contains("transport")&&flag(s["transport"],"playing");}
    const J& transport() const{return s.contains("transport")?s["transport"]:Empty;}
    const J& track() const {
        if(!ready)return Empty;
        if(selected=="master")return project["master"];
        for(auto& x:project["tracks"])if(x["id"]==selected)return x;
        return Empty;
    }
    void add(Box b,std::function<void()> f){hits.push_back({b,std::move(f)});}
    void button(Draw&,const Theme&,Box,std::wstring,std::function<void()>,int=0,bool=false);
    void layout();
    void colors();
    void adjustFont();
    void setCli(bool on){cli=on;focus=-1;layout();SetFocus(cli&&!jsonView?input:h);invalidate();}
    void run(std::string,J=obj(),bool=false);
    void poll();
    void complete(Result&);
    void append(std::wstring);
    void execute();
    void play(){run(playing()?"transport_stop":"transport_play");}
    void mixTrack(std::string id,std::string key,J v){run("track_mix",{{"track",id},{"values",{{key,v}}}});}
    void toggleTrack(std::string id,const char* key){run("track_mix",{{"track",std::move(id)},{"toggle",key}});}
    void choose(std::string id){selected=std::move(id);clip.clear();clipDetail=obj();chosenNote=-1;rackScroll=0;invalidate();}
    enum File {Open,Save,Import,Midi,Wav,Stems};
    void dialog(File);
    void saveCurrent(){if(!str(s,"path","",32768).empty())run("session_save");else dialog(Save);}
    void menu(int);
    bool replaceOK() {
        return !flag(s,"dirty")||MessageBoxW(h,tr(L"Switch sessions? Any unsaved changes in this session will be discarded.",
            L"セッションを切り替えますか？ 現在のセッションの未保存変更は破棄されます。").c_str(),L"TBDA",MB_OKCANCEL|MB_ICONQUESTION)==IDOK;
    }
    static LRESULT CALLBACK windowProc(HWND,UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK inputProc(HWND,UINT,WPARAM,LPARAM);
    LRESULT process(UINT,WPARAM,LPARAM);
public:
    explicit Desk(const std::vector<std::wstring>&);
    int loop(){MSG m{};while(GetMessageW(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessageW(&m);}return int(m.wParam);}
};
void Desk::button(Draw& d,const Theme& t,Box b,std::wstring text,std::function<void()> work,int style,bool disabled) {
    bool hover=!disabled&&b.has(mx,my);
    auto fill=style==2?t.accent:style==1?t.raised:hover?mix(t.raised,t.text,0.10f):t.panel;
    auto ink=style==2?hue(white?0xfff9f6:0x281b26):style==1?t.text:t.soft;
    if(disabled){fill=t.panel;ink=t.muted;}
    d.round(b,fill,keyFocus&&int(hits.size())==focus?t.accent:style==2&&!disabled?fill:t.line,6);
    d.text(text,{b.x+3,b.y,b.w-6,b.h},ink,12,style!=0,1);
    if(!disabled)add(b,std::move(work));
}
void Desk::run(std::string name,J args,bool local) {
    const bool priority=name=="transport_stop"||name=="transport_seek"||name=="transport_play"||name=="track_mix";
    if(busy&&!priority){if(local)append(tr(L"An operation is running.",L"処理を実行中です。"));return;}
    if(!priority){busy=true;busyName=name;}
    invalidate();
    std::thread([hwnd=h,name=std::move(name),args=std::move(args),local,priority] {
        auto r=std::make_unique<Result>();r->tool=name;r->cli=local;r->priority=priority;
        try{r->data=name=="tools"?tools():remote(name,args,local?"cli":"ui");}
        catch(const std::exception& e){r->error=e.what();}
        if(PostMessageW(hwnd,Reply,0,LPARAM(r.get())))r.release();
    }).detach();
}
void Desk::poll() {
    if(polling)return;
    polling=true;
    std::thread([hwnd=h,seen=serial,auditSeen=audit] {
        auto r=std::make_unique<Result>();r->poll=true;
        try{r->data=remote("_ui_snapshot",{{"serial",seen},{"audit",auditSeen}},"ui-poll");}
        catch(const std::exception& e){r->error=e.what();}
        if(PostMessageW(hwnd,Reply,0,LPARAM(r.get())))r.release();
    }).detach();
}
void Desk::complete(Result& r) {
    if(r.poll) {
        polling=false;
        if(!r.error.empty()){if(!ready)notice=wide(r.error);invalidate();return;}
        auto oldWhite=white;
        const bool changed=s!=r.data;
        s=std::move(r.data);
        if(s.contains("log")){logs=std::move(s["log"]);s.erase("log");}
        if(s.contains("audit"))audit=s["audit"];
        if(playing()!=lastPlaying){lastPlaying=playing();SetTimer(h,1,lastPlaying?65:375,nullptr);}
        if(playing()&&follow&&!scrub) {
            int active=transport().value("bar",1);
            if(active>=firstBar+bars||active<firstBar)firstBar=((active-1)/bars)*bars+1;
        }
        if(!changed&&!initial)return;
        if(s.contains("project")) {
            const auto previous=project.value("id",std::string());
            const auto lastRevision=project.value("revision",uint64_t(0));
            project=std::move(s["project"]);s.erase("project");serial=s["serial"];
            ready=true;
            if(lastRevision!=project.value("revision",uint64_t(0)))metrics=obj();
            if(previous!=str(project,"id")){selected.clear();clip.clear();firstBar=1;firstTrack=0;metrics=obj();}
            if(track().empty()&&!project["tracks"].empty())selected=str(project["tracks"][0],"id");
            if(initial&&capturePath&&roll&&!project["clips"].empty()){
                clip=str(project["clips"][0],"id");selected=str(project["clips"][0],"track");
            }
        }
        snapEnabled=s["settings"].value("snapEnabled",true);
        snapGrid=s["settings"].value("snapGrid",Tick(PPQ/4));
        white=s["settings"]["theme"]=="light";jp=s["settings"]["language"]=="ja";
        if(initial||oldWhite!=white)colors();
        if(initial) {
            initial=false;
            if(!startFile.empty())run("session_open",{{"path",utf8(startFile)}});
            else if(flag(s,"recovered"))notice=tr(L"Recovered unsaved changes",L"未保存の変更を復元しました");
            if(capturePath&&!busy) {
                if(captureCommand.empty())SetTimer(h,2,300,nullptr);
                else {SetWindowTextW(input,captureCommand.c_str());execute();}
            }
        }
    } else {
        if(!r.priority){busy=false;busyName.clear();}
        if(!r.error.empty()){notice=wide(r.error);if(r.cli)append(L"! "+notice);}
        else {
            if(r.cli||r.tool=="keyswitch_resolve"||r.tool=="plugin_scan") {
                if(r.data.is_object()&&r.data.contains("audioBase64"))r.data["audioBase64"]="<audio; use audio_preview with a path>";
                if(r.data.is_object()&&r.data.contains("imageBase64"))r.data["imageBase64"]="<PNG; available as MCP image content>";
                append(wide(r.data.dump(2)));
                if(!r.cli)setCli(true);
            }
            notice=tr(L"Completed ",L"完了 ")+wide(r.tool);
            if(r.tool=="audio_analyze")metrics=r.data;
            if(r.tool=="clip_midi_get"&&!clip.empty()&&r.data["clip"]["id"]==clip)clipDetail=r.data;
            if(r.tool=="plugin_probe"&&!r.cli)pickClass(r.data);
            if(r.tool=="plugin_gui_manual_open")notice=tr(L"Use Apply in the rack to save editor changes.",L"ラックの「適用」でVSTの変更を保存します。");
            if(r.tool=="session_audit_get")showJson(r.data);
        }
        if(closeAfter) {
            if(r.tool=="transport_stop"){DestroyWindow(h);return;}
            if(playing()||r.tool=="transport_play"){run("transport_stop");return;}
            DestroyWindow(h);return;
        }
        if(r.tool=="transport_seek")pendingSeek=-1;
        if((r.tool=="clip_midi_edit"||r.tool=="clip_transform"||r.tool=="session_undo"||r.tool=="session_redo")&&!clip.empty()) {
            clipDetail=obj();if(r.error.empty())run("clip_midi_get",{{"clip",clip}});
        }
        poll();if(capturePath)SetTimer(h,2,300,nullptr);
    }
    invalidate();
}
void Desk::append(std::wstring msg) {
    if(msg.size()>28000)msg=msg.substr(0,28000)+L"\n…";
    for(size_t pos=0;(pos=msg.find(L'\n',pos))!=std::wstring::npos;pos+=2)msg.insert(pos,1,L'\r');
    history+=msg+L"\r\n\r\n";
    if(history.size()>100000)history.erase(0,history.size()-100000);
    if(jsonView)return;
    SetWindowTextW(output,history.c_str());SendMessageW(output,EM_SETSEL,history.size(),history.size());SendMessageW(output,EM_SCROLLCARET,0,0);
}
void Desk::execute() {
    int n=GetWindowTextLengthW(input);if(!n||busy)return;
    std::wstring cmd(n+1,L'\0');GetWindowTextW(input,cmd.data(),n+1);cmd.resize(n);SetWindowTextW(input,L"");append(L"> "+cmd);
    try {
        auto text=utf8(cmd);size_t gap=text.find_first_of(" \t");
        auto name=text.substr(0,gap),value=gap==std::string::npos?"{}":text.substr(gap+1);
        if(value.find_first_not_of(" \t\r\n")==std::string::npos)value="{}";
        if(name=="clear"){history.clear();SetWindowTextW(output,L"");return;}
        run(name,J::parse(value),true);
    }catch(const std::exception& e){append(wide(e.what()));}
}
void Desk::colors() {
    auto t=theme();BOOL dark=!white;DwmSetWindowAttribute(h,20,&dark,sizeof dark);
    auto cap=rgb(t.base),ink=rgb(t.text);DwmSetWindowAttribute(h,35,&cap,sizeof cap);DwmSetWindowAttribute(h,36,&ink,sizeof ink);
    if(edit)DeleteObject(edit);edit=CreateSolidBrush(rgb(t.recess));
    InvalidateRect(input,nullptr,TRUE);InvalidateRect(output,nullptr,TRUE);
}
void Desk::adjustFont() {
    if(font)DeleteObject(font);
    font=CreateFontW(-int(14*dpi),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,FIXED_PITCH,L"Consolas");
    SendMessageW(input,WM_SETFONT,WPARAM(font),0);SendMessageW(output,WM_SETFONT,WPARAM(font),0);
    SendMessageW(input,EM_SETCUEBANNER,TRUE,LPARAM(L"session_status {}"));
}
void Desk::layout(){
    if(!input)return;
    RECT client{};GetClientRect(h,&client);W=client.right/dpi;H=client.bottom/dpi;
    float rail=std::clamp(W*0.29f,260.f,370.f),width=W-rail-72;
    consoleView={44,220,width-32,std::max(40.f,H-(jsonView?295:353))};
    consoleInput={70,H-103,width-148,26};
    auto move=[&](HWND wnd,Box b){MoveWindow(wnd,int(b.x*dpi),int(b.y*dpi),int(b.w*dpi),int(b.h*dpi),TRUE);};
    if(cli){move(output,consoleView);move(input,consoleInput);}
    ShowWindow(input,cli&&!jsonView?SW_SHOW:SW_HIDE);ShowWindow(output,cli?SW_SHOW:SW_HIDE);
}
void Desk::dialog(File type) {
    bool saving=type==Save||type==Midi||type==Wav||type==Stems;wchar_t buffer[32768]{};
    auto f=type==Save?L"TBDA (*.tbda)\0*.tbda\0All files\0*.*\0":type==Open?L"TBDA / Tessera (*.tbda; *.tessera)\0*.tbda;*.tessera\0All files\0*.*\0":
        type==Import||type==Midi?L"MIDI (*.mid, *.midi)\0*.mid;*.midi\0All files\0*.*\0":L"WAV (*.wav)\0*.wav\0All files\0*.*\0";
    if(saving) {
        auto text=val(s,"title","Session");
        for(auto& c:text)if(std::wstring_view(L"<>:\"/\\|?*").find(c)!=std::wstring_view::npos)c=L'_';
        std::copy(text.begin(),text.end(),buffer);
    }
    OPENFILENAMEW o{};o.lStructSize=sizeof o;o.hwndOwner=h;o.lpstrFile=buffer;o.nMaxFile=DWORD(std::size(buffer));
    o.lpstrFilter=f;o.lpstrDefExt=type==Save?L"tbda":type==Midi?L"mid":L"wav";
    o.Flags=OFN_EXPLORER|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|(saving?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if(!(saving?GetSaveFileNameW(&o):GetOpenFileNameW(&o)))return;
    J args={{"path",utf8(buffer)}};
    if(type==Stems){const fs::path p=buffer;args["stemsDir"]=name(p.parent_path()/(p.stem().wstring()+L" - Stems"));}
    const char* keys[]={"session_open","session_save","midi_import","midi_export","audio_render_start","audio_render_start"};
    run(keys[type],args);
}
void Desk::menu(int kind) {
    auto m=CreatePopupMenu();
    auto item=[&](UINT i,std::wstring t,bool checked=false){AppendMenuW(m,MF_STRING|(checked?MF_CHECKED:0),i,t.c_str());};
    auto separator=[&]{AppendMenuW(m,MF_SEPARATOR,0,nullptr);};
    if(kind==0) {
        item(1,tr(L"New session",L"新規セッション"));item(2,tr(L"Open session…",L"セッションを開く…"));
        item(3,tr(L"Save session",L"セッションを保存"));item(4,tr(L"Save as…",L"名前を付けて保存…"));separator();
        item(5,tr(L"Import MIDI…",L"MIDIを読み込み…"));item(6,tr(L"Open demo session",L"デモを開く"));
    } else if(kind==1) {
        item(1,tr(L"Black mode",L"ブラックモード"),!white);item(2,tr(L"White mode",L"ホワイトモード"),white);separator();
        item(3,L"English",!jp);item(4,L"日本語",jp);separator();item(5,tr(L"Keyboard shortcuts  F1",L"ショートカット  F1"));
    } else {
        item(1,tr(L"WAV mix…",L"WAVミックス…"));item(2,tr(L"WAV mix and stems…",L"WAVミックスとステム…"));
        item(3,tr(L"Arrangement MIDI…",L"編曲MIDI…"));
    }
    POINT pt;GetCursorPos(&pt);UINT id=TrackPopupMenu(m,TPM_RETURNCMD|TPM_NONOTIFY,pt.x,pt.y,0,h,nullptr);DestroyMenu(m);
    if(!id)return;
    if(kind==1&&id==5){showShortcuts();return;}
    if(kind==1)run("settings_set",id<=2?J{{"theme",id==1?"dark":"light"}}:J{{"language",id==3?"en":"ja"}});
    if(kind==2)dialog(id==1?Wav:id==2?Stems:Midi);
    if(kind==0) {
        if((id==1||id==2||id==6)&&!replaceOK())return;
        switch(id) {
            case 1:run("session_new");break;case 2:dialog(Open);break;case 3:saveCurrent();break;
            case 4:dialog(Save);break;case 5:dialog(Import);break;case 6:run("session_new",{{"demo",true}});break;
        }
    }
}

void Desk::nav(Draw& d,const Theme& t) {
    d.fill({0,0,W,62},t.panel);d.line(0,61,W,61,t.line);
    d.round({25,13,36,36},t.raised);
    d.poly({{31,25},{38,19},{52,28},{46,33}},t.colors[0]);
    d.poly({{43,31},{50,26},{56,31},{50,36}},t.colors[1]);
    d.poly({{34,33},{40,28},{50,35},{44,40}},t.colors[2]);
    d.text(L"TBDA",{71,13,136,36},t.text,24,true);
    auto tab=[&](float x,float w,bool console,std::wstring label) {
        Box b{x,13,w,37};bool on=cli==console;
        if(on||b.has(mx,my))d.round(b,on?t.raised:t.recess);
        d.text(label,b,on?t.text:t.muted,13,on,1);
        if(on)d.line(x+12,59,x+w-12,59,t.accent,2);
        add(b,[&,console]{setCli(console);});
    };
    tab(208,94,false,tr(L"Studio",L"スタジオ"));
    tab(312,117,true,tr(L"CLI & Log",L"CLI・ログ"));
    if(W>1150)d.text(L"Built for AI. Heard by humans.",{465,14,265,34},t.muted,12);
    button(d,t,{W-354,15,72,33},tr(L"File",L"ファイル"),[&]{menu(0);});
    button(d,t,{W-269,15,105,33},tr(L"Settings",L"設定"),[&]{menu(1);});
    button(d,t,{W-151,15,124,33},tr(L"Export  ↗",L"書き出し  ↗"),[&]{menu(2);},2);
}
void Desk::studio(Draw& d,const Theme& t) {
    auto title=ready?val(s,"title"):tr(L"Opening session",L"セッションを開いています");
    d.text(title,{27,81,W-546,57},t.text,39,true);
    auto caption=ready?std::to_wstring(s.value("trackCount",0))+tr(L" tracks   /   ",L" トラック   /   ")+
        std::to_wstring(s.value("clipCount",0))+tr(L" clips",L" クリップ"):tr(L"Connecting to the audio engine…",L"オーディオエンジンに接続中…");
    if(ready&&flag(s,"dirty"))caption+=tr(L"   /   Unsaved",L"   /   未保存");
    d.text(caption,{29,134,W-545,29},t.muted,14);
    const auto& tp=transport();
    float x=W-495;
    d.round({x,91,468,66},t.panel,t.line,11);
    button(d,t,{x+10,103,41,41},playing()?L"Ⅱ":L"▶",[&]{play();},2,!ready);
    button(d,t,{x+57,103,39,41},L"■",[&]{run("transport_stop");},0,!ready);
    d.text(timecode(tp.value("seconds",0.0)),{x+108,96,156,36},t.text,24,true,0,true);
    auto label=tr(L"Bar ",L"小節 ")+std::to_wstring(tp.value("bar",1));
    if(flag(tp,"buffering")&&playing())label=tr(L"Preparing audio…",L"音声を準備中…");
    d.text(label,{x+111,127,152,22},t.muted,12);
    d.line(x+264,106,x+264,142,t.line);d.line(x+370,106,x+370,142,t.line);
    double tempo=s.value("tempo",110.0);
    d.text(fmt(tempo,std::floor(tempo)==tempo?0:1)+L" BPM",{x+276,102,83,41},t.text,15,true,1);
    d.text(std::to_wstring(s.value("beats",4))+L" / "+std::to_wstring(s.value("unit",4)),{x+378,102,76,41},t.soft,15,false,1,true);
    auto right=std::clamp(W*0.21f,216.f,284.f),left=W-right-71;
    float rollHeight=std::clamp(pianoHeight,166.f,std::max(166.f,H-385));
    float lower=roll?H-58-rollHeight:H-205;
    arrangement(d,t,{27,178,left,lower-192});
    if(roll){splitter={27,lower-10,left,10};piano(d,t,{27,lower,left,rollHeight});}
    else mixer(d,t,{27,lower,left,147});
    inspector(d,t,{43+left,178,right,H-236});
}
void Desk::arrangement(Draw& d,const Theme& t,Box b) {
    d.round(b,t.panel,t.line,11);
    d.text(tr(L"Arrangement",L"アレンジメント"),{b.x+16,b.y+5,b.w-295,38},t.text,17,true);
    float right=b.x+b.w;
    button(d,t,{right-263,b.y+10,91,28},snapLabel(),[&]{snapMenu();},snapEnabled?1:0);
    button(d,t,{right-159,b.y+10,28,28},L"−",[&]{bars=std::min(64,bars*2);invalidate();});
    d.text(std::to_wstring(bars)+tr(L" bars",L" 小節"),{right-127,b.y+9,58,30},t.muted,12,false,1);
    button(d,t,{right-65,b.y+10,26,28},L"+",[&]{bars=std::max(2,bars/2);invalidate();});
    button(d,t,{right-34,b.y+10,25,28},L"↤",[&]{firstBar=1;firstTrack=0;invalidate();});
    float label=std::clamp(b.w*0.224f,149.f,204.f),x=b.x+label,w=b.w-label;
    float ruler=b.y+48,top=ruler+28,bottom=b.y+b.h;
    d.fill({b.x+1,ruler,b.w-2,28},t.recess);
    d.line(b.x,ruler,right,ruler,t.line);d.line(b.x,top,right,top,t.line);d.line(x,ruler,x,bottom,t.line);
    d.text(tr(L"Tracks",L"トラック"),{b.x+15,ruler,label-22,28},t.muted,12,true);
    if(!ready)return;
    Clock clock(project);auto start=clock.bar(firstBar),end=clock.bar(firstBar+bars);
    rulerHit={x,ruler,w,28};rulerFrom=start;rulerTo=end;
    Tick playAt=pendingSeek>=0?pendingSeek:transport().value("tick",Tick(0));
    int activeBar=clock.barAt(playAt);
    auto pos=[=](Tick tick){return x+float(double(tick-start)/(end-start))*w;};
    for(int bar=firstBar;bar<firstBar+bars;++bar) {
        float l=pos(clock.bar(bar)),r=pos(clock.bar(bar+1));
        if(((bar-1)/4)%2)d.fill({l,top,r-l,bottom-top-1},mix(t.panel,t.base,0.23f));
        if(bar==activeBar){d.fill({l,ruler,r-l,28},mix(t.recess,t.accent,0.23f));d.fill({l,top,r-l,bottom-top-1},mix(t.panel,t.accent,0.072f));}
        d.line(l,ruler,l,bottom,(bar-1)%4==0?t.line:t.grid);
        if(r-l>31||bar%2)d.text(std::to_wstring(bar),{l+5,ruler,r-l-6,28},t.soft,11,true,0,true);
        int beats=clock.beats(clock.bar(bar));
        if(r-l>44)for(int beat=1;beat<beats;++beat) {
            float q=std::lerp(l,r,float(beat)/beats);d.line(q,top,q,bottom,mix(t.grid,t.panel,0.49f));
        }
        add({l,ruler,r-l,28},[&,bar]{seek(Clock(project).bar(bar));});
    }
    constexpr float row=52;
    auto& tracks=project["tracks"];
    int visible=std::max(1,int((bottom-top)/row));
    firstTrack=std::clamp(firstTrack,0,std::max(0,int(tracks.size())-visible));
    if(tracks.empty())d.text(tr(L"Import MIDI or add a track over MCP.",L"MIDIを読み込むか、MCPでトラックを追加してください。"),
        {x+20,top+25,w-40,45},t.soft,14);
    auto saved=d.g.Save();d.g.SetClip(Box{b.x,top,b.w,bottom-top-1}.rect());
    std::map<std::string,const J*> sources;
    for(auto& source:project["sources"])sources.emplace(str(source,"id"),&source);
    std::map<std::string,std::vector<const J*>> regions;
    for(auto& region:project["clips"])regions[str(region,"track")].push_back(&region);
    for(int i=firstTrack;i<int(tracks.size())&&i<firstTrack+visible+1;++i) {
        const auto& a=tracks[i];auto id=str(a,"id");float y=top+(i-firstTrack)*row;
        auto col=t.colors[a.value("color",0)%6];
        if(id==selected){d.fill({b.x+1,y,label-1,row},mix(t.raised,col,0.08f));d.fill({b.x+1,y,3,row},col);}
        d.line(b.x,y+row,right,y+row,t.line);
        d.dot(b.x+15,y+19,3,col);
        d.text(val(a,"name"),{b.x+24,y+4,label-82,25},t.text,13,true);
        auto role=a["kind"]=="bus"?tr(L"Bus",L"バス"):!a["instrument"].is_null()?L"VST3":flag(a["patch"],"sfx")?L"SFX":val(a["patch"],"mode");
        if(role==L"fm")role=L"FM";else if(!role.empty())role[0]=wchar_t(std::towupper(role[0]));
        d.text(role,{b.x+24,y+27,label-79,18},t.muted,11);
        add({b.x,y,label,std::min(row,bottom-y)},[&,id]{choose(id);});
        if(y+37<bottom) {
            button(d,t,{x-54,y+15,20,22},L"M",[&,id]{toggleTrack(id,"mute");},flag(a,"mute")?1:0);
            button(d,t,{x-29,y+15,20,22},L"S",[&,id]{toggleTrack(id,"solo");},flag(a,"solo")?1:0);
        }
        for(auto r:regions[id]) {
            Tick at=(*r)["tick"],len=(*r)["length"],off=(*r)["offset"];
            if(at+len<=start||at>=end)continue;
            float l=std::max(x,pos(at))+2,z=std::min(right,pos(at+len))-2;
            if(z-l<3)continue;
            Box bclip{l,y+5,z-l,42};auto cid=str(*r,"id");auto c=flag(a,"mute")?t.muted:col;
            d.round(bclip,mix(t.panel,c,cid==clip?0.34f:0.17f),mix(t.panel,c,cid==clip?0.95f:0.60f),5);
            d.fill({l+1,y+12,2,28},c);
            d.text((flag(*r,"reverseAudio")?L"↶ ":L"")+val(*r,"name"),{l+8,y+6,z-l-12,19},white?t.text:mix(c,t.text,0.27f),11,true);
            auto& material=*sources.at(str(*r,"source"));
            auto local=d.g.Save();d.g.SetClip(Box{l+6,y+25,std::max(1.f,z-l-10),20}.rect(),CombineModeIntersect);
            if(flag(material,"sfx")) {
                for(float j=0;j<z-l-13;j+=3) {
                    float phase=j/std::max(1.f,z-l-13);
                    float height=2+6*float(std::sin(phase*std::numbers::pi)*std::abs(std::sin(j*1.37)));
                    d.line(l+7+j,y+34-height,l+7+j,y+34+height,c,1.3f);
                }
            } else {
                int minimum=127,maximum=0;std::vector<const J*> subset;
                for(auto& note:material["notes"]) {
                    Tick begin=note["tick"],length=note["length"];
                    if(begin>=off+len||begin+length<=off)continue;
                    int key=note["key"];minimum=std::min(minimum,key);maximum=std::max(maximum,key);subset.push_back(&note);
                    if(subset.size()>=600)break;
                }
                for(auto note:subset) {
                    Tick begin=(*note)["tick"],length=(*note)["length"];
                    float from=pos(at+std::max(begin,off)-off)+2,to=pos(at+std::min(begin+length,off+len)-off)-2;
                    float yy=y+41-14.f*((*note)["key"].get<int>()-minimum)/std::max(7,maximum-minimum);
                    d.line(from,yy,std::max(from+1,to),yy,mix(c,t.panel,0.13f),1.45f);
                }
            }
            d.g.Restore(local);bclip.h=std::min(bclip.h,bottom-bclip.y);
            add(bclip,[&,id,cid]{selectClip(id,cid);});
            if(bclip.h>0)clipHits.push_back({bclip,id,cid,at});
        }
    }
    d.g.Restore(saved);
    if(clipDrag&&std::abs(mx-dragX)>4) {
        Tick delta=std::llround((rulerTo-rulerFrom)*double(mx-dragX)/rulerHit.w);
        auto dest=snapTime(std::clamp(clipDrag->tick+delta,Tick(0),MaxTick));
        auto ghost=clipDrag->box;ghost.x+=pos(dest)-pos(clipDrag->tick);
        auto clipState=d.g.Save();d.g.SetClip(Box{x,top,w,bottom-top}.rect());
        d.round(ghost,mix(t.raised,t.accent,.4f),t.accent,5);
        d.g.Restore(clipState);
    }
    auto at=playAt;
    if(at>=start&&at<end) {
        float q=pos(at)+1;d.line(q,ruler,q,bottom,t.accent);
        d.poly({{q-5,ruler},{q+5,ruler},{q+5,ruler+8},{q,ruler+13},{q-5,ruler+8}},t.accent);
    }
}
void Desk::meter(Draw& d,const Theme& t,Box b) {
    auto bars=[&](float y,double level) {
        double v=level>1e-8?std::clamp((20*std::log10(level)+60)/60,0.,1.):0;
        constexpr int n=32;float step=b.w/n;
        for(int i=0;i<n;++i)d.round({b.x+i*step,y,step-1.35f,7},v>=double(i+1)/n?(i>27?t.accent:i>22?t.colors[3]:t.mint):t.raised,{},1.5f);
    };
    double l=transport().value("left",0.0),r=transport().value("right",0.0);
    bars(b.y,l);bars(b.y+13,r);
    double v=std::max(l,r);
    d.text(v>1e-8?fmt(20*std::log10(v))+L" dBFS":L"−∞ dBFS",{b.x,b.y+25,b.w,20},t.muted,11,false,2,true);
}
void Desk::mixer(Draw& d,const Theme& t,Box b) {
    d.round(b,t.panel,t.line,11);
    d.text(tr(L"Mixer",L"ミキサー"),{b.x+16,b.y+2,120,31},t.text,17,true);
    button(d,t,{b.x+b.w-126,b.y+5,108,25},tr(L"Piano roll",L"ピアノロール"),[&]{roll=true;invalidate();});
    d.line(b.x,b.y+35,b.x+b.w,b.y+35,t.line);
    if(!ready)return;
    auto& tracks=project["tracks"];
    int count=std::clamp(int(tracks.size())-firstTrack,0,std::clamp(int((b.w-147)/91),1,6));
    float width=(b.w-145)/std::max(1,count);
    for(int i=0;i<count;++i) {
        const auto& q=tracks[firstTrack+i];auto id=str(q,"id");auto col=t.colors[q.value("color",0)%6];
        float x=b.x+i*width,y=b.y;
        if(id==selected)d.fill({x+1,y+36,width-1,b.h-38},mix(t.recess,col,0.09f));
        d.line(x+width,y+35,x+width,y+b.h-1,t.line);
        d.dot(x+14,y+53,3,col);d.text(val(q,"name"),{x+23,y+42,width-27,23},t.text,12,true);
        double gain=q["gain"],pan=q["pan"];float k=float(std::clamp((gain+48)/60,0.,1.));
        d.round({x+13,y+75,width-26,5},t.raised,{},2);
        d.round({x+13,y+75,(width-26)*k,5},col,{},2);d.dot(x+13+(width-26)*k,y+77.5f,4,col);
        d.text(fmt(gain)+L" dB",{x+12,y+90,width-20,20},t.soft,12,true,0,true);
        d.text(pan==0?tr(L"Center",L"中央"):std::to_wstring(int(std::round(std::abs(pan)*100)))+(pan<0?L" L":L" R"),
            {x+12,y+113,width-21,20},t.muted,11);
        add({x,y+35,width,b.h-36},[&,id]{choose(id);rack=true;});
    }
    float x=b.x+b.w-145;
    d.text(tr(L"Master",L"マスター"),{x+13,b.y+43,118,23},t.text,13,true);
    meter(d,t,{x+13,b.y+76,118,42});add({x,b.y+34,144,b.h-35},[&]{choose("master");rack=true;});
}

#include "ui_detail.inc"
#include "shortcuts.inc"
void Desk::inspector(Draw& d,const Theme& t,Box b) {
    float x=b.x+16,y=b.y,w=b.w-32;
    d.round(b,t.panel,t.line,11);
    if(rack){effects(d,t,b);return;}
    d.text(tr(L"Track inspector",L"トラック情報"),{x,y+5,w-60,38},t.text,17,true);
    button(d,t,{x+w-56,y+10,56,27},tr(L"FX rack",L"FXラック"),[&]{rack=true;invalidate();});
    d.line(b.x,y+47,b.x+b.w,y+47,t.line);
    auto& q=track();
    if(q.empty()){d.text(tr(L"Select a track",L"トラックを選択"),{x,y+64,w,28},t.muted,14);return;}
    auto id=str(q,"id");auto color=t.colors[q.value("color",0)%6];
    d.round({x,y+64,34,34},mix(t.raised,color,0.18f));
    d.line(x+7,y+82,x+12,y+82,color,1.5f);d.line(x+12,y+82,x+16,y+74,color,1.5f);
    d.line(x+16,y+74,x+20,y+89,color,1.5f);d.line(x+20,y+89,x+24,y+81,color,1.5f);d.line(x+24,y+81,x+28,y+81,color,1.5f);
    d.text(val(q,"name"),{x+43,y+61,w-43,31},t.text,22,true);
    auto kind=q["kind"]=="bus"?tr(L"Bus channel",L"バスチャンネル"):id=="master"?tr(L"Master output",L"マスター出力"):
        q["instrument"].is_null()?tr(L"Built-in synthesizer",L"内蔵シンセサイザー"):L"VST3";
    d.text(kind,{x+44,y+90,w-44,19},t.muted,12);
    auto property=[&](int at,std::wstring label,std::wstring value){
        d.text(label,{x,y+at,w*0.61f,23},t.muted,12);
        d.text(value,{x+w*0.50f,y+at,w*0.50f,23},t.text,12,true,2);
    };
    if(q["kind"]=="instrument"){
        auto mode=q["instrument"].is_null()?val(q["patch"],"mode"):val(q["instrument"],"name");
        if(mode==L"fm")mode=L"FM";else if(!mode.empty())mode[0]=wchar_t(std::towupper(mode[0]));
        property(121,tr(L"Sound",L"音色"),mode);
    }else property(121,tr(L"Inserts",L"インサート"),std::to_wstring(q["inserts"].size()));
    auto dest=id=="master"?tr(L"Stereo out",L"ステレオ出力"):q["output"]=="master"?tr(L"Master",L"マスター"):val(lookup(project["tracks"],str(q,"output")),"name");
    property(151,tr(L"Output",L"出力"),dest);
    property(181,tr(L"Automation lanes",L"オートメーション"),std::to_wstring(q["automation"].size()));
    d.line(x,y+219,x+w,y+219,t.line);
    property(236,tr(L"Gain",L"ゲイン"),fmt(q.value("gain",0.0))+L" dB");
    float ratio=float(std::clamp((q.value("gain",0.0)+48)/60,0.,1.));
    d.round({x,y+269,w,7},t.raised,{},4);d.round({x,y+269,w*ratio,7},color,{},4);d.dot(x+w*ratio,y+272.5f,4.5f,color);
    add({x,y+258,w,28},[&,x,w,id]{mixTrack(id,"gain",std::round((std::clamp((mx-x)/w,0.f,1.f)*60-48)*2)/2);});
    int next=309;
    if(!q["instrument"].is_null()&&b.h>449){
        button(d,t,{x,y+291,w,31},tr(L"Resolve keyswitches",L"キースイッチを調査"),[&,id]{run("keyswitch_resolve",{{"track",id}});});next=338;
    }
    if(b.h>next+106) {
        d.line(x,y+next,x+w,y+next,t.line);
        d.text(tr(L"Audio analysis",L"音響解析"),{x,y+next+10,w,26},t.text,16,true);
        auto subtitle=tr(L"Inspect the mix from the playhead.",L"再生位置からのミックスを解析します。");
        if(metrics.contains("peakDbfs")) {
            auto a=metrics["lufsIntegrated"];
            subtitle=L"LUFS-I  "+(a.is_number()?fmt(a.get<double>()):L"−∞")+L"    /    "+fmt(metrics["peakDbfs"])+L" dBFS";
        }
        d.text(subtitle,{x,y+next+39,w,21},t.muted,12);
        int bar=transport().value("bar",1);
        button(d,t,{x,y+next+68,w,33},tr(L"Analyze two bars",L"2小節を解析"),[&,bar]{run("audio_analyze",{{"firstBar",bar},{"bars",2}});});
        next+=119;
    }
    if(b.h>next+82) {
        d.line(x,y+next,x+w,y+next,t.line);
        d.text(std::to_wstring(s.value("pluginsFound",0))+tr(L" VST3 modules detected",L" 件のVST3を検出"),
            {x,y+next+10,w,24},t.muted,12);
        button(d,t,{x,y+next+40,w,31},tr(L"Browse VST3 modules",L"VST3の一覧を表示"),[&]{run("plugin_scan");});
    }
}
void Desk::terminal(Draw& d,const Theme& t) {
    d.text(tr(L"Command workspace",L"コマンドワークスペース"),{27,79,W-56,57},t.text,38,true);
    d.text(tr(L"Enter a tool name followed by a JSON object. Run tools to see the command catalog.",
        L"ツール名の後にJSONを入力します。toolsを実行するとコマンドの一覧を表示します。"),{29,136,W-58,26},t.muted,14);
    float right=std::clamp(W*0.29f,260.f,370.f),left=W-right-72,x=44+left,y=178,height=H-236;
    d.round({27,y,left,height},t.panel,t.line,11);d.round({x,y,right,height},t.panel,t.line,11);
    if(!jsonView)d.text(tr(L"Terminal",L"ターミナル"),{43,y+4,170,35},t.text,16,true);
    d.text(tr(L"Operation history",L"操作履歴"),{x+16,y+4,right-30,40},t.text,16,true);
    d.line(x,y+47,x+right,y+47,t.line);
    d.fill(consoleView,t.recess);
    if(jsonView) {
        d.text(tr(L"MCP JSON",L"MCP JSON"),{43,y+4,170,35},t.text,16,true);
        button(d,t,{left-107,y+6,111,27},tr(L"Back to terminal",L"端末に戻る"),[&]{restoreTerminal();});
    } else {
        d.round({44,H-115,left-32,47},t.recess,t.line,8);
        d.text(L">",{49,H-108,15,30},t.accent,14,true,1,true);
        button(d,t,{left-68,H-108,74,32},tr(L"Run",L"実行"),[&]{execute();},2);
    }
    if(logs.empty())d.text(tr(L"UI, CLI and MCP calls appear here.",L"UI、CLI、MCPの操作をここに記録します。"),{x+16,y+66,right-29,24},t.muted,12);
    int lines=std::max(0,int((height-49)/47));
    historyOffset=std::clamp(historyOffset,0,std::max(0,int(logs.size())-lines));
    for(int i=0;i<lines&&i+historyOffset<int(logs.size());++i) {
        const auto& log=logs[logs.size()-1-i-historyOffset];float top=y+47+i*47;
        d.dot(x+16,top+15,3,flag(log,"ok")?t.mint:t.red);
        d.text(val(log,"name"),{x+26,top+3,right-42,23},t.text,13,true);
        auto time=val(log,"time");if(time.size()>=19)time=time.substr(11,8)+L" UTC";
        d.text(val(log,"origin")+L"  /  "+time,{x+26,top+23,right-42,20},t.muted,11,false,0,true);
        if(Box{x+2,top,right-4,46}.has(mx,my))d.line(x+6,top+6,x+6,top+39,t.accent,2);
        d.line(x+12,top+46,x+right-12,top+46,t.grid);
        add({x+2,top,right-4,46},[&,entry=log.value("entry",size_t(0)),fallback=log]{
            if(entry)run("session_audit_get",{{"entry",entry}});
            else showJson(fallback);
        });
    }
}
void Desk::footer(Draw& d,const Theme& t) {
    d.line(0,H-40,W,H-40,t.line);d.dot(29,H-20,4,ready?t.mint:t.accent);
    d.text(ready?tr(L"Local MCP ready",L"ローカルMCP接続済み"):tr(L"Connecting",L"接続中"),
        {41,H-36,139,33},t.soft,12,true);
    d.line(179,H-29,179,H-12,t.line);
    auto message=busy?tr(L"Running ",L"実行中 ")+wide(busyName):!notice.empty()?notice:white?tr(L"White mode",L"ホワイトモード"):tr(L"Black mode",L"ブラックモード");
    auto job=s.value("exportJob",obj());
    auto phase=str(job,"status");
    if(!phase.empty()&&(phase=="rendering"||phase=="queued"||phase=="writing"))
        message=tr(L"Export ",L"書き出し ")+wide(phase);
    else if(!str(transport(),"error").empty())message=val(transport(),"error");
    else if(phase=="failed")message=val(job,"error");
    else if(phase=="complete"&&notice.find(L"audio_render_start")!=std::wstring::npos)message=tr(L"WAV export complete",L"WAV書き出し完了");
    d.text(message,{190,H-36,W-565,33},t.muted,12);
    if(ready&&!cli) {
        button(d,t,{W-361,H-32,67,25},tr(L"Undo",L"元に戻す"),[&]{run("session_undo");},0,s.value("undo",0)==0);
        button(d,t,{W-285,H-32,67,25},tr(L"Redo",L"やり直す"),[&]{run("session_redo");},0,s.value("redo",0)==0);
    }
    d.text(tr(L"48 kHz / Stereo / v1.0",L"48 kHz / ステレオ / v1.0"),
        {W-206,H-36,179,33},t.muted,12,false,2,true);
}
void Desk::draw(HDC dc) {
    RECT client{};GetClientRect(h,&client);W=client.right/dpi;H=client.bottom/dpi;
    Draw d(dc,dpi,fonts);const auto t=theme();hits.clear();
    rulerHit={};pianoRuler={};pianoGrid={};pianoBounds={};splitter={};noteHits.clear();clipHits.clear();
    d.fill({0,0,W,H},t.base);nav(d,t);if(cli)terminal(d,t);else studio(d,t);footer(d,t);
    if(keyFocus&&focus>=0&&focus<int(hits.size())) {
        auto b=hits[focus].box;
        Pen line(t.accent,1.5f);line.SetDashStyle(DashStyleDash);d.g.DrawRectangle(&line,b.rect());
    }
}
void Desk::paint() {
    PAINTSTRUCT ps{};auto dc=BeginPaint(h,&ps);RECT rect{};GetClientRect(h,&rect);
    if(!paintDC)paintDC=CreateCompatibleDC(dc);
    if(!paintBits||paintSize.cx!=rect.right||paintSize.cy!=rect.bottom) {
        if(paintBits)DeleteObject(paintBits);
        paintBits=CreateCompatibleBitmap(dc,rect.right,rect.bottom);paintSize={rect.right,rect.bottom};
    }
    if(paintDC&&paintBits) {
        auto old=SelectObject(paintDC,paintBits);draw(paintDC);BitBlt(dc,0,0,rect.right,rect.bottom,paintDC,0,0,SRCCOPY);
        SelectObject(paintDC,old);
    } else draw(dc);
    EndPaint(h,&ps);
}
void Desk::capture() {
    if(!capturePath)return;KillTimer(h,2);
    RECT rect{};GetClientRect(h,&rect);
    auto window=GetDC(h);auto mem=CreateCompatibleDC(window);auto handle=CreateCompatibleBitmap(window,rect.right,rect.bottom);
    auto old=SelectObject(mem,handle);draw(mem);
    if(cli) {
        auto child=[&](HWND wnd,Box b){POINT orig{};SetViewportOrgEx(mem,int(b.x*dpi),int(b.y*dpi),&orig);
            SendMessageW(wnd,WM_PRINTCLIENT,WPARAM(mem),PRF_CLIENT);SetViewportOrgEx(mem,orig.x,orig.y,nullptr);};
        child(output,consoleView);child(input,consoleInput);
    }
    SelectObject(mem,old);Bitmap img(handle,nullptr);
    CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
    img.Save(capturePath->c_str(),&png,nullptr);DeleteObject(handle);DeleteDC(mem);ReleaseDC(h,window);DestroyWindow(h);
}
LRESULT CALLBACK Desk::windowProc(HWND h,UINT m,WPARAM a,LPARAM b) {
    if(m==WM_NCCREATE) {
        auto desk=static_cast<Desk*>(reinterpret_cast<CREATESTRUCTW*>(b)->lpCreateParams);
        desk->h=h;SetWindowLongPtrW(h,GWLP_USERDATA,LONG_PTR(desk));
    }
    auto desk=reinterpret_cast<Desk*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(desk)try{return desk->process(m,a,b);}catch(const std::exception& e){desk->notice=wide(e.what());}
    return DefWindowProcW(h,m,a,b);
}
LRESULT CALLBACK Desk::inputProc(HWND h,UINT m,WPARAM a,LPARAM b) {
    auto desk=reinterpret_cast<Desk*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(m==WM_KEYDOWN&&a==VK_RETURN){desk->execute();return 0;}
    if(m==WM_CHAR&&a==VK_RETURN)return 0;
    if(m==WM_KEYDOWN&&a==VK_ESCAPE){SetFocus(desk->h);return 0;}
    if(m==WM_KEYDOWN&&a==VK_TAB&&(GetKeyState(VK_CONTROL)&0x8000)){desk->setCli(false);return 0;}
    return CallWindowProcW(desk->oldInput,h,m,a,b);
}
Desk::Desk(const std::vector<std::wstring>& args) {
    if(args.size()>=2&&args[0]==L"--ui-capture"){
        capturePath=args[1];cli=args.size()>2&&args[2]==L"cli";
        roll=args.size()>2&&args[2]==L"piano";rack=args.size()>2&&args[2]==L"fx";
        if(cli&&args.size()>3)captureCommand=args[3];
    }
    else if(args.size()==1)startFile=args.front();
    WNDCLASSW c{};c.hInstance=GetModuleHandleW(nullptr);c.lpfnWndProc=windowProc;
    c.style=CS_DBLCLKS;c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hIcon=LoadIconW(c.hInstance,MAKEINTRESOURCEW(1));c.lpszClassName=L"TBDA.Audio.Workspace";
    RegisterClassW(&c);
    RECT screen{};SystemParametersInfoW(SPI_GETWORKAREA,0,&screen,0);
    int w=capturePath?1390:std::min(1390L,screen.right-screen.left-24),height=capturePath?920:std::min(920L,screen.bottom-screen.top-28);
    h=CreateWindowW(c.lpszClassName,L"TBDA — The Best DAW for AI",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
        capturePath?0:screen.left+(screen.right-screen.left-w)/2,capturePath?0:screen.top+(screen.bottom-screen.top-height)/2,
        w,height,nullptr,nullptr,c.hInstance,this);
    require(h,"Cannot open the TBDA window");ShowWindow(h,SW_SHOWNORMAL);layout();UpdateWindow(h);
}
LRESULT Desk::process(UINT m,WPARAM a,LPARAM b) {
    switch(m) {
        case WM_CREATE:
            dpi=GetDpiForWindow(h)/96.0f;
            input=CreateWindowW(L"EDIT",L"",WS_CHILD|WS_TABSTOP|ES_AUTOHSCROLL,0,0,0,0,h,nullptr,nullptr,nullptr);
            output=CreateWindowW(L"EDIT",L"",WS_CHILD|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY|WS_VSCROLL,0,0,0,0,h,nullptr,nullptr,nullptr);
            if(!input||!output)return -1;
            SetWindowLongPtrW(input,GWLP_USERDATA,LONG_PTR(this));oldInput=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(input,GWLP_WNDPROC,LONG_PTR(inputProc)));
            SendMessageW(input,EM_LIMITTEXT,2*1024*1024,0);SendMessageW(output,EM_LIMITTEXT,120000,0);
            SendMessageW(output,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(5,5));adjustFont();colors();SetTimer(h,1,375,nullptr);
            if(cli)append(L"TBDA   |   tools  /  session_status  /  clear");
            return 0;
        case WM_PAINT:paint();return 0;
        case WM_ERASEBKGND:return 1;
        case WM_SIZE:W=LOWORD(b)/dpi;H=HIWORD(b)/dpi;layout();invalidate();return 0;
        case WM_DPICHANGED: {
            dpi=HIWORD(a)/96.f;auto rect=reinterpret_cast<RECT*>(b);
            SetWindowPos(h,nullptr,rect->left,rect->top,rect->right-rect->left,rect->bottom-rect->top,SWP_NOZORDER|SWP_NOACTIVATE);
            adjustFont();layout();invalidate();return 0;
        }
        case WM_GETMINMAXINFO:reinterpret_cast<MINMAXINFO*>(b)->ptMinTrackSize={long(1030*dpi),long(696*dpi)};return 0;
        case WM_TIMER:if(a==1)poll();else if(a==2)capture();return 0;
        case Reply:{std::unique_ptr<Result> res(reinterpret_cast<Result*>(b));complete(*res);return 0;}
        case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:{
            auto t=theme();SetTextColor(HDC(a),rgb(t.text));SetBkColor(HDC(a),rgb(t.recess));return LRESULT(edit);
        }
        case WM_MOUSEMOVE: {
            mx=GET_X_LPARAM(b)/dpi;my=GET_Y_LPARAM(b)/dpi;
            if(scrub){pendingSeek=rulerTick(mx,pianoScrub);invalidate();return 0;}
            if(resizeRoll){pianoHeight=dragHeight+dragY-my;invalidate();return 0;}
            if(noteDrag||clipDrag){invalidate();return 0;}
            TRACKMOUSEEVENT t{sizeof t,TME_LEAVE,h,0};TrackMouseEvent(&t);
            int next=-1;for(int i=int(hits.size())-1;i>=0;--i)if(hits[i].box.has(mx,my)){next=i;break;}
            if(next!=hovered){hovered=next;invalidate();}return 0;
        }
        case WM_MOUSELEAVE:mx=my=-1;hovered=-1;invalidate();return 0;
        case WM_LBUTTONDOWN: {
            mx=GET_X_LPARAM(b)/dpi;my=GET_Y_LPARAM(b)/dpi;SetFocus(h);
            if(rulerHit.has(mx,my)||pianoRuler.has(mx,my)) {
                scrub=true;pianoScrub=pianoRuler.has(mx,my);pendingSeek=rulerTick(mx,pianoScrub);SetCapture(h);invalidate();return 0;
            }
            if(splitter.has(mx,my)) {
                resizeRoll=true;dragHeight=pianoHeight;dragY=my;SetCapture(h);return 0;
            }
            if(pianoGrid.has(mx,my)) {
                chosenNote=-1;
                for(auto i=noteHits.rbegin();i!=noteHits.rend();++i)if(i->box.has(mx,my)) {
                    chosenNote=i->index;noteDrag=*i;resizeNote=mx>i->box.x+i->box.w-std::min(7.f,i->box.w/3);
                    dragX=mx;dragY=my;SetCapture(h);break;
                }
                invalidate();return 0;
            }
            for(auto i=clipHits.rbegin();i!=clipHits.rend();++i)if(i->box.has(mx,my)) {
                clipDrag=*i;dragX=mx;SetCapture(h);return 0;
            }
            break;
        }
        case WM_LBUTTONDBLCLK: {
            mx=GET_X_LPARAM(b)/dpi;my=GET_Y_LPARAM(b)/dpi;
            if(pianoGrid.has(mx,my)&&chosenNote<0) {
                auto at=std::clamp(rollTick(mx),pianoOffset,pianoOffset+pianoLength-1);
                auto k=pianoHigh-int((my-pianoGrid.y)/pianoGrid.h*(pianoHigh-pianoLow+1))-pianoShift;
                noteCommand("add",{{"tick",at},{"length",std::min<Tick>(PPQ/4,pianoOffset+pianoLength-at)},
                    {"key",std::clamp(k,0,127)},{"velocity",96}});return 0;
            }
            break;
        }
        case WM_CAPTURECHANGED:
            if(scrub||resizeRoll||noteDrag||clipDrag){scrub=false;resizeRoll=false;noteDrag.reset();clipDrag.reset();pendingSeek=-1;invalidate();}
            return 0;
        case WM_LBUTTONUP:
            mx=GET_X_LPARAM(b)/dpi;my=GET_Y_LPARAM(b)/dpi;SetFocus(h);keyFocus=false;
            if(scrub) {auto tick=rulerTick(mx,pianoScrub);scrub=false;ReleaseCapture();seek(tick);return 0;}
            if(resizeRoll){resizeRoll=false;ReleaseCapture();invalidate();return 0;}
            if(noteDrag) {
                auto note=*noteDrag;noteDrag.reset();ReleaseCapture();
                if(std::abs(mx-dragX)+std::abs(my-dragY)>3) {
                    Tick delta=std::llround((pianoTo-pianoFrom)*double(mx-dragX)/pianoGrid.w);
                    if(resizeNote) {
                        auto maxLength=std::max<Tick>(1,pianoOffset+pianoLength-note.tick);
                        noteCommand("update",{{"length",std::clamp(snapNote(note.tick+note.length+delta)-note.tick,Tick(1),maxLength)}},note.index);
                    } else {
                        float row=pianoGrid.h/(pianoHigh-pianoLow+1);
                        auto at=std::clamp(snapNote(note.tick+delta),pianoOffset,std::max(pianoOffset,pianoOffset+pianoLength-note.length));
                        auto length=std::min(note.length,pianoOffset+pianoLength-at);
                        auto k=std::clamp(note.key+int(std::round((dragY-my)/row)),0,127);
                        noteCommand("update",{{"tick",at},{"length",length},{"key",k}},note.index);
                    }
                }
                invalidate();return 0;
            }
            if(clipDrag) {
                auto item=*clipDrag;clipDrag.reset();ReleaseCapture();
                if(std::abs(mx-dragX)>4&&rulerHit.w>0) {
                    Tick delta=std::llround((rulerTo-rulerFrom)*double(mx-dragX)/rulerHit.w);
                    auto at=snapTime(std::clamp(item.tick+delta,Tick(0),MaxTick));
                    if(at!=item.tick)run("clip_edit",{{"clip",item.id},{"values",{{"tick",at}}}});
                } else selectClip(item.track,item.id);
                invalidate();return 0;
            }
            for(auto i=hits.rbegin();i!=hits.rend();++i)if(i->box.has(mx,my)){auto f=i->go;f();break;}
            invalidate();return 0;
        case WM_MOUSEWHEEL: {
            int k=GET_WHEEL_DELTA_WPARAM(a)>0?-1:1;
            POINT pt{GET_X_LPARAM(b),GET_Y_LPARAM(b)};ScreenToClient(h,&pt);
            if(roll&&pianoBounds.has(pt.x/dpi,pt.y/dpi)) {
                auto keys=GET_KEYSTATE_WPARAM(a);
                if(keys&MK_CONTROL)zoomPiano(k<0);
                else if(keys&MK_SHIFT)pianoScroll=std::clamp<Tick>(pianoScroll+k*PPQ,0,std::max<Tick>(0,pianoLength-pianoLength/zoom));
                else pitchScroll=std::clamp(pitchScroll-k*3,-110,110);
            }
            else if(rack&&!cli&&pt.x/dpi>W-300)rackScroll=std::max(0,rackScroll+k);
            else if(cli)historyOffset=std::max(0,historyOffset+k);
            else if(GET_KEYSTATE_WPARAM(a)&MK_CONTROL)bars=std::clamp(k>0?bars*2:bars/2,2,64);
            else if(GET_KEYSTATE_WPARAM(a)&MK_SHIFT)firstBar=std::clamp(firstBar+k*4,1,65500);
            else firstTrack=std::max(0,firstTrack+k);
            invalidate();return 0;
        }
        case WM_KEYDOWN: {
            bool ctrl=GetKeyState(VK_CONTROL)&0x8000,shift=GetKeyState(VK_SHIFT)&0x8000;
            if(ctrl&&a==VK_TAB){setCli(!cli);return 0;}
            if(a==VK_F1){showShortcuts();return 0;}
            if(ctrl&&a=='S'){if(shift)dialog(Save);else saveCurrent();return 0;}
            if(ctrl&&a=='O'){if(replaceOK())dialog(Open);return 0;}
            if(ctrl&&a=='Z'){run(shift?"session_redo":"session_undo");return 0;}
            if(ctrl&&a=='Y'){run("session_redo");return 0;}
            if(!cli&&ready) {
                bool repeat=(b&(1LL<<30))!=0;
                if(a==VK_SPACE){if(!repeat)play();return 0;}
                if(ctrl&&a=='D'&&!clip.empty()){if(!repeat)run("clip_duplicate",{{"clip",clip}});return 0;}
                if(!ctrl&&a=='G'){if(!repeat)run("settings_set",{{"snapEnabled",!snapEnabled}});return 0;}
                if(!ctrl&&a=='Q'&&!clip.empty()){
                    if(!repeat)run("clip_transform",{{"clip",clip},{"operation","quantize"},{"grid",snapGrid}});
                    return 0;
                }
                if(!ctrl&&(a=='M'||a=='S')&&!track().empty()){
                    if(!repeat){auto key=a=='M'?"mute":"solo";if(selected!="master"||a=='M')toggleTrack(selected,key);}
                    return 0;
                }
                if(a==VK_END){seek(s.value("endTick",Tick(0)));return 0;}
                if(a==VK_OEM_4||a==VK_OEM_6){
                    Clock clock(project);auto bar=transport().value("bar",1)+(a==VK_OEM_4?-1:1);
                    seek(clock.bar(std::max(1,bar)));return 0;
                }
            }
            if(a==VK_DELETE&&!cli&&roll&&chosenNote>=0){noteCommand("remove",obj(),chosenNote);chosenNote=-1;return 0;}
            if(a==VK_HOME&&!cli){firstBar=1;run("transport_seek",{{"bar",1}});return 0;}
            if((a==VK_LEFT||a==VK_RIGHT)&&!cli){firstBar=std::clamp(firstBar+(a==VK_RIGHT?4:-4),1,65500);invalidate();return 0;}
            if(a==VK_TAB&&!hits.empty()) {
                keyFocus=true;focus=shift?(focus<=0?int(hits.size())-1:focus-1):(focus+1)%int(hits.size());invalidate();return 0;
            }
            if(a==VK_RETURN&&keyFocus&&focus>=0&&focus<int(hits.size())) {
                auto item=hits[focus];mx=item.box.x+item.box.w/2;my=item.box.y+item.box.h/2;item.go();return 0;
            }
            break;
        }
        case WM_CLOSE:
            if(busy){closeAfter=true;return 0;}
            if(playing()){closeAfter=true;run("transport_stop");return 0;}
            DestroyWindow(h);return 0;
        case WM_DESTROY:
            KillTimer(h,1);KillTimer(h,2);if(font)DeleteObject(font);if(edit)DeleteObject(edit);if(paintBits)DeleteObject(paintBits);if(paintDC)DeleteDC(paintDC);PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(h,m,a,b);
}
}
int desktop(const std::vector<std::wstring>& args) {
    GdiplusStartupInput options;ULONG_PTR cookie=0;
    require(GdiplusStartup(&cookie,&options,nullptr)==Ok,"Cannot initialize Windows graphics");
    int code;
    try{Desk window(args);code=window.loop();}catch(...){GdiplusShutdown(cookie);throw;}
    GdiplusShutdown(cookie);return code;
}
}
