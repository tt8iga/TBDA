#include "snap.hpp"
#include "storage.hpp"
#include <cstring>
#include "engine.hpp"
#include "vst.hpp"
#include "keyswitch.hpp"
namespace te {
namespace {
J& row(J& p,std::string_view id) {return id=="master"?p["master"]:lookup(p["tracks"],id);}
J& inst(J& p,std::string_view id,J** owner=nullptr) {
    auto find=[&](J& t)->J* {
        if(!t["instrument"].is_null()&&t["instrument"]["id"]==id)return &t["instrument"];
        for(auto& plug:t["inserts"])if(plug["id"]==id)return &plug;
        return nullptr;
    };
    if(auto q=find(p["master"])){if(owner)*owner=&p["master"];return *q;}
    for(auto& t:p["tracks"])if(auto q=find(t)){if(owner)*owner=&t;return *q;}
    throw std::runtime_error("Unknown plug-in ID: "+std::string(id));
}
void remove(J& a,std::string_view id) {
    auto i=std::find_if(a.begin(),a.end(),[&](const auto& x){return x.at("id")==id;});
    require(i!=a.end(),"Unknown ID: "+std::string(id));a.erase(i);
}
void erase(J& a,auto pred) {for(auto it=a.begin();it!=a.end();)if(pred(*it))it=a.erase(it);else ++it;}
void putAt(J& a,Tick at,J value) {
    auto it=std::lower_bound(a.begin(),a.end(),at,[](const J& element,Tick t){return element["tick"].get<Tick>()<t;});
    if(it!=a.end()&&(*it)["tick"]==at)*it=std::move(value);else a.insert(it,std::move(value));
}
Tick pos(const J& p,const J& args,Tick fallback=0) {
    require(!(args.contains("tick")&&args.contains("bar")),"Specify either tick or bar");
    if(args.contains("bar"))return Clock(p).bar(int(integer(args,"bar",1,1,65536)));
    return integer(args,"tick",fallback,0,MaxTick);
}
fs::path fileArg(const J& o,const char* k="path") {
    auto v=str(o,k,"",32767);require(!v.empty(),std::string("Missing ")+k);return fs::absolute(path(v));
}
J& pluginDestination(J& p,const J& a) {
    auto& t=row(p,str(a,"track"));
    auto role=str(a,"role");
    require(role=="instrument"||role=="effect","role must be instrument or effect");
    require(role!="instrument"||(t["kind"]=="instrument"&&t["instrument"].is_null()),
        "Track already has an instrument or is a bus");
    return t;
}
J addPluginState(const J& a) {
    auto f=fileArg(a);auto cls=str(a,"class");
    std::transform(cls.begin(),cls.end(),cls.begin(),[](unsigned char c){return char(std::toupper(c));});
    J instance={{"id",token()},{"name",name(f.stem())},{"path",name(f)},{"class",cls},{"parameters",obj()},{"bypass",false}};
    auto details=inspectPlugin(instance);
    instance["state"]=std::move(details["state"]);
    return {{"instance",std::move(instance)},{"parameterCount",details["parameters"].size()}};
}
J makeClip(const J& p,const J& a) {
    auto source=str(a,"source"),track=str(a,"track");
    auto& s=lookup(p["sources"],source);auto offset=integer(a,"offset",0,0,s["length"].get<Tick>()-1);
    return {{"id",str(a,"id",token(),64)},{"source",source},{"track",track},{"tick",pos(p,a)},{"offset",offset},
        {"length",integer(a,"length",s["length"].get<Tick>()-offset,1,MaxTick)},{"name",str(a,"name",str(s,"name"),128)},
        {"transpose",integer(a,"transpose",0,-48,48)},{"velocity",num(a,"velocity",1,0,2)}};
}
J split(J& p,const J& clip) {
    Clock clock(p);Tick first=clip["tick"],length=clip["length"],offset=clip["offset"];
    auto bar=clock.barAt(first);auto id=str(clip,"id");
    J result=arr();Tick at=first,end=first+length;
    if(clock.bar(bar+1)>=end){result.push_back(id);return result;}
    remove(p["clips"],id);int part=1;
    for(;at<end;++bar) {
        auto next=std::min(end,clock.bar(bar+1));
        auto c=clip;c["tick"]=at;c["offset"]=offset+at-first;c["length"]=next-at;
        c["id"]=token();c["name"]=str(clip,"name").substr(0,120)+" / "+std::to_string(part++);
        result.push_back(c["id"]);p["clips"].push_back(c);at=next;
    }
    return result;
}
bool mutation(std::string_view n) {
    static const std::set<std::string_view> commands{
        "timeline_tempo","timeline_meter","track_add","track_remove","track_mix","synth_set","sfx_place","source_create","source_fork",
        "clip_place","clip_edit","clip_duplicate","clip_remove","clip_split_bars","clip_midi_edit","clip_transform","automation_set","midi_import","plugin_add","plugin_remove","plugin_move",
        "plugin_bypass","plugin_set","plugin_preset_load","plugin_gui_commit","keyswitch_place"};
    return commands.contains(n);
}
void check(std::string_view n,const J& args) {
    static const J registry=tools();
    require(args.is_object(),"Tool arguments must be an object");
    for(auto& t:registry)if(t["name"]==n) {
        for(auto& key:t["inputSchema"]["required"])require(args.contains(key.get<std::string>()),"Missing argument: "+key.get<std::string>());
        auto& props=t["inputSchema"]["properties"];
        for(auto& [key,v]:args.items()) {
            require(props.contains(key),"Unknown argument: "+key);
            auto type=props[key]["type"];
            require((type=="number"&&v.is_number())||(type=="integer"&&v.is_number_integer())||type==v.type_name(),"Invalid type: "+key);
        }
        return;
    }
    throw std::runtime_error("Unknown tool: "+std::string(n));
}
void boundedHistory(std::vector<std::string>& history,std::string archive) {
    constexpr size_t maxBytes=24*1024*1024;
    if(archive.size()>=maxBytes){history.clear();return;}
    history.push_back(std::move(archive));
    size_t remain=maxBytes;
    for(size_t i=history.size();i>0;--i) {
        auto bytes=history[i-1].size();
        if(bytes>remain||history.size()-i>=24) {
            history.erase(history.begin(),history.begin()+i);return;
        }
        remain-=bytes;
    }
}
std::string stemName(std::string name) {
    std::wstring title=wide(name);
    for(auto& c:title)if(c<32||std::wstring_view(L"<>:\"/\\|?*").find(c)!=std::wstring_view::npos)c=L'_';
    while(!title.empty()&&(title.back()==L'.'||title.back()==L' '))title.pop_back();
    return title.empty()?"Track":utf8(title);
}
void pruneCache(const fs::path& dir) {
    std::error_code ec;
    std::vector<std::pair<fs::file_time_type,fs::path>> items;
    for(auto it=fs::directory_iterator(dir,ec);!ec&&it!=fs::directory_iterator();it.increment(ec)) {
        if(it->path().extension()!=L".json")continue;
        auto time=it->last_write_time(ec);if(!ec)items.emplace_back(time,it->path());ec.clear();
    }
    std::sort(items.begin(),items.end(),std::greater<>());
    for(size_t i=64;i<items.size();++i)fs::remove(items[i].second,ec);
}
}
Engine::Engine():project(blank()),settings({{"version",1},{"theme","dark"},{"language","en"},{"snapEnabled",true},{"snapGrid",PPQ/4}}) {
    auto load=[&](const wchar_t* f,auto consume) {
        auto source=home()/f;if(!fs::exists(source))return;
        try{consume(unpackDocument(read(source)));}
        catch(const std::exception& e) {
            log.push_back({{"time",timestamp()},{"origin","engine"},{"name","startup"},{"ok",false},{"message",e.what()}});
        }
    };
    load(L"settings.json",[&](const J& s) {
        require(s.value("version",0)==1,"Unsupported settings version");
        if(s["theme"]=="dark"||s["theme"]=="light")settings["theme"]=s["theme"];
        if(s["language"]=="en"||s["language"]=="ja")settings["language"]=s["language"];
        if(s.contains("snapEnabled")&&s["snapEnabled"].is_boolean())settings["snapEnabled"]=s["snapEnabled"];
        if(s.contains("snapGrid")&&s["snapGrid"].is_number_integer()&&validSnapGrid(s["snapGrid"].get<Tick>()))
            settings["snapGrid"]=s["snapGrid"];
    });
    if(!fs::exists(home()/L"settings.json"))save(home()/L"settings.json",settings);
    load(L"recovery.tbda",[&](const J& s) {
        require(s.value("version",0)==1,"Unsupported recovery version");
        auto loaded=validated(s.at("project"));auto filename=path(str(s,"file","",32767));
        project=std::move(loaded);file=std::move(filename);dirty=flag(s,"dirty");recovered=dirty;
    });
    try{discovered=scanPlugins();}catch(const std::exception&){}
    previewThread=std::jthread([this](std::stop_token stop){previewLoop(stop);});
}
Engine::~Engine() {
    {
        std::scoped_lock guard(stateMutex);cancelPreview();
    }
    previewThread.request_stop();previewWake.notify_all();
    if(previewThread.joinable())previewThread.join();
}
std::string Engine::checkpoint(const J& p,const fs::path& f,bool unsaved) {
    auto archive=packDocument({{"version",1},{"file",name(f)},{"dirty",unsaved},{"project",p}});
    atomic(home()/L"recovery.tbda",archive);return archive;
}
std::string Engine::takeArchive() {
    if(currentArchive.empty())return packDocument({{"project",project}});
    return std::move(currentArchive);
}
void Engine::replace(J p,fs::path filename,bool modified) {
    currentArchive=checkpoint(p,filename,modified);
    player.stop();player.offer({});cancelPreview();
    previewError.clear();
    project=std::move(p);file=std::move(filename);dirty=modified;recovered=false;playback.reset();
    cursor=0;undo.clear();redo.clear();++serial;releasePlugins();clearRenderCache();
}
void Engine::commit(J next,bool liveMix) {
    next["revision"]=project["revision"].get<uint64_t>()+1;
    next=validated(std::move(next));
    auto prior=takeArchive();
    currentArchive=checkpoint(next,file,true);
    boundedHistory(undo,std::move(prior));project=std::move(next);redo.clear();
    updatePlayback(liveMix);dirty=true;++serial;
}
J Engine::status(bool full) {
    Clock c(project);auto playing=player.report();
    auto t=playing["playing"]==true?c.tick(playing["seconds"]):cursor;
    if(playing["playing"]==false&&playing["seconds"].get<double>()>c.seconds(cursor)&&playback) {
        const auto actual=c.tick(playing["seconds"]);
        if(actual>=endTick(project))cursor=t=endTick(project);
    }
    playing["preparing"]=playing["playing"]==true&&flag(playing,"buffering")&&previewPending;
    playing["previewReady"]=bool(playback);playing["previewPending"]=previewPending;
    if(!previewError.empty())playing["error"]=previewError;
    if(playback) {
        playing["latencySamples"]=playback->latency();
        if(auto warnings=playback->warnings();!warnings.empty())playing["warnings"]=std::move(warnings);
    }
    playing["tick"]=t;playing["seconds"]=c.seconds(t);playing["bar"]=c.barAt(t);
    J a={{"title",project["title"]},{"revision",project["revision"]},{"serial",serial},{"path",name(file)},{"dirty",dirty},
        {"recovered",recovered},{"undo",undo.size()},{"redo",redo.size()},{"tempo",c.bpm(t)},
        {"beats",c.beats(t)},{"unit",c.unit(t)},{"trackCount",project["tracks"].size()},
        {"clipCount",project["clips"].size()},{"pluginsFound",discovered.size()},{"endTick",endTick(project)},
        {"settings",settings},{"transport",playing}};
    if(full) {
        J ui=obj();
        for(auto key:{"id","revision","tempo","meter","clips"})ui[key]=project[key];
        auto visibleTrack=[](const J& original) {
            J t=obj();
            for(auto key:{"id","name","kind","color","gain","pan","mute","solo","output"})t[key]=original[key];
            t["patch"]={{"mode",original["patch"]["mode"]},{"sfx",original["patch"]["sfx"]}};
            auto plug=[](const J& p) {return J{{"id",p["id"]},{"name",p["name"]},{"bypass",p["bypass"]}};};
            t["instrument"]=original["instrument"].is_null()?J(nullptr):plug(original["instrument"]);
            t["inserts"]=J::array();t["automation"]=J::array();
            for(auto& p:original["inserts"])t["inserts"].push_back(plug(p));
            for(size_t i=0;i<original["automation"].size();++i)t["automation"].push_back(nullptr);
            return t;
        };
        ui["master"]=visibleTrack(project["master"]);ui["tracks"]=arr();ui["sources"]=arr();
        for(auto& track:project["tracks"])ui["tracks"].push_back(visibleTrack(track));
        for(auto& source:project["sources"]) {
            auto& notes=source["notes"];J preview=arr();auto step=std::max<size_t>(1,(notes.size()+799)/800);
            for(size_t i=0;i<notes.size();i+=step)preview.push_back({{"index",i},{"tick",notes[i]["tick"]},{"length",notes[i]["length"]},{"key",notes[i]["key"]},{"velocity",notes[i]["velocity"]},{"channel",notes[i].value("channel",0)}});
            J controls=arr();auto& cc=source["cc"];auto interval=std::max<size_t>(1,(cc.size()+399)/400);
            for(size_t i=0;i<cc.size();i+=interval)controls.push_back(cc[i]);
            ui["sources"].push_back({{"id",source["id"]},{"sfx",flag(source,"sfx")},
                {"notes",std::move(preview)},{"cc",std::move(controls)}});
        }
        a["project"]=std::move(ui);
    }
    return a;
}
#include "midi_edit.inc"
J Engine::apply(J& p,std::string_view n,const J& a,const J* prepared) {
    if(n=="timeline_tempo") {
        Tick at=integer(a,"tick",0,0,MaxTick);double bpm=num(a,"bpm",110,20,400);
        putAt(p["tempo"],at,{{"tick",at},{"bpm",bpm}});return {{"tick",at},{"bpm",bpm}};
    }
    if(n=="timeline_meter") {
        Clock c(p);Tick at=c.bar(int(integer(a,"bar",1,1,65536)));
        int beats=int(integer(a,"beats",4,1,32)),unit=int(integer(a,"unit",4,1,32));
        require((unit&(unit-1))==0,"Time signature denominator must be a power of two");
        // Retain later meter changes at their existing bar numbers.
        J meters=arr();bool placed=false;Tick shift=0;
        for(auto& m:p["meter"]) {
            Tick old=m["tick"];
            if(old<at){meters.push_back(m);continue;}
            if(!placed){meters.push_back({{"tick",at},{"beats",beats},{"unit",unit}});placed=true;}
            if(old==at)continue;
            if(!shift)shift=(c.barAt(old)-c.barAt(at))*(PPQ*4*beats/unit-PPQ*4*c.beats(at)/c.unit(at));
            auto keep=m;keep["tick"]=old+shift;meters.push_back(keep);
        }
        if(!placed)meters.push_back({{"tick",at},{"beats",beats},{"unit",unit}});
        p["meter"]=meters;return {{"tick",at},{"beats",beats},{"unit",unit}};
    }
    if(n=="track_add") {
        auto t=newTrack(str(a,"name","",128),str(a,"kind","instrument"),unsigned(integer(a,"color",p["tracks"].size()%6,0,5)));
        if(a.contains("id"))t["id"]=str(a,"id","",64);
        p["tracks"].push_back(t);return {{"track",t["id"]}};
    }
    if(n=="track_remove") {
        auto id=str(a,"track");remove(p["tracks"],id);
        erase(p["clips"],[&](auto& c){return c["track"]==id;});
        for(auto& t:p["tracks"]) {
            if(t["output"]==id)t["output"]="master";
            erase(t["sends"],[&](auto& s){return s["bus"]==id;});
        }
        return {{"track",id}};
    }
    if(n=="track_mix") {
        auto id=str(a,"track");auto& t=row(p,id);
        require(a.contains("values")!=a.contains("toggle"),"Specify values or a toggle");
        auto v=a.value("values",obj());
        if(a.contains("toggle")) {
            auto key=str(a,"toggle");
            require(key=="mute"||key=="solo","Toggle mute or solo");
            v[key]=!flag(t,key.c_str());
        }
        fields(v,{"name","color","gain","pan","mute","solo","output","sends"});
        require(id!="master"||(!v.contains("output")&&!v.contains("solo")),"Master does not have output routing or solo");
        t=merge(t,v);return {{"track",id}};
    }
    if(n=="synth_set") {
        auto& t=row(p,str(a,"track"));require(t["kind"]=="instrument","Select an instrument track");
        t["patch"]=patch(a["patch"]);return {{"track",t["id"]},{"patch",t["patch"]}};
    }
    if(n=="source_create"||n=="source_fork"||n=="sfx_place"||n=="keyswitch_place") {
        J s;
        if(n=="source_fork") {
            s=lookup(p["sources"],str(a,"source"));auto& v=a["values"];
            fields(v,{"name","length","notes","cc"});s=merge(s,v);
        } else if(n=="sfx_place"||n=="keyswitch_place") {
            bool keySwitch=n=="keyswitch_place";if(keySwitch)require(a.contains("key"),"Batch keyswitch placement requires an explicit MIDI key");Tick len=integer(a,"length",120,1,MaxTick);
            auto label=str(a,"name",keySwitch?"Keyswitch":"SFX",128);
            auto& t=row(p,str(a,"track"));
            if(keySwitch)require(!t["instrument"].is_null(),"Keyswitches require a VST3 instrument");
            else require(t["instrument"].is_null()||flag(t["instrument"],"bypass"),"SFX uses the built-in synth");
            int key=keySwitch?int(integer(a,"key",0,0,127)):int(std::lround(69+12*std::log2(num(a,"frequencyHz",261.625565,8.176,12543.85)/440)));
            int velocity=int(integer(a,"velocity",100,1,127)),channel=int(integer(a,"channel",0,0,15));
            s={{"name",label},{"length",len},{"notes",{{{"tick",0},{"length",len},{"key",key},{"velocity",velocity},{"channel",channel}}}},{"cc",arr()},{"sfx",!keySwitch}};
            if(!keySwitch)t["patch"]["sfx"]=true;
        } else s={{"name",str(a,"name","New material",128)},{"length",a["length"]},{"notes",a.value("notes",arr())},{"cc",a.value("cc",arr())}};
        s["id"]=str(a,"id",token(),64);p["sources"].push_back(s);
        J r={{"source",s["id"]}};
        if(n=="sfx_place"||n=="keyswitch_place") {
            J c=makeClip(p,{{"source",s["id"]},{"track",a["track"]},{"tick",pos(p,a)},{"name",s["name"]}});
            p["clips"].push_back(c);r["clip"]=c["id"];
        }
        return r;
    }
    if(n=="clip_place") {
        auto c=makeClip(p,a);p["clips"].push_back(c);return {{"clip",c["id"]}};
    }
    if(n=="clip_edit") {
        auto& c=lookup(p["clips"],str(a,"clip"));J v=a["values"];
        fields(v,{"source","track","tick","bar","offset","length","name","transpose","velocity"});
        if(v.contains("bar")){auto at=pos(p,v);v.erase("bar");v["tick"]=at;}
        c=merge(c,v);return {{"clip",c["id"]}};
    }
    if(n=="clip_duplicate") {
        auto c=lookup(p["clips"],str(a,"clip"));
        c["tick"]=pos(p,a,c["tick"].get<Tick>()+c["length"].get<Tick>());c["id"]=token();
        if(a.contains("track"))c["track"]=a["track"];
        p["clips"].push_back(c);return {{"clip",c["id"]}};
    }
    if(n=="clip_midi_edit"||n=="clip_transform")return editMaterial(p,n,a);
    if(n=="clip_remove"){auto id=str(a,"clip");remove(p["clips"],id);return {{"clip",id}};}
    if(n=="clip_split_bars"){auto c=lookup(p["clips"],str(a,"clip"));return {{"clips",split(p,c)}};}
    if(n=="automation_set") {
        auto& t=row(p,str(a,"track"));auto lane=str(a,"target");
        erase(t["automation"],[&](auto& l){return l["target"]==lane;});
        if(!a["points"].empty())t["automation"].push_back({{"target",lane},{"points",a["points"]}});
        return {{"track",t["id"]},{"target",lane}};
    }
    if(n=="midi_import") {
        require(a.contains("path")!=a.contains("base64"),"Supply a path or Base64");
        auto bytes=a.contains("path")?read(fileArg(a),8*1024*1024):unb64(str(a,"base64","",11*1024*1024));
        require(bytes.size()<=8*1024*1024,"MIDI size limit is 8 MiB");
        auto midi=readMidi(bytes);auto origin=token(),target=str(a,"track");auto at=pos(p,a);
        require(!midi["tracks"].empty(),"MIDI contains no editable note or CC tracks");
        require(target.empty()||midi["tracks"].size()==1,"Target track requires a single musical MIDI track");
        if(flag(a,"adoptClock",p["clips"].empty()&&at==0)) {
            require(at==0,"Imported clock map requires tick 0");p["tempo"]=midi["tempo"];p["meter"]=midi["meter"];
        }
        p["imports"].push_back({{"id",origin},{"bytes",b64(bytes)},{"name",a.contains("path")?name(fileArg(a).filename()):"Inline MIDI"}});
        J ids=arr();
        for(auto& s:midi["tracks"]) {
            auto track=target;
            if(track.empty()){
                auto t=newTrack(str(s,"name"),"instrument",unsigned(p["tracks"].size()));track=str(t,"id");p["tracks"].push_back(t);
            }
            s["origin"]=origin;p["sources"].push_back(s);
            auto c=makeClip(p,{{"track",track},{"source",s["id"]},{"tick",at}});p["clips"].push_back(c);
            ids.push_back({{"track",track},{"source",s["id"]},{"clips",flag(a,"splitBars")?split(p,c):J::array({c["id"]})}});
        }
        return {{"import",origin},{"tracks",ids},{"warnings",midi["warnings"]}};
    }
    if(n=="plugin_add") {
        auto& t=pluginDestination(p,a);
        auto added=prepared?*prepared:addPluginState(a);
        auto id=added["instance"]["id"];
        if(a["role"]=="instrument")t["instrument"]=std::move(added["instance"]);
        else t["inserts"].push_back(std::move(added["instance"]));
        return {{"plugin",id},{"parameterCount",added["parameterCount"]}};
    }
    if(n=="plugin_remove") {
        auto id=str(a,"plugin");J* t=nullptr;auto& x=inst(p,id,&t);
        if(&x==&(*t)["instrument"])(*t)["instrument"]=nullptr;else remove((*t)["inserts"],id);
        erase((*t)["automation"],[&](auto& l){return str(l,"target").starts_with("plugin:"+id+":");});
        releasePlugin(id);return {{"plugin",id}};
    }
    if(n=="plugin_move") {
        auto id=str(a,"plugin");J* row=nullptr;auto& instance=inst(p,id,&row);
        require(&instance!=&(*row)["instrument"],"The instrument must precede inserts");
        auto& list=(*row)["inserts"];
        auto it=std::find_if(list.begin(),list.end(),[&](const J& x){return x["id"]==id;});
        int current=int(it-list.begin()),next=int(integer(a,"position",current,0,int64_t(list.size())-1));
        auto moved=*it;list.erase(it);list.insert(list.begin()+next,std::move(moved));
        return {{"plugin",id},{"position",next}};
    }
    if(n=="plugin_bypass") {
        auto& x=inst(p,str(a,"plugin"));x["bypass"]=a["bypass"];return {{"plugin",x["id"]}};
    }
    if(n=="plugin_set") {
        auto& x=inst(p,str(a,"plugin"));const auto info=inspectPlugin(x);
        for(auto& [k,v]:a["values"].items()) {
            bool writable=std::any_of(info["parameters"].begin(),info["parameters"].end(),[&](const auto& item) {
                return std::to_string(item["id"].template get<uint32_t>())==k&&!flag(item,"readOnly");
            });
            require(writable,"Unknown or read-only plug-in parameter: "+k);
            require(v.is_number()&&v.get<double>()>=0&&v.get<double>()<=1,"Plug-in parameter values must be between 0 and 1");
        }
        x["parameters"]=merge(x["parameters"],a["values"]);return {{"plugin",x["id"]},{"parameters",x["parameters"]}};
    }
    if(n=="plugin_gui_commit") {
        auto& plug=inst(p,str(a,"plugin"));
        auto captured=prepared?*prepared:pluginEditor(plug,"gui_commit",a);
        plug["state"]=captured.at("state");plug["parameters"]=captured.at("parameters");
        return {{"plugin",plug["id"]},{"captured",true}};
    }
    if(n=="plugin_preset_load") {
        auto& x=inst(p,str(a,"plugin"));auto doc=J::parse(read(fileArg(a),34*1024*1024));
        require((doc["format"]=="tbda.vst3-preset"||doc["format"]=="tessera.vst3-preset")&&doc["version"]==1&&doc["class"]==x["class"],"Incompatible VST3 preset");
        x["state"]=doc.at("state");x["parameters"]=doc.at("parameters");
        return {{"plugin",x["id"]}};
    }
    throw std::runtime_error("Tool cannot be used as an edit");
}
J Engine::run(std::string_view n,const J& a) {
    if(n=="session_status")return status(false);
    if(n=="clip_midi_get") {
        const auto& c=lookup(project["clips"],str(a,"clip"));const auto& src=lookup(project["sources"],str(c,"source"));
        return {{"clip",c},{"notes",src["notes"]},{"cc",src["cc"]},{"revision",project["revision"]}};
    }
    if(n=="session_get") {
        J copy=project;
        if(!flag(a,"includeOriginals"))for(auto& x:copy["imports"])x.erase("bytes");
        return copy;
    }
    if(n=="session_audit_get") {
        size_t id=integer(a,"entry",0,1,9007199254740991LL);
        auto match=auditPayloads.find(id);
        if(match==auditPayloads.end()) {
            for(auto& e:log)if(e["entry"]==id)return e;
            throw std::runtime_error("Audit entry has expired");
        }
        return match->second;
    }
    if(n=="session_history") {
        auto len=size_t(integer(a,"limit",50,1,200));J rows=arr();
        for(size_t i=log.size()>len?log.size()-len:0;i<log.size();++i)rows.push_back(log[i]);return {{"entries",rows}};
    }
    if(n=="session_new"){replace(flag(a,"demo")?demo():validated(blank(str(a,"title","Untitled session",128))),{},true);return status(false);}
    if(n=="session_open") {
        auto f=fileArg(a);auto p=openProject(f);replace(std::move(p),f,false);return status(false);
    }
    if(n=="session_save") {
        fs::path f=a.contains("path")?fileArg(a):file;require(!f.empty(),"Specify a save path");
        f=projectDestination(std::move(f));
        atomic(f,packDocument(project));currentArchive=checkpoint(project,f,false);file=f;dirty=false;recovered=false;return {{"path",name(f)},{"revision",project["revision"]}};
    }
    if(n=="session_undo"||n=="session_redo") {
        auto& from=n=="session_undo"?undo:redo;auto& to=n=="session_undo"?redo:undo;
        require(!from.empty(),"No edits available");
        J next=unpackDocument(from.back()).at("project");next["revision"]=project["revision"].get<uint64_t>()+1;
        auto prior=takeArchive();currentArchive=checkpoint(next,file,true);
        boundedHistory(to,std::move(prior));project=std::move(next);from.pop_back();
        updatePlayback(false);dirty=true;++serial;cursor=std::min(cursor,endTick(project));return status(false);
    }
    if(n=="session_batch") {
        const auto& ops=a["operations"];
        require(!ops.empty()&&ops.size()<=128,"Batch requires 1–128 edits");
        auto candidate=project;J results=arr();
        for(size_t i=0;i<ops.size();++i) {
            try {
                const auto& op=ops[i];fields(op,{"name","arguments"});auto key=str(op,"name");auto args=op.value("arguments",obj());
                require(mutation(key),"Batch accepts project edits only");check(key,args);
                results.push_back(apply(candidate,key,args));
                candidate=validated(std::move(candidate));
            } catch(const std::exception& e) {throw std::runtime_error("Batch edit "+std::to_string(i+1)+": "+e.what());}
        }
        commit(std::move(candidate));return {{"results",results},{"revision",project["revision"]}};
    }
    if(n=="keyswitch_place"&&!a.contains("key")) {
        auto label=str(a,"articulation");
        require(!label.empty(),"Specify a numeric key or an articulation to resolve");
        auto& x=row(project,str(a,"track"))["instrument"];
        require(!x.is_null(),"Track has no VST3 instrument");
        auto found=resolveKeyswitch(x,a);
        if(found["status"]=="plugin"&&found["keyswitches"].size()==1) {
            const auto& k=found["keyswitches"][0];
            auto remap=k.value("remappedKey",-1);
            if((remap>=0&&remap<=127)||k["minKey"]==k["maxKey"]) {
                auto resolved=a;resolved["key"]=remap>=0&&remap<=127?J(remap):k["minKey"];
                if(!resolved.contains("name"))resolved["name"]=k["title"];
                auto result=run(n,resolved);result["resolution"]=found;return result;
            }
        }
        found["placed"]=false;return found;
    }
    if(mutation(n)) {
        auto candidate=project;auto r=apply(candidate,n,a);
        bool liveMix=n=="track_mix"&&(a.contains("toggle")||
            std::all_of(a["values"].begin(),a["values"].end(),[](const J& value){return value.is_boolean();}));
        commit(std::move(candidate),liveMix);r["revision"]=project["revision"];return r;
    }
    if(n=="settings_get")return settings;
    if(n=="settings_set") {
        auto next=merge(settings,a);
        require(next["theme"]=="dark"||next["theme"]=="light","Theme must be dark or light");
        require(next["language"]=="en"||next["language"]=="ja","Language must be en or ja");
        require(validSnapGrid(next["snapGrid"].get<Tick>()),"Unsupported snap grid");
        save(home()/L"settings.json",next);settings=next;++serial;return settings;
    }
    if(n=="session_shutdown"){
        player.stop();cancelPreview();
        for(auto& [id,job]:exports)job->cancel=true;
        quit=true;return {{"stopping",true}};
    }
    if(n=="synth_get")return row(project,str(a,"track"))["patch"];
    if(n=="synth_schema")return {{"default",patch(obj())},{"mode",{"subtractive","additive","fm","wavetable","noise","modal"}},
        {"wave",{"sine","triangle","saw","square","noise"}},{"envelopeSeconds",{0.001,20}},{"levelAndMix",{0,1}},
        {"cutoffHz",{20,22000}},{"fmRatio",{0.05,16}},{"fmIndex",{0,16}},{"sweepSemitones",{-96,96}},
        {"seed",{0,4294967295LL}},{"tables","1–8 wave frames, 1–64 signed harmonic coefficients per frame"},
        {"harmonics","1–64 signed coefficients from -1 to +1"},
        {"matrixSources",{"lfo","envelope","velocity","key","modwheel","random"}},
        {"matrixTargets",{"pitch","cutoff","amplitude","index","morph","pan"}},{"matrixAmount",{-1,1}}};
    if(n=="midi_export"){auto f=fileArg(a);atomic(f,writeMidi(project));return {{"path",name(f)}};}
    if(n=="midi_original") {
        const auto& x=lookup(project["imports"],str(a,"import"));
        if(a.contains("path")){auto f=fileArg(a);atomic(f,unb64(x["bytes"].get<std::string>()));return {{"path",name(f)}};}
        return {{"name",x["name"]},{"base64",x["bytes"]}};
    }
    if(n=="plugin_scan"){if(flag(a,"refresh",true))discovered=scanPlugins();return {{"modules",discovered}};}
    if(n=="plugin_preset_save") {
        auto& x=inst(project,str(a,"plugin"));auto f=fileArg(a);
        save(f,{{"format","tbda.vst3-preset"},{"version",1},{"class",x["class"]},{"state",x["state"]},{"parameters",x["parameters"]}});
        return {{"path",name(f)}};
    }
    if(n=="audio_render_start")return startExport(a);
    if(n=="audio_render_status"||n=="audio_render_cancel") {
        auto id=str(a,"job");auto i=exports.find(id);require(i!=exports.end(),"Unknown render job");
        auto& job=*i->second;std::scoped_lock guard(job.mutex);
        if(n=="audio_render_cancel"&&(job.state["status"]=="queued"||job.state["status"]=="rendering"||job.state["status"]=="writing"))
            job.cancel=true;
        auto copy=job.state;copy["cancelRequested"]=job.cancel.load();return copy;
    }
    if(n=="plugin_performance")return {{"plugins",pluginPerformance()}};
    throw std::runtime_error("Unknown tool: "+std::string(n));
}
namespace {
std::timed_mutex renderGate;
J renderAudio(const J& project,std::string_view n,const J& a,const std::atomic_bool* cancel=nullptr,
              const std::function<void(std::string_view)>& progress={}) {
    std::unique_lock lock(renderGate,std::defer_lock);
    while(!lock.try_lock_for(std::chrono::milliseconds(80)))require(!cancel||!cancel->load(),"Render cancelled");
    require(!cancel||!cancel->load(),"Render cancelled");
        Clock c(project);auto start=int(integer(a,"firstBar",1,1,65536)),bars=int(integer(a,"bars",0,1,1024));
        Tick first=c.bar(start),last=bars?c.bar(start+bars):std::max(endTick(project),c.bar(start+(n=="audio_preview"?2:1)));
        if(n=="audio_preview"&&!bars)last=c.bar(start+2);
        double tail=num(a,"tailSeconds",0,0,20);
        if(n=="audio_render") {
            auto f=fileArg(a);
            const bool stemsRequested=a.contains("stemsDir");
            if(progress)progress("rendering");
            auto audio=render(project,first,last,tail,stemsRequested,cancel);
            require(audio.warnings.empty()||flag(a,"allowPluginFallback"),
                audio.warnings.empty()?"":"VST3 failed; mixdown was not written: "+audio.warnings.front());
            require(!cancel||!cancel->load(),"Render cancelled");
            const double mixPeak=finitePeak(audio.mix);
            double peak=mixPeak;
            if(stemsRequested)for(auto& [id,signal]:audio.stems)peak=std::max(peak,finitePeak(signal));
            constexpr double Ceiling=0.9885530946569389; // -0.1 dBFS
            double gain=flag(a,"protectHeadroom",true)&&peak>Ceiling?Ceiling/peak:1;
            require(peak*gain<=1,"The mix or a stem clips. Enable protectHeadroom or lower the mixer gain");
            J stems=arr();std::vector<std::pair<fs::path,std::string>> targets;
            if(stemsRequested) {
                auto dir=fileArg(a,"stemsDir");int i=0;
                for(auto& t:project["tracks"]) {
                    auto dest=dir/wide(std::to_string(++i)+" "+stemName(str(t,"name"))+".wav");
                    require(_wcsicmp(dest.lexically_normal().c_str(),f.lexically_normal().c_str())!=0,"Master path conflicts with a stem");
                    targets.emplace_back(dest,str(t,"id"));
                }
            }
            if(progress)progress("writing");
            const bool soften=flag(a,"softenEnd",!bars);
            for(auto& [dest,id]:targets) {
                writePcm24(dest,audio.stems.at(id),gain,soften,cancel);stems.push_back({{"track",id},{"path",name(dest)}});
            }
            writePcm24(f,audio.mix,gain,soften,cancel);
            return {{"path",name(f)},{"samples",audio.mix.size()},{"sampleRate",Rate},{"bitsPerSample",24},
                {"mixPeak",mixPeak},{"appliedGainDb",20*std::log10(gain)},{"signalPath","offline-pcm"},{"cacheHits",audio.reusedTracks},
                {"tracksRendered",audio.renderedTracks},{"stems",stems},{"warnings",audio.warnings}};
        }
        auto id=str(a,"track");if(!id.empty()&&id!="master")lookup(project["tracks"],id);else id.clear();
        int points=int(integer(a,"featureFrames",16,1,128));
        fs::path cache;
        if(n=="audio_analyze") {
            J keyProject=project;for(auto k:{"revision","title","imports"})keyProject.erase(k);
            auto signature=J::array({3,keyProject,first,last,tail,id,points});
            auto stamps=[&](const J& t) {
                auto append=[&](const J& q) {
                    if(q.is_null())return;
                    auto f=path(str(q,"path"));std::error_code ec;
                    if(fs::is_directory(f,ec)) {
                        auto dir=f/L"Contents"/L"x86_64-win";
                        for(auto it=fs::directory_iterator(dir,ec);!ec&&it!=fs::directory_iterator();it.increment(ec))
                            if(it->path().extension()==L".vst3"){f=it->path();break;}
                    }
                    auto tm=fs::last_write_time(f,ec);
                    signature.push_back(ec?J(nullptr):J(tm.time_since_epoch().count()));
                };
                append(t["instrument"]);for(auto& p:t["inserts"])append(p);
            };
            stamps(project["master"]);for(auto& t:project["tracks"])stamps(t);
            cache=home()/L"analysis"/wide(digest(signature.dump())+".json");
            if(fs::exists(cache))try{auto r=J::parse(read(cache));r["cached"]=true;return r;}catch(const std::exception&){}
        } else if(!a.contains("path")) {
            require(c.seconds(last)-c.seconds(first)+tail<=35,"Inline preview is limited to 35 seconds; specify path for longer previews");
        }
        auto audio=render(project,first,last,tail,!id.empty(),cancel);auto& signal=id.empty()?audio.mix:audio.stems.at(id);
        if(n=="audio_analyze") {
            auto data=analyse(signal,points);data["firstTick"]=first;data["endTick"]=last;data["cached"]=false;data["cacheHits"]=audio.reusedTracks;data["warnings"]=audio.warnings;
            if(audio.warnings.empty()){save(cache,data);pruneCache(cache.parent_path());}
            return data;
        }
        auto data=wav(signal,true);
        J r={{"encoding","ima-adpcm-wav"},{"sampleRate",Rate},{"channels",2},{"seconds",signal.size()/double(Rate)},{"warnings",audio.warnings}};
        if(a.contains("path")){auto f=fileArg(a);atomic(f,data);r["path"]=name(f);}
        else r["audioBase64"]=b64(data);
        return r;
}
J shortPayload(const J& value) {
    if(value.is_null())return nullptr;
    auto text=value.dump();
    constexpr size_t limit=32768;
    if(text.size()<=limit)return value;
    return {{"truncated",true},{"bytes",text.size()}};
}
}
J Engine::startExport(const J& a) {
    for(auto& [id,entry]:exports) {
        std::scoped_lock guard(entry->mutex);
        const auto status=entry->state["status"];
        require(status=="complete"||status=="failed"||status=="cancelled","An export is already queued or running");
    }
    if(exportOrder.size()>=12){exports.erase(exportOrder.front());exportOrder.erase(exportOrder.begin());}
    auto id=token();
    auto owned=std::make_unique<ExportTask>();auto job=owned.get();
    job->state={{"job",id},{"status","queued"},{"revision",project["revision"]}};
    auto snapshot=project;
    exportOrder.push_back(id);exports.emplace(id,std::move(owned));
    job->thread=std::jthread([job,data=std::move(snapshot),a] {
        auto start=std::chrono::steady_clock::now();
        auto phase=[&](std::string_view label){std::scoped_lock guard(job->mutex);job->state["status"]=label;};
        try {
            auto r=renderAudio(data,"audio_render",a,&job->cancel,phase);
            std::scoped_lock guard(job->mutex);job->state["status"]="complete";job->state["result"]=std::move(r);
        } catch(const std::exception& e) {
            std::scoped_lock guard(job->mutex);job->state["status"]=job->cancel?"cancelled":"failed";job->state["error"]=e.what();
        }
        std::scoped_lock guard(job->mutex);
        job->state["milliseconds"]=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    });
    std::scoped_lock guard(job->mutex);return job->state;
}
#include "track_audit.inc"
#include "preview.inc"
J Engine::call(std::string_view n,const J& a,std::string_view origin) {
    std::unique_lock hold(stateMutex);
    bool audit=origin!="ui-poll"&&n!="session_audit_get";
    J event={{"time",timestamp()},{"origin",origin},{"name",n}};
    auto when=std::chrono::steady_clock::now();J out;
    try {
        if(n=="_ui_snapshot"&&origin=="ui-poll") {
            auto serialSeen=integer(a,"serial",-1,-1,9007199254740991LL);
            auto r=status(serialSeen<0||size_t(serialSeen)!=serial);
            r["audit"]=auditCount;r["pluginPerformance"]=pluginPerformance();
            auto known=integer(a,"audit",-1,-1,9007199254740991LL);
            if(known<0||size_t(known)!=auditCount)r["log"]=log;
            if(!exportOrder.empty()) {
                auto& job=*exports.at(exportOrder.back());
                std::scoped_lock guard(job.mutex);r["exportJob"]=job.state;
            }
            return {{"value",r}};
        }
        check(n,a);
        if(n=="track_audit") {
            auto snapshot=project;
            hold.unlock();
            try {
                if(flag(a,"probe",a.contains("probeKeys"))) {
                    std::scoped_lock gate(renderGate);
                    out={{"value",auditTracks(snapshot,a)}};
                } else out={{"value",auditTracks(snapshot,a)}};
            }catch(...){hold.lock();throw;}
            hold.lock();
        } else if(n=="audio_render"||n=="audio_analyze"||n=="audio_preview") {
            auto snapshot=project;
            hold.unlock();
            try{out={{"value",renderAudio(snapshot,n,a)}};}
            catch(...){hold.lock();throw;}
            hold.lock();
        } else if(n=="plugin_add"||n=="plugin_gui_commit") {
            auto projectId=project["id"];
            J plug,prepared;
            if(n=="plugin_add")pluginDestination(project,a);
            else plug=inst(project,str(a,"plugin"));
            hold.unlock();
            try{
                prepared=n=="plugin_add"?addPluginState(a):pluginEditor(plug,"gui_commit",a);
            }catch(...){hold.lock();throw;}
            hold.lock();
            require(project["id"]==projectId,"The project changed while preparing the plug-in");
            if(n=="plugin_gui_commit")require(inst(project,str(a,"plugin"))==plug,"The plug-in changed while capturing its editor");
            auto candidate=project;auto answer=apply(candidate,n,a,&prepared);
            commit(std::move(candidate));answer["revision"]=project["revision"];out={{"value",std::move(answer)}};
        } else if(n=="plugin_probe"||n=="plugin_parameters"||n=="keyswitch_resolve"||n.starts_with("plugin_gui_")) {
            J instance;
            if(n=="plugin_probe")instance={{"path",name(fileArg(a))}};
            else if(n=="keyswitch_resolve") {
                instance=row(project,str(a,"track"))["instrument"];
                require(!instance.is_null(),"Track has no VST3 instrument");
            } else instance=inst(project,str(a,"plugin"));
            hold.unlock();
            try {
                J answer;
                if(n=="keyswitch_resolve")answer=resolveKeyswitch(instance,a);
                else if(n.starts_with("plugin_gui_"))answer=pluginEditor(instance,n.substr(7),a);
                else {
                    answer=inspectPlugin(instance);
                    if(n=="plugin_probe")answer["path"]=instance["path"];
                    else {answer.erase("state");answer.erase("keyswitches");}
                }
                out={{"value",answer}};
            }catch(...){hold.lock();throw;}
            hold.lock();
        } else if(n=="transport_play"||n=="transport_seek"||n=="transport_stop")out={{"value",transport(n,a,hold)}};
        else {
            out={{"value",run(n,a)}};
            if(n=="session_open"&&origin=="ui"&&endTick(project)>0)queuePreview();
        }
        event["ok"]=true;
    } catch(const std::exception& e) {out={{"error",e.what()}};event["ok"]=false;event["message"]=e.what();}
    if(audit) {
        event["ms"]=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-when).count();
        event["entry"]=++auditCount;
        if(origin=="mcp"||origin=="cli") {
            auto body=event;
            body["request"]=shortPayload(a);body["response"]=shortPayload(out);
            auditPayloads.emplace(auditCount,std::move(body));
        }
        log.push_back(event);
        if(log.size()>120) {
            if(log.front().contains("entry"))auditPayloads.erase(log.front()["entry"].get<size_t>());
            log.erase(log.begin());
        }
    }
    return out;
}
}
