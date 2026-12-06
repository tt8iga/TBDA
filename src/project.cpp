#include "project.hpp"
namespace te {
static const char* modes[]={"subtractive","additive","fm","wavetable","noise","modal"};
static const char* waves[]={"sine","triangle","saw","square","noise"};
static const char* targets[]={"pitch","cutoff","amplitude","index","morph","pan"};
static void choice(std::string_view x,std::span<const char* const> options,const char* label) {
    require(std::find(options.begin(),options.end(),x)!=options.end(),std::string("Invalid ")+label);
}
J patch(const J& q) {
    fields(q,{"mode","wave","gain","attack","decay","sustain","release","cutoff","resonance","ratio","index","harmonics","tables","morph","modes","lfo","matrix","seed","noiseColor","sfx","sweep"});
    J p=merge({{"mode","subtractive"},{"wave","sine"},{"gain",0.4},{"attack",0.015},{"decay",0.22},{"sustain",0.72},
        {"release",0.3},{"cutoff",6500},{"resonance",0.12},{"ratio",2.0},{"index",1.3},{"harmonics",{1.0,0.36,0.12}},
        {"tables",{{1.0},{1.0,0.55,0.28,0.14,0.07}}},{"morph",0.25},{"modes",{{{"ratio",1.0},{"gain",1.0},{"decay",0.35}},{{"ratio",2.76},{"gain",0.35},{"decay",0.17}}}},
        {"lfo",{{"hz",1.5},{"wave","sine"}}},{"matrix",arr()},{"seed",20261206},{"noiseColor",0.35},{"sfx",false},{"sweep",0.0}},q);
    choice(str(p,"mode"),modes,"synthesis mode");choice(str(p,"wave"),waves,"waveform");
    for(auto k:{"gain","sustain","resonance","morph","noiseColor"}) num(p,k,0,0,1);
    for(auto k:{"attack","decay","release"}) num(p,k,0,0.001,20);
    num(p,"cutoff",0,20,22000);num(p,"ratio",0,0.05,16);num(p,"index",0,0,16);
    integer(p,"seed",0,0,4294967295LL);num(p,"sweep",0,-96,96);flag(p,"sfx");
    auto harmonics=[](const J& list) {
        require(list.is_array()&&!list.empty()&&list.size()<=64,"Expected 1–64 Fourier coefficients");
        for(const auto& a:list) require(a.is_number() && std::abs(a.get<double>())<=1,"Invalid Fourier coefficient");
    };
    harmonics(p["harmonics"]);
    require(p["tables"].is_array()&&!p["tables"].empty()&&p["tables"].size()<=8,"Expected 1–8 spectral wavetables");
    for(const auto& table:p["tables"])harmonics(table);
    require(p["modes"].is_array()&&!p["modes"].empty()&&p["modes"].size()<=16,"Expected 1–16 resonators");
    for(const auto& m:p["modes"]) {
        fields(m,{"ratio","gain","decay"}); m.at("ratio");m.at("gain");m.at("decay");
        num(m,"ratio",1,0.1,32);num(m,"gain",0,-1,1);num(m,"decay",0.3,0.005,20);
    }
    auto& l=p["lfo"]; fields(l,{"hz","wave"});l.at("hz");l.at("wave");
    num(l,"hz",1,0.01,40);choice(str(l,"wave"),waves,"LFO waveform");
    require(p["matrix"].is_array()&&p["matrix"].size()<=24,"Too many modulation routes");
    constexpr const char* sources[]={"lfo","envelope","velocity","key","modwheel","random"};
    for(const auto& m:p["matrix"]) {
        fields(m,{"source","target","amount"});choice(str(m,"source"),sources,"modulation source");
        choice(str(m,"target"),targets,"modulation target");m.at("amount");num(m,"amount",0,-1,1);
    }
    return p;
}
J newTrack(std::string title,std::string kind,unsigned color) {
    return {{"id",token()},{"name",title},{"kind",kind},{"color",color%6},{"gain",-6.0},{"pan",0.0},{"mute",false},
        {"solo",false},{"output","master"},{"sends",arr()},{"inserts",arr()},{"instrument",nullptr},{"patch",patch(obj())},{"automation",arr()}};
}
J blank(std::string title) {
    auto master=newTrack("Master","master",0);master["id"]="master";master["gain"]=0.0;master["output"]="";
    return {{"format","tbda.session"},{"version",2},{"revision",0},{"id",token()},{"title",title},
        {"tempo",{{{"tick",0},{"bpm",110.0}}}},{"meter",{{{"tick",0},{"beats",4},{"unit",4}}}},
        {"tracks",arr()},{"master",master},{"sources",arr()},{"clips",arr()},{"imports",arr()}};
}
template<class A> static auto& find(A& a,std::string_view id) {
    auto i=std::find_if(a.begin(),a.end(),[&](const auto& x){return x.at("id")==id;});
    require(i!=a.end(),"Unknown ID: "+std::string(id));return *i;
}
J& lookup(J& a,std::string_view id){return find(a,id);}
const J& lookup(const J& a,std::string_view id){return find(a,id);}
static void list(const J& p,const char* key,size_t cap) {
    require(p.at(key).is_array()&&p[key].size()<=cap,std::string("Invalid array: ")+key);
}
static void attrId(const J& x,std::set<std::string>& used) {
    auto id=str(x,"id","",64);require(!id.empty()&&used.insert(id).second,"Empty or duplicate ID");
}
static void plugin(const J& x) {
    fields(x,{"id","path","class","name","state","parameters","bypass"});
    require(!str(x,"path","",32768).empty()&&str(x,"class").size()==32,"Invalid plug-in reference");
    str(x,"name");flag(x,"bypass");
    if(x.contains("state")) {
        fields(x["state"],{"component","controller"});
        str(x["state"],"component","",16*1024*1024);str(x["state"],"controller","",16*1024*1024);
    }
    require(x.at("parameters").is_object()&&x["parameters"].size()<=4096,"Invalid parameter map");
    for(auto& [id,param]:x["parameters"].items()) {
        require(id.size()<=10&&!id.empty()&&std::all_of(id.begin(),id.end(),[](unsigned char c){return c>='0'&&c<='9';})&&
            std::stoull(id)<=UINT32_MAX&&param.is_number()&&param.get<double>()>=0&&param.get<double>()<=1,"Invalid normalized parameter");
    }
}
J validated(J p) {
    fields(p,{"format","version","revision","id","title","tempo","meter","tracks","master","sources","clips","imports"});
    require(p.value("format","")=="tbda.session"&&p.value("version",0)==2,"Unsupported TBDA session version");
    require(!str(p,"title","",128).empty(),"Session title is empty");
    require(!str(p,"id","",64).empty(),"Missing session ID");
    integer(p,"revision",0,0,9007199254740991LL);
    list(p,"tracks",64);list(p,"sources",512);list(p,"clips",4096);list(p,"imports",128);
    list(p,"tempo",1024);list(p,"meter",1024);
    require(!p["tempo"].empty()&&!p["meter"].empty(),"Tempo and time signature must start at tick 0");
    Tick previous=-1;
    for(auto& t:p["tempo"]) {
        fields(t,{"tick","bpm"});Tick at=integer(t,"tick",-1,0,MaxTick);
        require(at>previous&&(previous>=0||at==0),"Tempo starts at tick 0 and must be ordered");
        num(t,"bpm",110,20,400);t.at("bpm");previous=at;
    }
    previous=-1;Tick barLen=1;
    for(auto& t:p["meter"]) {
        fields(t,{"tick","beats","unit"});Tick at=integer(t,"tick",-1,0,MaxTick);
        require(at>previous&&(previous>=0||at==0),"Time signature starts at tick 0 and must be ordered");
        int b=int(integer(t,"beats",4,1,32)),u=int(integer(t,"unit",4,1,32));
        require((u&(u-1))==0,"Time signature denominator must be a power of two");
        require(previous<0||(at-previous)%barLen==0,"Time signature changes must align with a bar");
        barLen=PPQ*4*b/u;previous=at;
    }
    std::set<std::string> trackIds,sourceIds,clipIds,pluginIds,importIds;
    auto track=[&](J& t) {
        fields(t,{"id","name","kind","color","gain","pan","mute","solo","output","sends","inserts","instrument","patch","automation"});
        attrId(t,trackIds);require(!str(t,"name","",128).empty(),"Track name is empty");
        integer(t,"color",0,0,5);num(t,"gain",0,-100,12);num(t,"pan",0,-1,1);flag(t,"mute");flag(t,"solo");
        list(t,"sends",16);list(t,"inserts",8);list(t,"automation",48);
        t["patch"]=patch(t.at("patch"));
        if(!t.at("instrument").is_null()) { require(t.at("kind")=="instrument","Instruments require an instrument track");plugin(t["instrument"]);attrId(t["instrument"],pluginIds);}
        for(auto& ins:t["inserts"]) {plugin(ins);attrId(ins,pluginIds);}
        std::set<std::string> lanes;
        for(auto& lane:t["automation"]) {
            fields(lane,{"target","points"});
            auto target=str(lane,"target");
            require(lanes.insert(target).second,"Duplicate automation lane");
            double low=0,high=1;
            if(target=="gain") {low=-100;high=12;}
            else if(target=="pan")low=-1;
            else if(target=="cutoff"){low=20;high=22000;}
            else {
                bool found=false;
                auto check=[&](const J& x) {
                    if(x.is_null())return;
                    std::string prefix="plugin:"+str(x,"id")+":";
                    if(target.starts_with(prefix)) {
                        auto id=target.substr(prefix.size());
                        found=!id.empty()&&id.size()<=10&&std::all_of(id.begin(),id.end(),[](unsigned char c){return c>='0'&&c<='9';})&&std::stoull(id)<=UINT32_MAX;
                    }
                };
                check(t["instrument"]);for(auto& ins:t["inserts"])check(ins);
                require(found,"Unknown automation target");
            }
            list(lane,"points",4096);Tick last=-1;
            for(auto& point:lane["points"]) {
                fields(point,{"tick","value"});point.at("value");
                Tick tick=integer(point,"tick",-1,0,MaxTick);
                require(tick>last,"Automation timestamps must increase");last=tick;num(point,"value",0,low,high);
            }
        }
    };
    track(p["master"]);
    require(p["master"]["id"]=="master"&&p["master"]["kind"]=="master"&&p["master"]["sends"].empty(),"Invalid master");
    for(auto& t:p["tracks"]) {require(t.at("kind")=="instrument"||t.at("kind")=="bus","Unknown track kind");track(t);}
    size_t originalBytes=0;
    for(auto& origin:p["imports"]) {
        fields(origin,{"id","name","bytes"});attrId(origin,importIds);str(origin,"name", "",4096);originalBytes+=str(origin,"bytes","",16*1024*1024).size();
    }
    require(originalBytes<=48*1024*1024,"Embedded original MIDI data exceeds the session budget");
    size_t eventCount=0;
    for(auto& s:p["sources"]) {
        fields(s,{"id","name","length","notes","cc","origin","trackIndex","sfx","parent"});
        attrId(s,sourceIds); str(s,"name","",128); Tick len=integer(s,"length",0,1,MaxTick);require(len>0,"Source length required");
        auto origin=str(s,"origin");
        if(!origin.empty())require(importIds.contains(origin),"Missing imported original");
        integer(s,"trackIndex",0,0,65535);flag(s,"sfx");str(s,"parent","",64);
        list(s,"notes",200000);list(s,"cc",200000);eventCount+=s["notes"].size()+s["cc"].size();
        for(auto& n:s["notes"]) {
            fields(n,{"tick","length","key","velocity","channel"});n.at("tick");n.at("length");n.at("key");n.at("velocity");
            Tick t=integer(n,"tick",0,0,len-1);
            integer(n,"length",1,1,len-t);integer(n,"key",60,0,127);integer(n,"velocity",100,1,127);integer(n,"channel",0,0,15);
        }
        for(auto& c:s["cc"]) {
            fields(c,{"tick","cc","value","channel"});c.at("tick");c.at("cc");c.at("value");integer(c,"tick",0,0,len-1);
            integer(c,"cc",0,0,127);integer(c,"value",0,0,127);integer(c,"channel",0,0,15);
        }
    }
    require(eventCount<=500000,"Session contains too many MIDI events");
    for(auto& c:p["clips"]) {
        fields(c,{"id","name","source","track","tick","offset","length","transpose","velocity","reverseAudio"});
        attrId(c,clipIds);str(c,"name","",128);
        auto& s=lookup(p["sources"],str(c,"source"));auto& t=lookup(p["tracks"],str(c,"track"));
        require(t["kind"]=="instrument","Clips require an instrument track");
        Tick sl=s["length"];Tick off=integer(c,"offset",0,0,sl-1);c.at("length");
        Tick len=integer(c,"length",1,1,sl-off);integer(c,"tick",0,0,MaxTick-len);
        require(c.contains("tick"),"Clip position required");integer(c,"transpose",0,-48,48);num(c,"velocity",1,0,2);flag(c,"reverseAudio");
    }
    std::map<std::string,int> seen;
    std::function<void(std::string)> walk=[&](std::string id) {
        if(id=="master")return;
        require(seen[id]!=1,"Mixer routing contains a cycle");
        if(seen[id]==2)return;
        seen[id]=1;
        const auto& t=lookup(p["tracks"],id);
        auto target=[&](const std::string& out) {
            require(out=="master"||lookup(p["tracks"],out)["kind"]=="bus","Mixer destination must be a bus or master");walk(out);
        };
        target(str(t,"output"));
        std::set<std::string> sends;
        for(auto& s:t["sends"]) {
            fields(s,{"bus","gain","pre"});auto out=str(s,"bus");
            require(sends.insert(out).second&&out!="master","Sends require unique bus destinations");
            target(out);num(s,"gain",0,-100,12);flag(s,"pre");
        }
        seen[id]=2;
    };
    for(auto& t:p["tracks"])walk(str(t,"id"));
    return p;
}
Clock::Clock(const J& p) {
    for(auto& x:p["tempo"]) {
        Tick t=x["tick"];
        double before=tempos.empty()?0:tempos.back().seconds+(t-tempos.back().tick)*60.0/(PPQ*tempos.back().bpm);
        tempos.push_back({t,x["bpm"],before});
    }
    for(auto& x:p["meter"]) {
        Tick t=x["tick"];int b=x["beats"],u=x["unit"];
        int bar=meters.empty()?1:meters.back().bar+int((t-meters.back().tick)/meters.back().length);
        meters.push_back({t,PPQ*4*b/u,bar,b,u});
    }
}
double Clock::seconds(Tick t)const {
    auto i=std::prev(std::upper_bound(tempos.begin(),tempos.end(),std::max<Tick>(0,t),[](auto at,const auto& x){return at<x.tick;}));
    return i->seconds+(t-i->tick)*60.0/(PPQ*i->bpm);
}
Tick Clock::tick(double s)const {
    auto i=std::prev(std::upper_bound(tempos.begin(),tempos.end(),std::max(0.0,s),[](auto at,const auto& x){return at<x.seconds;}));
    return i->tick+Tick(std::llround((s-i->seconds)*PPQ*i->bpm/60.0));
}
Tick Clock::bar(int n)const {
    require(n>=1,"Bar numbers start at 1");
    auto i=std::prev(std::upper_bound(meters.begin(),meters.end(),n,[](auto at,const auto& x){return at<x.bar;}));
    return i->tick+(n-i->bar)*i->length;
}
int Clock::barAt(Tick t)const {
    auto i=std::prev(std::upper_bound(meters.begin(),meters.end(),std::max<Tick>(0,t),[](auto at,const auto& x){return at<x.tick;}));
    return i->bar+int((t-i->tick)/i->length);
}
double Clock::bpm(Tick t)const {
    return std::prev(std::upper_bound(tempos.begin(),tempos.end(),std::max<Tick>(0,t),[](auto at,const auto& x){return at<x.tick;}))->bpm;
}
int Clock::beats(Tick t)const {
    return std::prev(std::upper_bound(meters.begin(),meters.end(),std::max<Tick>(0,t),[](auto at,const auto& x){return at<x.tick;}))->beats;
}
int Clock::unit(Tick t)const {
    return std::prev(std::upper_bound(meters.begin(),meters.end(),std::max<Tick>(0,t),[](auto at,const auto& x){return at<x.tick;}))->unit;
}
Tick endTick(const J& p) {
    Tick end=0;for(auto& c:p["clips"])end=std::max(end,c["tick"].get<Tick>()+c["length"].get<Tick>());
    return end;
}
Sequence sequence(const J& p,const J& track) {
    Sequence r;
    struct Region {std::string source;Tick at,offset,length;int transpose;double velocity;};
    std::vector<Region> regions;
    for(auto& c:p["clips"])if(c["track"]==track["id"])
        regions.push_back({str(c,"source"),c["tick"],c.value("offset",Tick(0)),c["length"],c.value("transpose",0),c.value("velocity",1.0)});
    std::stable_sort(regions.begin(),regions.end(),[](const auto& a,const auto& b){return a.at<b.at;});
    // Adjacent slices of the same source reproduce the original sustained notes and CC.
    std::vector<Region> runs;
    for(auto& c:regions) {
        if(!runs.empty()) {
            auto& before=runs.back();
            if(before.source==c.source&&before.transpose==c.transpose&&before.velocity==c.velocity&&
                before.at+before.length==c.at&&before.offset+before.length==c.offset) {
                before.length+=c.length;continue;
            }
        }
        runs.push_back(c);
    }
    for(auto& c:runs) {
        const auto& s=lookup(p["sources"],c.source);
        Tick offset=c.offset,start=c.at,end=offset+c.length;
        int transpose=c.transpose;double velocity=c.velocity;
        for(auto& n:s["notes"]) {
            Tick begin=n["tick"],stop=begin+n["length"].get<Tick>();
            int key=n["key"],v=int(std::lround(n["velocity"].get<int>()*velocity));key+=transpose;
            if(stop<=offset||begin>=end||v<=0||key<0||key>127)continue;
            Tick at=std::max(begin,offset);
            r.notes.push_back({start+at-offset,std::min(stop,end)-at,key,std::min(v,127),n.value("channel",0)});
        }
        std::map<std::pair<int,int>,std::pair<Tick,int>> carried;
        std::set<std::pair<int,int>> atBoundary;
        for(auto& v:s["cc"]) {
            Tick t=v["tick"];int ch=v.value("channel",0),cc=v["cc"],value=v["value"];
            if(t<offset) {
                auto i=carried.find({ch,cc});
                if(i==carried.end()||t>=i->second.first)carried[{ch,cc}]={t,value};
            } else if(t<end) {
                if(t==offset)atBoundary.insert({ch,cc});
                r.cc.push_back({start+t-offset,ch,cc,value});
            }
        }
        for(auto& [key,v]:carried)if(!atBoundary.contains(key))r.cc.push_back({start,key.first,key.second,v.second});
        require(r.notes.size()+r.cc.size()<=600000,"Expanded arrangement exceeds event budget");
    }
    auto order=[](const auto& a,const auto& b){return a.at<b.at;};
    std::stable_sort(r.notes.begin(),r.notes.end(),order);std::stable_sort(r.cc.begin(),r.cc.end(),order);
    return r;
}
double automation(const J& lanes,std::string_view target,Tick t,double baseline) {
    for(auto& lane:lanes) {
        if(lane["target"]!=target)continue;
        const auto& p=lane["points"];
        if(p.empty()||t<p.front()["tick"].get<Tick>())return baseline;
        auto next=std::upper_bound(p.begin(),p.end(),t,[](Tick x,const J& point){return x<point["tick"].get<Tick>();});
        auto prev=std::prev(next);
        double value=(*prev)["value"];
        if(next==p.end())return value;
        double progress=double(t-(*prev)["tick"].get<Tick>())/((*next)["tick"].get<Tick>()-(*prev)["tick"].get<Tick>());
        return std::lerp(value,(*next)["value"].get<double>(),progress);
    }
    return baseline;
}
}
