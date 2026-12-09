#include <windows.h>
#include <commdlg.h>
#include <windowsx.h>
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstnoteexpression.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include <array>
#include <algorithm>
#include <cstring>
#include <vector>
#include <utility>
#include <functional>
using namespace Steinberg;
using namespace Steinberg::Vst;
namespace {
const TUID Sound = INLINE_UID(0x54534658,0x12345678,0x10203040,0x55667788);
const TUID Effect = INLINE_UID(0x54534659,0x12345678,0x10203040,0x55667788);
bool same(const char* a,const char* b){return std::memcmp(a,b,16)==0;}
void text(String128 t,const char16_t* value){while((*t++=*value++)){}}
class View final : public IPlugView {
    uint32 refs=1;
    HWND child=nullptr;
    std::function<void(double)> edit;
    bool fileLoaded=false;
    static LRESULT CALLBACK window(HWND w,UINT m,WPARAM a,LPARAM b) {
        if(m==WM_NCCREATE)SetWindowLongPtrW(w,GWLP_USERDATA,LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(b)->lpCreateParams));
        auto v=reinterpret_cast<View*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(!v)return DefWindowProcW(w,m,a,b);
        if(m==WM_LBUTTONUP) {
            if(GET_Y_LPARAM(b)>90) {
                wchar_t file[8192]{};
                OPENFILENAMEW box{};box.lStructSize=sizeof box;box.hwndOwner=GetAncestor(w,GA_ROOT);
                box.lpstrFile=file;box.nMaxFile=DWORD(std::size(file));box.lpstrFilter=L"All files\0*.*\0";
                box.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
                if(GetOpenFileNameW(&box)){v->fileLoaded=true;v->edit(0.77);}
            } else v->edit(0.66);
            InvalidateRect(w,nullptr,TRUE);return 0;
        }
        auto draw=[&](HDC dc) {
            RECT r{0,0,320,180};auto brush=CreateSolidBrush(RGB(28,67,106));FillRect(dc,&r,brush);DeleteObject(brush);
            SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(245,245,250));
            TextOutW(dc,35,38,L"Change gain",11);
            auto label=v->fileLoaded?L"File loaded":L"Open file";
            TextOutW(dc,35,117,label,int(wcslen(label)));
        };
        if(m==WM_PRINT||m==WM_PRINTCLIENT) {
            // Simulate a view that paints blank through the host's PrintWindow but
            // can render into a DC when its client HWND is addressed directly.
            if(m==WM_PRINTCLIENT&&b==(PRF_CLIENT|PRF_ERASEBKGND))draw(HDC(a));
            else {RECT r{};GetClientRect(w,&r);FillRect(HDC(a),&r,HBRUSH(GetStockObject(WHITE_BRUSH)));}
            return 0;
        }
        if(m==WM_PAINT){
            PAINTSTRUCT ps{};auto dc=BeginPaint(w,&ps);
            FillRect(dc,&ps.rcPaint,HBRUSH(GetStockObject(WHITE_BRUSH)));
            EndPaint(w,&ps);return 0;
        }
        return DefWindowProcW(w,m,a,b);
    }
