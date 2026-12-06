#include "vst.hpp"
#include "vst_editor.hpp"
#include <list>
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstnoteexpression.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include <objbase.h>
#include <psapi.h>
#include <variant>
namespace te {
namespace vst_host {
using namespace Steinberg;
using namespace Steinberg::Vst;
constexpr int Block=int(PlaybackBlock);
constexpr size_t MaxState=12*1024*1024;
bool eq(const TUID a,const TUID b){return std::memcmp(a,b,16)==0;}
template<class T> struct Ref {
    T* p=nullptr;
    ~Ref(){if(p)p->release();}
    T* operator->()const{return p;}
    explicit operator bool()const{return p;}
    Ref()=default;Ref(const Ref&)=delete;Ref& operator=(const Ref&)=delete;
    void from(FUnknown* obj,const TUID i){if(obj)obj->queryInterface(i,reinterpret_cast<void**>(&p));}
};
#define STACK_REF \
    uint32 PLUGIN_API addRef() override {return 2;} \
    uint32 PLUGIN_API release() override {return 1;}
#define SIMPLE_QUERY(T) \
    tresult PLUGIN_API queryInterface(const TUID i,void** out) override { \
        *out=nullptr; \
        if(!eq(i,T##_iid)&&!eq(i,FUnknown_iid))return kNoInterface; \
        *out=static_cast<T*>(this);addRef();return kResultOk; }
struct Memory:IBStream {
    std::string bytes;
    size_t cursor=0;
    explicit Memory(std::string b={}):bytes(std::move(b)){}
    STACK_REF
    SIMPLE_QUERY(IBStream)
    tresult PLUGIN_API read(void* buffer,int32 n,int32* got) override {
        if(n<0)return kInvalidArgument;
        auto size=std::min(size_t(n),cursor<bytes.size()?bytes.size()-cursor:0);
        if(size)std::memcpy(buffer,bytes.data()+cursor,size);
        cursor+=size;if(got)*got=int32(size);return size||!n?kResultOk:kResultFalse;
    }
    tresult PLUGIN_API write(void* buffer,int32 n,int32* got) override {
        if(n<0||cursor+size_t(n)>MaxState)return kInvalidArgument;
        if(cursor+size_t(n)>bytes.size())bytes.resize(cursor+n);
        if(n)std::memcpy(bytes.data()+cursor,buffer,n);
        cursor+=n;if(got)*got=n;return kResultOk;
    }
    tresult PLUGIN_API seek(int64 offset,int32 mode,int64* newPos) override {
        int64 base=mode==kIBSeekCur?cursor:mode==kIBSeekEnd?bytes.size():0;
        if(offset<-base||offset>int64(MaxState)-base)return kInvalidArgument;
        cursor=size_t(base+offset);if(newPos)*newPos=cursor;return kResultOk;
    }
    tresult PLUGIN_API tell(int64* pos) override {if(!pos)return kInvalidArgument;*pos=cursor;return kResultOk;}
};
struct Attr:IAttributeList {
    using Value=std::variant<int64,double,std::basic_string<TChar>,std::vector<char>>;
    std::map<std::string,Value> values;
    uint32 refs=1;
    SIMPLE_QUERY(IAttributeList)
    uint32 PLUGIN_API addRef()override{return ++refs;}
    uint32 PLUGIN_API release()override{auto r=--refs;if(!r)delete this;return r;}
    template<class T> T* get(AttrID id){auto i=values.find(id);return i==values.end()?nullptr:std::get_if<T>(&i->second);}
    tresult PLUGIN_API setInt(AttrID i,int64 v)override{values[i]=v;return kResultOk;}
    tresult PLUGIN_API getInt(AttrID i,int64& v)override{auto p=get<int64>(i);if(!p)return kResultFalse;v=*p;return kResultOk;}
    tresult PLUGIN_API setFloat(AttrID i,double v)override{values[i]=v;return kResultOk;}
    tresult PLUGIN_API getFloat(AttrID i,double& v)override{auto p=get<double>(i);if(!p)return kResultFalse;v=*p;return kResultOk;}
    tresult PLUGIN_API setString(AttrID i,const TChar* v)override{values[i]=std::basic_string<TChar>(v);return kResultOk;}
    tresult PLUGIN_API getString(AttrID i,TChar* v,uint32 bytes)override {
        auto p=get<std::basic_string<TChar>>(i);if(!p||bytes<sizeof(TChar))return kResultFalse;
        auto n=std::min<size_t>(p->size(),bytes/sizeof(TChar)-1);std::copy_n(p->data(),n,v);v[n]=0;return kResultOk;
    }
    tresult PLUGIN_API setBinary(AttrID i,const void* v,uint32 size)override {
        if(size>MaxState)return kInvalidArgument;
        auto c=static_cast<const char*>(v);values[i]=size?std::vector<char>(c,c+size):std::vector<char>{};return kResultOk;
    }
    tresult PLUGIN_API getBinary(AttrID i,const void*& v,uint32& size)override {
        auto p=get<std::vector<char>>(i);if(!p)return kResultFalse;v=p->data();size=uint32(p->size());return kResultOk;
    }
};
struct Msg:IMessage {
    uint32 refs=1;std::string id;Attr* attr=new Attr;
    ~Msg(){attr->release();}
    SIMPLE_QUERY(IMessage)
    uint32 PLUGIN_API addRef()override{return ++refs;}
    uint32 PLUGIN_API release()override{auto r=--refs;if(!r)delete this;return r;}
    FIDString PLUGIN_API getMessageID()override{return id.c_str();}
    void PLUGIN_API setMessageID(FIDString x)override{id=x?x:"";}
    IAttributeList* PLUGIN_API getAttributes()override{return attr;}
};
struct Host:IHostApplication,IComponentHandler {
    std::map<ParamID,ParamValue> guiEdits;
    STACK_REF
    tresult PLUGIN_API queryInterface(const TUID i,void** out)override {
        *out=nullptr;
        if(eq(i,IHostApplication_iid)||eq(i,FUnknown_iid))*out=static_cast<IHostApplication*>(this);
        if(eq(i,IComponentHandler_iid))*out=static_cast<IComponentHandler*>(this);
        return *out?kResultOk:kNoInterface;
    }
    tresult PLUGIN_API getName(String128 result)override {
        constexpr char16_t id[]=u"TBDA";std::copy(std::begin(id),std::end(id),result);return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID cls,TUID i,void** out)override {
        *out=nullptr;
        if(eq(cls,IMessage_iid)&&eq(i,IMessage_iid))*out=static_cast<IMessage*>(new Msg);
        if(eq(cls,IAttributeList_iid)&&eq(i,IAttributeList_iid))*out=static_cast<IAttributeList*>(new Attr);
        return *out?kResultOk:kNoInterface;
    }
    tresult PLUGIN_API beginEdit(ParamID)override{return kResultOk;}
    tresult PLUGIN_API performEdit(ParamID id,ParamValue value)override{if(std::isfinite(value))guiEdits[id]=std::clamp(value,0.,1.);return kResultOk;}
    tresult PLUGIN_API endEdit(ParamID)override{return kResultOk;}
    tresult PLUGIN_API restartComponent(int32)override{return kResultOk;}
};
struct EventList:IEventList {
    std::vector<Event> data;
    STACK_REF
    SIMPLE_QUERY(IEventList)
    int32 PLUGIN_API getEventCount()override{return int32(data.size());}
    tresult PLUGIN_API getEvent(int32 i,Event& e)override{if(i<0||size_t(i)>=data.size())return kResultFalse;e=data[i];return kResultOk;}
    tresult PLUGIN_API addEvent(Event& e)override{data.push_back(e);return kResultOk;}
};
struct Queue:IParamValueQueue {
    ParamID id;std::vector<std::pair<int32,ParamValue>> data;
    explicit Queue(ParamID p):id(p){}
    STACK_REF
    SIMPLE_QUERY(IParamValueQueue)
    ParamID PLUGIN_API getParameterId()override{return id;}
    int32 PLUGIN_API getPointCount()override{return int32(data.size());}
    tresult PLUGIN_API addPoint(int32 offset,ParamValue value,int32& i)override {
        auto p=std::lower_bound(data.begin(),data.end(),offset,[](auto a,int b){return a.first<b;});
        i=int32(p-data.begin());
        if(p!=data.end()&&p->first==offset)p->second=value;else data.insert(p,{offset,value});
        return kResultOk;
    }
    tresult PLUGIN_API getPoint(int32 i,int32& off,ParamValue& value)override {
        if(i<0||size_t(i)>=data.size())return kResultFalse;
        std::tie(off,value)=data[i];return kResultOk;
    }
};
struct Changes:IParameterChanges {
    std::vector<std::unique_ptr<Queue>> data;
    STACK_REF
    SIMPLE_QUERY(IParameterChanges)
    int32 PLUGIN_API getParameterCount()override{return int32(data.size());}
    IParamValueQueue* PLUGIN_API getParameterData(int32 n)override{return n>=0&&size_t(n)<data.size()?data[n].get():nullptr;}
    IParamValueQueue* PLUGIN_API addParameterData(const ParamID& id,int32& n)override {
        for(n=0;n<int32(data.size());++n)if(data[n]->id==id)return data[n].get();
        return data.emplace_back(std::make_unique<Queue>(id)).get();
    }
    void add(ParamID id,int32 offset,double v){int32 i=0,p=0;addParameterData(id,i)->addPoint(offset,v,p);}
};
#undef STACK_REF
#undef SIMPLE_QUERY
std::string hex(const TUID uid) {
    constexpr char chars[]="0123456789ABCDEF";std::string s;
    for(size_t i=0;i<16;++i){unsigned char c=uid[i];s+=chars[c>>4];s+=chars[c&15];}return s;
}
void classId(std::string_view s,TUID uid) {
    require(s.size()==32,"Expected a 32 digit VST3 class ID");
    auto nibble=[](char c) {
        if(c>='0'&&c<='9')return c-'0';
        if(c>='A'&&c<='F')return c-'A'+10;
        if(c>='a'&&c<='f')return c-'a'+10;
        throw std::runtime_error("Invalid VST3 class ID");
    };
    for(int i=0;i<16;++i)uid[i]=char(nibble(s[i*2])*16+nibble(s[i*2+1]));
}
std::string vstText(const TChar* text,size_t cap=128) {
    size_t i=0;
    while(i<cap&&text[i])++i;
    try{return utf8(std::wstring(text,text+i));}catch(...){return {};}
}
std::string charText(const char* text,size_t cap) {
    size_t n=0;
    while(n<cap&&text[n])++n;
    std::string output(text,n);
    try{wide(output);}catch(...){for(auto& c:output)if(static_cast<unsigned char>(c)>127)c='?';}
    return output;
}
fs::path binary(const fs::path& p) {
    require(p.extension()==L".vst3","Expected a .vst3 module or bundle");
    if(fs::is_regular_file(p))return fs::absolute(p);
    auto folder=p/L"Contents"/L"x86_64-win";
    for(const auto& entry:fs::directory_iterator(folder)) {
        if(entry.is_regular_file()&&entry.path().extension()==L".vst3")return fs::absolute(entry.path());
    }
    throw std::runtime_error("No x64 module in bundle");
}
struct Module {
    HMODULE dll=nullptr;
    bool entered=false;
    using Exit=bool (PLUGIN_API*)();
    Exit exit=nullptr;
    IPluginFactory* factory=nullptr;
    Host host;
    explicit Module(fs::path p) {
        auto filename=binary(p);
        dll=LoadLibraryExW(filename.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        require(dll,"Cannot load VST3 module");
        try {
            using Get=IPluginFactory* (PLUGIN_API*)();using Init=bool (PLUGIN_API*)();
            auto init=reinterpret_cast<Init>(GetProcAddress(dll,"InitDll"));exit=reinterpret_cast<Exit>(GetProcAddress(dll,"ExitDll"));
            if(init){require(init(),"VST3 InitDll failed");entered=true;}
            auto get=reinterpret_cast<Get>(GetProcAddress(dll,"GetPluginFactory"));
            require(get&&(factory=get()),"Missing VST3 factory");
            Ref<IPluginFactory3> f;f.from(factory,IPluginFactory3_iid);
            if(f)f->setHostContext(static_cast<IHostApplication*>(&host));
        } catch(...){if(entered&&exit)exit();FreeLibrary(dll);throw;}
    }
    ~Module(){if(factory)factory->release();if(entered&&exit)exit();if(dll)FreeLibrary(dll);}
    J classes() {
        J result=arr();Ref<IPluginFactory2> f;f.from(factory,IPluginFactory2_iid);
        for(int i=0;i<std::clamp(factory->countClasses(),0,1024);++i) {
            PClassInfo base{};
            if(factory->getClassInfo(i,&base)!=kResultOk||charText(base.category,sizeof base.category)!=kVstAudioEffectClass)continue;
            PClassInfo2 x{};bool extended=f&&f->getClassInfo2(i,&x)==kResultOk;
            result.push_back({{"id",hex(base.cid)},{"name",charText(base.name,sizeof base.name)},
                {"category",extended?charText(x.subCategories,sizeof x.subCategories):""},
                {"vendor",extended?charText(x.vendor,sizeof x.vendor):""},
                {"version",extended?charText(x.version,sizeof x.version):""}});
        }
        return result;
    }
};
struct Plug {
    Module module;
    Ref<IComponent> component;
    Ref<IAudioProcessor> processor;
    Ref<IEditController> controller;
    Ref<IConnectionPoint> compLink,ctrlLink;
    bool componentInit=false,controllerInit=false,connected=false,active=false,running=false;
    J loadedState,loadedParams;
    unsigned renders=0;
    std::map<ParamID,double> mappedBaseline;
    double processingMs=0;
    Plug(const J& config):module(path(str(config,"path","",32768))) {
        TUID id{},ctrl{};classId(str(config,"class"),id);
        try {
            auto* f=module.factory;auto* host=static_cast<IHostApplication*>(&module.host);
            require(f->createInstance(id,IComponent_iid,reinterpret_cast<void**>(&component.p))==kResultOk&&component,"Cannot create VST3 audio component");
            component->setIoMode(kSimple);
            require(component->initialize(host)==kResultOk,"VST3 component initialization failed");componentInit=true;
            processor.from(component.p,IAudioProcessor_iid);
            require(bool(processor),"VST3 audio processor interface missing");
            controller.from(component.p,IEditController_iid);
            if(!controller&&component->getControllerClassId(ctrl)==kResultOk&&
                    f->createInstance(ctrl,IEditController_iid,reinterpret_cast<void**>(&controller.p))==kResultOk&&controller) {
                require(controller->initialize(host)==kResultOk,"VST3 controller initialization failed");controllerInit=true;
            }
            if(controller) {
                controller->setComponentHandler(&module.host);
                if(controllerInit) {
                    compLink.from(component.p,IConnectionPoint_iid);ctrlLink.from(controller.p,IConnectionPoint_iid);
                    if(compLink&&ctrlLink){compLink->connect(ctrlLink.p);ctrlLink->connect(compLink.p);connected=true;}
                }
            }
            restore(config,true);
        } catch(...){close();throw;}
    }
    void stopProcessing() {
        if(running){processor->setProcessing(false);running=false;}
        if(active){component->setActive(false);active=false;}
    }
    void restore(const J& config,bool force=false) {
        const auto state=config.value("state",obj());
        const auto parameters=config.value("parameters",obj());
        if(!force&&loadedState==state&&loadedParams==parameters)return;
        Memory cs(unb64(str(state,"component","",16*1024*1024))),ds(unb64(str(state,"controller","",16*1024*1024)));
        if(!cs.bytes.empty())component->setState(&cs);
        else component->getState(&cs);
        if(controller&&!cs.bytes.empty()){cs.cursor=0;controller->setComponentState(&cs);}
        if(controller&&!ds.bytes.empty())controller->setState(&ds);
        if(controller)for(auto& [k,v]:parameters.items())controller->setParamNormalized(ParamID(std::stoul(k)),v.get<double>());
        loadedState=state;loadedParams=parameters;module.host.guiEdits.clear();mappedBaseline.clear();
    }
    J editorState(const J& config) {
        auto output=details(config);
        auto parameters=config.value("parameters",obj());
        for(auto& [id,v]:module.host.guiEdits)parameters[std::to_string(id)]=v;
        output["overrides"]=parameters;
        return output;
    }
    void close() {
        stopProcessing();
        if(connected){compLink->disconnect(ctrlLink.p);ctrlLink->disconnect(compLink.p);}
        if(controller)controller->setComponentHandler(nullptr);
        if(controllerInit)controller->terminate();
        if(componentInit)component->terminate();
    }
    ~Plug(){close();}
    J details(const J& config) {
        J result={{"parameters",arr()},{"latencySamples",processor->getLatencySamples()},{"workerPid",GetCurrentProcessId()},{"renderPasses",renders}};
        if(controller)for(int i=0;i<std::clamp(controller->getParameterCount(),0,4096);++i) {
            ParameterInfo p{};if(controller->getParameterInfo(i,p)!=kResultOk)continue;
            double norm=controller->getParamNormalized(p.id);String128 txt{};controller->getParamStringByValue(p.id,norm,txt);
            result["parameters"].push_back({{"id",p.id},{"name",vstText(p.title)},{"units",vstText(p.units)},
                {"normalized",norm},{"display",vstText(txt)},{"default",p.defaultNormalizedValue},{"steps",p.stepCount},
                {"automatable",bool(p.flags&ParameterInfo::kCanAutomate)},{"readOnly",bool(p.flags&ParameterInfo::kIsReadOnly)},
                {"program",bool(p.flags&ParameterInfo::kIsProgramChange)}});
        }
        PFactoryInfo vendor{};
        if(module.factory->getFactoryInfo(&vendor)==kResultOk) {
            result["vendor"]=charText(vendor.vendor,sizeof vendor.vendor);
            result["vendorUrl"]=charText(vendor.url,sizeof vendor.url);
        }
        result["keyswitches"]=arr();
        int bus=config.value("bus",0),channel=config.value("channel",0);
        Ref<IKeyswitchController> keys;keys.from(controller.p,IKeyswitchController_iid);
        if(keys)for(int i=0;i<std::clamp(keys->getKeyswitchCount(bus,int16(channel)),0,1024);++i) {
            KeyswitchInfo k{};
            if(keys->getKeyswitchInfo(bus,int16(channel),i,k)!=kResultOk || k.keyswitchMin<0 ||
                k.keyswitchMax<k.keyswitchMin || k.keyswitchMax>127)continue;
            result["keyswitches"].push_back({{"title",vstText(k.title)},{"shortTitle",vstText(k.shortTitle)},
                {"minKey",k.keyswitchMin},{"maxKey",k.keyswitchMax},{"remappedKey",k.keyRemapped},{"unit",k.unitId},{"type",k.typeId}});
        }
        Memory c,d;component->getState(&c);if(controller)controller->getState(&d);
        result["state"]={{"component",b64(c.bytes)},{"controller",b64(d.bytes)}};
        return result;
    }
    struct Buses {
        struct Storage {
            std::vector<std::array<float,Block>> mem;
            std::vector<float*> channels;
        };
        std::vector<Storage> storage;std::vector<AudioBusBuffers> io;int main=-1;
        Buses(IComponent* c,BusDirection d) {
            int count=std::clamp(c->getBusCount(kAudio,d),0,32);
            storage.resize(count);io.resize(count);
            for(int i=0;i<count;++i) {
                BusInfo info{};c->getBusInfo(kAudio,d,i,info);
                int channels=std::clamp(info.channelCount,0,32);
                bool preferred=info.busType==kMain&&channels>0&&main<0;
                if(preferred)main=i;
                c->activateBus(kAudio,d,i,preferred);
                auto& b=storage[i];b.mem.resize(channels);
                for(auto& ch:b.mem)b.channels.push_back(ch.data());
                io[i].numChannels=channels;io[i].silenceFlags=0;io[i].channelBuffers32=b.channels.data();
            }
        }
        void clear(int frames) {
            for(size_t i=0;i<io.size();++i) {
                auto& b=storage[i];
                for(auto& ch:b.mem)std::fill_n(ch.data(),frames,0.0f);
                io[i].silenceFlags=(uint64_t(1)<<b.mem.size())-1;
            }
        }
    };
    struct Processing {
        struct Control {int64_t at;ParamID id;double value;};
        struct Automated {ParamID id;double baseline;Curve curve;};
        struct Span {int64_t first,end;Event on;};
        Plug& plug;
        Clock clock;
        std::unique_ptr<Buses> input,output;
        std::vector<std::pair<int64_t,Event>> events;
        std::vector<Span> notes;
        std::vector<Control> cc;
        std::map<ParamID,double> overrides;
        std::vector<Automated> lanes;
        EventList eventsIn,eventsOut;
        Changes paramsIn,paramsOut;
        std::vector<bool> activeNotes;
        size_t e=0,c=0;
        int mode;
        uint32_t latency=0;
        bool primed=false;

        std::vector<SpeakerArrangement> arrangements(BusDirection direction) {
            std::vector<SpeakerArrangement> result;
            for(int i=0;i<std::clamp(plug.component->getBusCount(kAudio,direction),0,32);++i) {
                SpeakerArrangement a=0;
                if(plug.processor->getBusArrangement(direction,i,a)!=kResultOk) {
                    BusInfo x{};plug.component->getBusInfo(kAudio,direction,i,x);
                    a=x.channelCount==1?SpeakerArr::kMono:SpeakerArr::kStereo;
                }
                result.push_back(a);
            }
            return result;
        }
        Processing(Plug& owner,const J& req,bool live,const std::function<void()>& heartbeat):
            plug(owner),clock(req["clock"]),mode(live?kRealtime:kOffline) {
            heartbeat();plug.stopProcessing();
            plug.restore(req["instance"]);++plug.renders;plug.processingMs=0;
            require(plug.processor->canProcessSampleSize(kSample32)==kResultOk,"Plug-in requires an unsupported sample format");
            auto ia=arrangements(kInput),oa=arrangements(kOutput);
            plug.processor->setBusArrangements(ia.data(),int32(ia.size()),oa.data(),int32(oa.size()));
            input=std::make_unique<Buses>(plug.component.p,kInput);
            output=std::make_unique<Buses>(plug.component.p,kOutput);
            require(output->main>=0,"Plug-in has no main audio output");
            require(output->io[output->main].numChannels<=2,"Plug-in main output must be mono or stereo");
            if(input->main>=0)require(input->io[input->main].numChannels<=2,"Plug-in main input must be mono or stereo");
            bool acceptsNotes=plug.component->getBusCount(kEvent,kInput)>0;
            if(acceptsNotes)plug.component->activateBus(kEvent,kInput,0,true);
            try {
                ProcessSetup setup{mode,kSample32,Block,Rate};
                auto status=plug.processor->setupProcessing(setup);
                if(status!=kResultOk&&!live){setup.processMode=mode=kRealtime;status=plug.processor->setupProcessing(setup);}
                require(status==kResultOk,"VST3 processing setup failed");
                require(plug.component->setActive(true)==kResultOk,"VST3 activation failed");plug.active=true;
                auto start=plug.processor->setProcessing(true);
                require(start==kResultOk||start==kNotImplemented,"VST3 refused processing");plug.running=true;
                if(acceptsNotes&&!req["notes"].empty()) {
                    constexpr int preroll=Rate*5/2;
                    for(int at=-preroll;at<0;at+=Block) {
                        eventsIn.data.clear();paramsIn.data.clear();
                        process(at,std::min(Block,-at),{}, {},false);
                        heartbeat();
                    }
                }
                plug.processingMs=0;
                latency=plug.processor->getLatencySamples();
                require(latency<=uint32_t(Rate*8),"Plug-in latency exceeds 8 seconds");
                prepare(req);
            } catch(...){plug.stopProcessing();throw;}
        }
        ~Processing(){plug.stopProcessing();}
        void prepare(const J& req) {
            for(auto& n:req["notes"]) {
                auto t=n[0].get<Tick>(),l=n[1].get<Tick>();
                int key=n[2],vel=n[3],ch=n[4],id=int(notes.size());
                Event on{},off{};
                on.type=Event::kNoteOnEvent;on.ppqPosition=double(t)/PPQ;on.noteOn.channel=int16(ch);
                on.noteOn.pitch=int16(key);on.noteOn.velocity=float(vel)/127;on.noteOn.noteId=id;
                off.type=Event::kNoteOffEvent;off.ppqPosition=double(t+l)/PPQ;off.noteOff.channel=int16(ch);
                off.noteOff.pitch=int16(key);off.noteOff.noteId=id;
                int64_t a=std::llround(clock.seconds(t)*Rate),b=std::max(a+1,std::llround(clock.seconds(t+l)*Rate));
                notes.push_back({a,b,on});
                events.emplace_back(a,on);events.emplace_back(b,off);
            }
            activeNotes.resize(notes.size());
            std::stable_sort(events.begin(),events.end(),[](auto& a,auto& b){
                return a.first==b.first?a.second.type>b.second.type:a.first<b.first;});
            Ref<IMidiMapping> mapping;mapping.from(plug.controller.p,IMidiMapping_iid);
            if(mapping)for(auto& control:req["cc"]) {
                ParamID id=0;
                if(mapping->getMidiControllerAssignment(0,int16(control[1].get<int>()),int16(control[2].get<int>()),id)==kResultOk) {
                    cc.push_back({std::llround(clock.seconds(control[0].get<Tick>())*Rate),id,control[3].get<double>()/127});
                    if(!plug.mappedBaseline.contains(id))plug.mappedBaseline[id]=plug.controller->getParamNormalized(id);
                }
            }
            auto& instance=req["instance"];
            for(auto& [id,value]:instance["parameters"].items())overrides[ParamID(std::stoul(id))]=value;
            auto prefix="plugin:"+str(instance,"id")+":";
            for(auto& x:req["automation"]) {
                std::string target=str(x,"target");if(!target.starts_with(prefix))continue;
                auto id=ParamID(std::stoul(target.substr(prefix.size())));
                double v=overrides.contains(id)?overrides[id]:plug.controller?plug.controller->getParamNormalized(id):0;
                lanes.push_back({id,v,Curve(req["automation"],target,clock)});
            }
        }
        void chase(int64_t at) {
            for(size_t i=0;i<notes.size();++i)if(activeNotes[i]) {
                auto on=notes[i].on;Event off{};off.type=Event::kNoteOffEvent;off.noteOff.noteId=on.noteOn.noteId;
                off.noteOff.channel=on.noteOn.channel;off.noteOff.pitch=on.noteOn.pitch;eventsIn.addEvent(off);
                activeNotes[i]=false;
            }
            for(auto& [id,v]:plug.mappedBaseline)paramsIn.add(id,0,v);
            for(auto& [id,v]:overrides)paramsIn.add(id,0,v);
            e=size_t(std::lower_bound(events.begin(),events.end(),at,[](auto& x,int64_t t){return x.first<t;})-events.begin());
            std::map<ParamID,double> latest;
            for(c=0;c<cc.size()&&cc[c].at<at;++c)latest[cc[c].id]=cc[c].value;
            for(auto& [id,v]:latest)paramsIn.add(id,0,v);
            for(size_t i=0;i<notes.size()&&notes[i].first<at;++i)if(notes[i].end>at) {
                auto on=notes[i].on;on.ppqPosition=double(clock.tick(double(at)/Rate))/PPQ;
                eventsIn.addEvent(on);activeNotes[i]=true;
            }
        }
        void block(int64_t at,int n,std::span<const Frame> src,std::span<Frame> dest,bool jump) {
            eventsIn.data.clear();paramsIn.data.clear();
            if(!primed||jump)chase(at);
            primed=true;
            for(auto& lane:lanes) {
                paramsIn.add(lane.id,0,lane.curve.at(at,lane.baseline));
                if(n>1)paramsIn.add(lane.id,n-1,lane.curve.at(at+n-1,lane.baseline));
            }
            while(c<cc.size()&&cc[c].at<at+n) {
                auto x=cc[c++];paramsIn.add(x.id,int32(std::max(int64_t(0),x.at-at)),x.value);
            }
            while(e<events.size()&&events[e].first<at+n) {
                auto [frame,event]=events[e++];
                event.sampleOffset=int32(std::max(int64_t(0),frame-at));
                if(event.type==Event::kNoteOnEvent)activeNotes[event.noteOn.noteId]=true;
                else activeNotes[event.noteOff.noteId]=false;
                eventsIn.addEvent(event);
            }
            process(at,n,src,dest,true);
        }
        void process(int64_t at,int n,std::span<const Frame> src,std::span<Frame> dest,bool playing) {
            input->clear(n);output->clear(n);
            for(auto& bus:output->io)bus.silenceFlags=0;
            if(input->main>=0&&!src.empty()) {
                auto& b=input->storage[input->main].mem;
                input->io[input->main].silenceFlags=0;
                for(size_t i=0;i<src.size();++i) {
                    auto x=src[i];
                    if(b.size()==1)b[0][i]=(x.l+x.r)*0.5f;
                    else {b[0][i]=x.l;b[1][i]=x.r;}
                }
            }
            eventsOut.data.clear();paramsOut.data.clear();
            Tick tick=clock.tick(double(std::max(int64_t(0),at))/Rate);
            ProcessContext context{};
            context.state=(playing?ProcessContext::kPlaying:0)|ProcessContext::kTempoValid|ProcessContext::kTimeSigValid|
                ProcessContext::kProjectTimeMusicValid|ProcessContext::kBarPositionValid|ProcessContext::kContTimeValid;
            context.sampleRate=Rate;context.projectTimeSamples=at;context.continousTimeSamples=at;context.projectTimeMusic=double(tick)/PPQ;
            context.barPositionMusic=double(clock.bar(clock.barAt(tick)))/PPQ;context.tempo=clock.bpm(tick);
            context.timeSigNumerator=clock.beats(tick);context.timeSigDenominator=clock.unit(tick);
            ProcessData data;
            data.processMode=mode;data.symbolicSampleSize=kSample32;data.numSamples=n;
            data.numInputs=int32(input->io.size());data.numOutputs=int32(output->io.size());
            data.inputs=input->io.data();data.outputs=output->io.data();
            data.inputParameterChanges=&paramsIn;data.outputParameterChanges=&paramsOut;
            data.inputEvents=&eventsIn;data.outputEvents=&eventsOut;data.processContext=&context;
            auto before=std::chrono::steady_clock::now();
            require(plug.processor->process(data)==kResultOk,"VST3 reported an audio processing error");
            plug.processingMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-before).count();
            auto& b=output->storage[output->main].mem;
            auto silent=output->io[output->main].silenceFlags;
            auto right=b.size()>1?1:0;
            auto sane=[](float x){require(std::isfinite(x)&&std::abs(x)<256,"VST3 returned invalid audio");return x;};
            for(size_t i=0;i<dest.size();++i)dest[i]={silent&1?0.0f:sane(b[0][i]),silent&(1u<<right)?0.0f:sane(b[right][i])};
        }
    };
    uint32_t render(const J& req,std::span<const Frame> source,std::span<Frame> audio,const std::function<void()>& heartbeat) {
        require(audio.size()==source.size(),"Invalid mapped audio");
        Processing stream(*this,req,false,heartbeat);
        auto latency=stream.latency;
        size_t frames=source.size(),end=frames+latency;
        std::array<Frame,Block> buffer;
        for(size_t at=0;at<end;at+=Block) {
            size_t count=std::min<size_t>(Block,end-at);
            size_t available=std::min(at,frames);
            stream.block(at,int(count),source.subspan(available,std::min(count,frames-available)),
                std::span(buffer).first(count),false);
            heartbeat();
            size_t first=std::min(count,at<latency?latency-at:0);
            if(first<count)std::copy_n(buffer.begin()+first,count-first,audio.begin()+at+first-latency);
        }
        require(processor->getLatencySamples()==latency,"Plug-in changed latency during rendering");
        return latency;
    }
};
#include "vst_worker.inc"
}
using namespace vst_host;
#include "vst_live_client.inc"
J scanPlugins() {
    std::vector<fs::path> dirs;
    wchar_t buffer[32768];
    for(auto env:{L"CommonProgramFiles",L"LOCALAPPDATA",L"APPDATA"}) {
        auto len=GetEnvironmentVariableW(env,buffer,DWORD(std::size(buffer)));
        if(!len||len>=std::size(buffer))continue;
        fs::path d(buffer);
        dirs.push_back(env==std::wstring_view(L"CommonProgramFiles")?d/L"VST3":d/L"Programs"/L"Common"/L"VST3");
    }
    J result=arr();std::set<fs::path> seen;
    for(auto& folder:dirs) {
        std::error_code ec;
        fs::recursive_directory_iterator it(folder,fs::directory_options::skip_permission_denied,ec),last;
        for(;it!=last&&!ec;it.increment(ec)) {
            auto p=it->path();
            if(p.extension()!=L".vst3")continue;
            if(it->is_directory(ec))it.disable_recursion_pending();
            if(seen.insert(p).second)result.push_back({{"name",name(p.stem())},{"path",name(p)}});
        }
    }
    std::sort(result.begin(),result.end(),[](auto& a,auto& b){return a["name"]<b["name"];});
    return result;
}
J inspectPlugin(const J& x) {
    auto owner=workerFor(x);
    return owner->send({{"mode",x.value("class","").empty()?"enumerate":"inspect"},{"instance",x}},20000);
}
Audio runPlugin(const J& instance,const J& track,const J& p,const Sequence& events,const Audio& signal,const std::atomic_bool* cancel) {
    const auto label=str(instance,"id");
    auto started=std::chrono::steady_clock::now();
    J stats=obj();
    auto done=[&](bool error) {
        auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
        std::scoped_lock guard(performanceMutex);
        performance[label]={{"plugin",label},{"name",instance["name"]},{"milliseconds",ms},{"frames",signal.size()},
            {"dspMilliseconds",stats.value("dspMilliseconds",0.0)},{"privateMiB",stats.value("privateMiB",0.0)},
            {"workerPid",stats.value("pid",0)},{"realtimePercent",signal.empty()?0:100.0*stats.value("dspMilliseconds",0.0)/(1000.0*signal.size()/Rate)},{"error",error}};
        if(performance.size()>256)performance.erase(performance.begin());
    };
    try {
        auto chan=L"Local\\TBDA.Audio."+wide(token());
        AudioMapping memory(chan,signal.size(),true);
        std::copy(signal.begin(),signal.end(),memory.frames.begin());
        auto request=pluginRequest(instance,track,p,events);
        request["mode"]="render";request["mapping"]=utf8(chan);request["frames"]=signal.size();
        auto worker=workerFor(instance);
        stats=worker->send(request,120000,cancel);
        done(false);
        return Audio(memory.frames.begin(),memory.frames.end());
    }catch(...){done(true);throw;}
}
J pluginEditor(const J& x,std::string_view mode,const J& args) {
    std::optional<bool> desktop;
    if(mode=="gui_open")desktop=false;
    if(mode=="gui_manual_open")desktop=true;
    return workerFor(x,desktop)->send({{"mode",mode},{"instance",x},{"arguments",args}},15000);
}
J pluginPerformance() {
    std::scoped_lock guard(performanceMutex);
    J out=arr();for(auto& [id,p]:performance)out.push_back(p);
    return out;
}
void releasePlugin(std::string_view id) {
    std::scoped_lock guard(poolMutex);std::erase_if(pool,[&](const auto& item){return item.first==id;});
}
void releasePlugins() {
    std::scoped_lock guard(poolMutex,performanceMutex);pool.clear();performance.clear();
}
int pluginWorker(const fs::path& dir,std::wstring_view channel,std::wstring_view desktop) {
    return WorkerServer(dir,channel,desktop).loop();
}
}