public:
    explicit View(std::function<void(double)> f):edit(std::move(f)){}
    tresult PLUGIN_API queryInterface(const TUID id,void** out)override {
        *out=nullptr;if(!same(id,IPlugView_iid)&&!same(id,FUnknown_iid))return kNoInterface;
        *out=this;addRef();return kResultOk;
    }
    uint32 PLUGIN_API addRef()override{return ++refs;}
    uint32 PLUGIN_API release()override{auto n=--refs;if(!n)delete this;return n;}
    tresult PLUGIN_API isPlatformTypeSupported(FIDString id)override{return std::strcmp(id,kPlatformTypeHWND)==0?kResultOk:kResultFalse;}
    tresult PLUGIN_API attached(void* parent,FIDString)override {
        WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"TBDA.Fixture.NativeView";wc.lpfnWndProc=window;
        RegisterClassW(&wc);child=CreateWindowW(wc.lpszClassName,L"",WS_CHILD|WS_VISIBLE,0,0,320,180,HWND(parent),
            nullptr,wc.hInstance,this);return child?kResultOk:kResultFalse;
    }
    tresult PLUGIN_API removed()override{if(child)DestroyWindow(child);child=nullptr;return kResultOk;}
    tresult PLUGIN_API onWheel(float)override{return kResultOk;}
    tresult PLUGIN_API onKeyDown(char16,int16,int16)override{return kResultOk;}
    tresult PLUGIN_API onKeyUp(char16,int16,int16)override{return kResultOk;}
    tresult PLUGIN_API getSize(ViewRect* r)override{*r=ViewRect(0,0,320,180);return kResultOk;}
    tresult PLUGIN_API onSize(ViewRect*)override{return kResultOk;}
    tresult PLUGIN_API onFocus(TBool)override{return kResultOk;}
    tresult PLUGIN_API setFrame(IPlugFrame*)override{return kResultOk;}
    tresult PLUGIN_API canResize()override{return kResultFalse;}
    tresult PLUGIN_API checkSizeConstraint(ViewRect*)override{return kResultOk;}
};
class Fixture final : public IComponent,public IAudioProcessor,public IEditController,public IKeyswitchController {
    uint32 refs=1;
    bool instrument,held=false;
    IComponentHandler* handler=nullptr;
    double gain=0.5,crash=0;
    int key=60,articulation=0;
    constexpr static unsigned Latency=37;
    std::array<std::array<float,Latency>,2> delays{};
    unsigned index=0;
    size_t warmSamples=0;
public:
    explicit Fixture(bool synth):instrument(synth){}
    tresult PLUGIN_API queryInterface(const TUID id,void** v)override {
        *v=nullptr;
        if(same(id,FUnknown_iid)||same(id,IComponent_iid))*v=static_cast<IComponent*>(this);
        if(same(id,IAudioProcessor_iid))*v=static_cast<IAudioProcessor*>(this);
        if(same(id,IEditController_iid))*v=static_cast<IEditController*>(this);
        if(instrument&&same(id,IKeyswitchController_iid))*v=static_cast<IKeyswitchController*>(this);
        if(*v){addRef();return kResultOk;}return kNoInterface;
    }
    uint32 PLUGIN_API addRef()override{return ++refs;}
    uint32 PLUGIN_API release()override{auto n=--refs;if(!n)delete this;return n;}
    tresult PLUGIN_API initialize(FUnknown*)override{return kResultOk;}
    tresult PLUGIN_API terminate()override{return kResultOk;}
    tresult PLUGIN_API getControllerClassId(TUID)override{return kResultFalse;}
    tresult PLUGIN_API setIoMode(IoMode)override{return kResultOk;}
    int32 PLUGIN_API getBusCount(MediaType m,BusDirection d)override {
        if(m==kEvent)return instrument&&d==kInput?1:0;
        return d==kInput&&instrument?0:1;
    }
    tresult PLUGIN_API getBusInfo(MediaType m,BusDirection d,int32 i,BusInfo& x)override {
        if(i!=0||!getBusCount(m,d))return kResultFalse;
        x={};x.mediaType=m;x.direction=d;x.channelCount=m==kAudio?2:16;x.busType=kMain;x.flags=BusInfo::kDefaultActive;
        text(x.name,u"Main");return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&,RoutingInfo&)override{return kNotImplemented;}
    tresult PLUGIN_API activateBus(MediaType,BusDirection,int32,TBool)override{return kResultOk;}
    tresult PLUGIN_API setActive(TBool on)override{if(on){delays={};index=0;held=false;articulation=0;warmSamples=0;}return kResultOk;}
    tresult PLUGIN_API setState(IBStream* s)override {
        std::array<double,2> x{};int32 n=0;
        if(s->read(x.data(),sizeof x,&n)==kResultOk&&n==sizeof x){gain=x[0];crash=x[1];return kResultOk;}
        return kResultFalse;
    }
    tresult PLUGIN_API getState(IBStream* s)override {std::array x{gain,crash};return s->write(x.data(),sizeof x,nullptr);}
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement*,int32,SpeakerArrangement*,int32)override{return kResultOk;}
    tresult PLUGIN_API getBusArrangement(BusDirection,int32,SpeakerArrangement& s)override {s=SpeakerArr::kStereo;return kResultOk;}
    tresult PLUGIN_API canProcessSampleSize(int32 s)override{return s==kSample32?kResultOk:kResultFalse;}
    uint32 PLUGIN_API getLatencySamples()override{return Latency;}
    tresult PLUGIN_API setupProcessing(ProcessSetup&)override{return kResultOk;}
    tresult PLUGIN_API setProcessing(TBool)override{return kResultOk;}
    tresult PLUGIN_API process(ProcessData& p)override {
        std::array<std::vector<std::pair<int,double>>,2> updates;
        if(p.inputParameterChanges)for(int i=0;i<p.inputParameterChanges->getParameterCount();++i) {
            auto* q=p.inputParameterChanges->getParameterData(i);
            int idx=q->getParameterId()==7?0:1;
            for(int j=0;j<q->getPointCount();++j) {
                int32 off;double v;
                if(q->getPoint(j,off,v)==kResultOk)updates[idx].push_back({off,v});
            }
        }
        std::array<size_t,2> point{};int event=0;int count=p.inputEvents?p.inputEvents->getEventCount():0;
        for(int s=0;s<p.numSamples;++s) {
            for(int k=0;k<2;++k)while(point[k]<updates[k].size()&&updates[k][point[k]].first<=s){
                double v=updates[k][point[k]++].second;if(k==0)gain=v;else crash=v;
            }
            if(crash>0.99)TerminateProcess(GetCurrentProcess(),33);
            if(crash>0.49&&crash<0.51)Sleep(45000);
            Event e{};
            while(event<count&&p.inputEvents->getEvent(event,e)==kResultOk&&e.sampleOffset<=s) {
                ++event;
                if(e.type==Event::kNoteOnEvent&&(!instrument||warmSamples>=48000)) {
                    if(e.noteOn.pitch==24||e.noteOn.pitch==26)articulation=e.noteOn.pitch==24?1:2;
                    else {key=e.noteOn.pitch;held=true;}
                }
                if(e.type==Event::kNoteOffEvent&&e.noteOff.pitch==key)held=false;
            }
            for(int ch=0;ch<2;++ch) {
                float in=instrument?(held?0.16f+0.07f*articulation:0.f):p.inputs[0].channelBuffers32[ch][s];
                p.outputs[0].channelBuffers32[ch][s]=delays[ch][index];delays[ch][index]=float(in*gain);
            }
            index=(index+1)%Latency;++warmSamples;
        }
        p.outputs[0].silenceFlags=0;return kResultOk;
    }
    uint32 PLUGIN_API getTailSamples()override{return Latency;}
    tresult PLUGIN_API setComponentState(IBStream* s)override{return setState(s);}
    int32 PLUGIN_API getParameterCount()override{return 2;}
    tresult PLUGIN_API getParameterInfo(int32 i,ParameterInfo& p)override {
        if(i<0||i>1)return kResultFalse;
        p={};p.id=7+i;p.flags=ParameterInfo::kCanAutomate;p.defaultNormalizedValue=i?0:0.5;
        text(p.title,i?u"Terminate worker":u"Fixture gain");return kResultOk;
    }
    tresult PLUGIN_API getParamStringByValue(ParamID,ParamValue v,String128 s)override {text(s,v>0.5?u"High":u"Low");return kResultOk;}
    tresult PLUGIN_API getParamValueByString(ParamID,TChar*,ParamValue&)override{return kNotImplemented;}
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID,ParamValue v)override{return v;}
    ParamValue PLUGIN_API plainParamToNormalized(ParamID,ParamValue v)override{return v;}
    ParamValue PLUGIN_API getParamNormalized(ParamID id)override{return id==7?gain:crash;}
    tresult PLUGIN_API setParamNormalized(ParamID id,ParamValue v)override {if(id==7)gain=v;else crash=v;return kResultOk;}
    tresult PLUGIN_API setComponentHandler(IComponentHandler* h)override{handler=h;return kResultOk;}
    IPlugView* PLUGIN_API createView(FIDString)override{return new View([this](double v){gain=v;if(handler)handler->performEdit(7,v);});}
    int32 PLUGIN_API getKeyswitchCount(int32 bus,int16 channel)override {return bus==0&&channel==0?2:0;}
    tresult PLUGIN_API getKeyswitchInfo(int32 bus,int16 channel,int32 i,KeyswitchInfo& k)override {
        if(i<0||i>=getKeyswitchCount(bus,channel))return kResultFalse;
        k={};k.keyswitchMin=k.keyswitchMax=i==0?24:26;k.keyRemapped=-1;k.unitId=-1;
        text(k.title,i==0?u"Legato":u"Pizzicato");text(k.shortTitle,i==0?u"Leg":u"Pizz");return kResultOk;
    }
};
class Factory final:public IPluginFactory {
public:
    tresult PLUGIN_API queryInterface(const TUID i,void** v)override {
        *v=same(i,FUnknown_iid)||same(i,IPluginFactory_iid)?this:nullptr;return *v?kResultOk:kNoInterface;
    }
    uint32 PLUGIN_API addRef()override{return 2;}
    uint32 PLUGIN_API release()override{return 1;}
    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* p)override {
        *p=PFactoryInfo("TBDA test fixture","https://example.com","",0);return kResultOk;
    }
    int32 PLUGIN_API countClasses()override{return 2;}
    tresult PLUGIN_API getClassInfo(int32 i,PClassInfo* p)override {
        if(i<0||i>1)return kResultFalse;
        *p=PClassInfo(i==0?Sound:Effect,PClassInfo::kManyInstances,kVstAudioEffectClass,i==0?"Fixture Instrument":"Fixture Effect");return kResultOk;
    }
    tresult PLUGIN_API createInstance(FIDString id,FIDString iid,void** out)override {
        if(!same(id,Sound)&&!same(id,Effect))return kResultFalse;
        auto p=new Fixture(same(id,Sound));auto r=p->queryInterface(iid,out);p->release();return r;
    }
};
Factory factory;
}
extern "C" __declspec(dllexport) IPluginFactory* PLUGIN_API GetPluginFactory(){return &factory;}
