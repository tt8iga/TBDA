#include "audio.hpp"
#include "vst.hpp"
#include <deque>
#include <list>
#include <future>
namespace te {
namespace {
using Signal=std::shared_ptr<const Audio>;
struct Entry {std::string key;Signal signal;};
std::mutex cacheMutex;
std::list<Entry> cache;
size_t cacheBytes=0;
constexpr size_t CacheLimit=96*1024*1024;
Signal cached(const std::string& key) {
    std::scoped_lock lock(cacheMutex);
    auto it=std::find_if(cache.begin(),cache.end(),[&](const auto& a){return a.key==key;});
    if(it==cache.end())return {};
    cache.splice(cache.begin(),cache,it);return cache.front().signal;
}
void remember(std::string key,Signal audio) {
    const size_t bytes=audio->size()*sizeof(Frame);
    if(bytes>CacheLimit/2)return;
    std::scoped_lock lock(cacheMutex);
    if(std::any_of(cache.begin(),cache.end(),[&](const auto& entry){return entry.key==key;}))return;
    while(!cache.empty()&&cacheBytes+bytes>CacheLimit) {
        cacheBytes-=cache.back().signal->size()*sizeof(Frame);cache.pop_back();
    }
    cache.push_front({std::move(key),std::move(audio)});cacheBytes+=bytes;
}
std::string vstStamp(const J& p) {
    if(p.is_null()||flag(p,"bypass"))return {};
    std::error_code ec;
    auto f=path(str(p,"path"));
    if(fs::is_directory(f,ec)) {
        const auto bundle=f/L"Contents"/L"x86_64-win";
        for(auto it=fs::directory_iterator(bundle,ec);!ec&&it!=fs::directory_iterator();it.increment(ec))
            if(it->path().extension()==L".vst3"){f=it->path();break;}
    }
    auto stamp=fs::last_write_time(f,ec);
    return ec?"missing:"+name(f):std::to_string(stamp.time_since_epoch().count());
}
std::string signalKey(const J& p,const J& t,size_t frames,bool fx) {
    auto id=str(t,"id");
    J key=J::array({3,frames,p["tempo"],p["meter"],t["patch"],t["instrument"],vstStamp(t["instrument"])});
    if(fx) {
        key.push_back(t["inserts"]);
        for(auto& plugin:t["inserts"])key.push_back(vstStamp(plugin));
    }
    for(auto& lane:t["automation"]) {
        auto target=str(lane,"target");
        if(target=="cutoff"||(fx&&target.starts_with("plugin:"))||
            (!t["instrument"].is_null()&&target.starts_with("plugin:"+str(t["instrument"],"id")+":")))key.push_back(lane);
    }
    std::set<std::string> sources;
    for(auto& c:p["clips"])if(c["track"]==id) {
        sources.insert(str(c,"source"));
        key.push_back(J::array({c["source"],c["tick"],c["offset"],c["length"],c["transpose"],c["velocity"],flag(c,"reverseAudio")}));
    }
    for(auto& s:p["sources"])if(sources.contains(str(s,"id")))
        key.push_back(J::array({s["id"],s["notes"],s["cc"]}));
    return digest(key.dump());
}
void add(Audio& dest,const Audio& src,double gain=1) {
    if(gain==0)return;
    if(dest.empty())dest.resize(src.size());
    if(gain==1){for(size_t i=0;i<src.size();++i){dest[i].l+=src[i].l;dest[i].r+=src[i].r;}return;}
    auto scalar=float(gain);
    for(size_t i=0;i<src.size();++i){dest[i].l+=src[i].l*scalar;dest[i].r+=src[i].r*scalar;}
}
#include "fader.inc"
}
void clearRenderCache(){std::scoped_lock lock(cacheMutex);cache.clear();cacheBytes=0;}
Render render(const J& p,Tick first,Tick limit,double tail,bool wantStems,const std::atomic_bool* cancel) {
    require(first>=0&&limit>first&&limit<=MaxTick&&tail>=0&&tail<=20,"Invalid render range");
    const auto check=[&]{require(!cancel||!cancel->load(),"Render cancelled");};
    Clock clock(p);
    auto begin=size_t(std::llround(clock.seconds(first)*Rate));
    auto end=size_t(std::llround((clock.seconds(limit)+tail)*Rate));
    require(end>begin&&end<=MaxFrames,"Rendering from project start exceeds the 300-second limit");
    size_t dspFrames=end;
    for(auto& c:p["clips"])if(flag(c,"reverseAudio")) {
        Tick a=c["tick"],b=a+c["length"].get<Tick>();
        if(clock.seconds(a)*Rate<end)dspFrames=std::max(dspFrames,size_t(std::llround(clock.seconds(b)*Rate)));
    }
    require(dspFrames<=MaxFrames,"Reversed audio exceeds the render limit");
    const auto& tracks=p["tracks"];
    require(!wantStems||(end-begin)*tracks.size()<=Rate*900,"Stem output exceeds the memory budget; render shorter ranges");
    require(dspFrames*std::max<size_t>(1,std::count_if(tracks.begin(),tracks.end(),[](const J& t){return t["kind"]=="bus";}))<=Rate*1800,
        "Bus routing exceeds render memory budget");
    Render result;result.start=first;result.end=limit;
    std::set<std::string> live,solo;
    std::map<std::string,std::vector<std::string>> downstream,upstream;
    std::map<std::string,size_t> degree;
    std::map<std::string,const J*> nodes{{"master",&p["master"]}};
    std::map<std::string,Audio> buffers;
    for(auto& track:tracks) {
        auto id=str(track,"id");nodes[id]=&track;degree[id]+=0;
        if(flag(track,"solo"))solo.insert(id);
        auto route=[&](std::string to){downstream[id].push_back(to);upstream[to].push_back(id);++degree[to];};
        route(str(track,"output"));
        for(auto& s:track["sends"])route(str(s,"bus"));
    }
    degree["master"]+=0;
    auto traverse=[](const std::string& start,auto& edges,std::set<std::string>& dest,auto&& self)->void {
        if(!dest.insert(start).second)return;
        for(auto& id:edges[start])self(id,edges,dest,self);
    };
    if(solo.empty())for(auto& [id,t]:nodes)live.insert(id);
    else {
        std::set<std::string> upstreamSolo;
        for(auto& id:solo)traverse(id,upstream,upstreamSolo,traverse);
        for(auto& id:upstreamSolo)traverse(id,downstream,live,traverse);
    }
    std::deque<std::string> q;
    for(auto& [id,d]:degree)if(!d)q.push_back(id);
    struct Prepared {
        Signal signal;
        std::vector<std::string> warnings;
        size_t hits=0,rendered=0;
    };
    auto prepare=[&](const J& track,Audio owned) {
        Prepared data;
        const bool instrument=track["kind"]=="instrument";
        const bool hasFx=!track["inserts"].empty();
        auto process=[&](const J& plug,const Sequence& seq,const Audio& input)->std::optional<Audio> {
            if(flag(plug,"bypass"))return {};
            check();
            try{return runPlugin(plug,track,p,seq,input,cancel);}
            catch(const std::exception& e) {
                data.warnings.push_back(str(track,"name")+" / "+str(plug,"name")+": "+e.what());check();
                return {};
            }
        };
        std::string key;
        if(instrument) {
            key=signalKey(p,track,dspFrames,true);
            if(auto hit=cached(key))return Prepared{hit,{},1,0};
            auto dryKey=hasFx?signalKey(p,track,dspFrames,false):key;
            if(auto dry=cached(dryKey)) {data.signal=dry;++data.hits;}
            else {
                ++data.rendered;
                auto seq=sequence(p,track);
                Tick boundary=clock.tick(double(dspFrames)/Rate);
                std::erase_if(seq.notes,[&](const auto& note){return note.at>=boundary;});
                std::erase_if(seq.cc,[&](const auto& cc){return cc.at>=boundary;});
                if(seq.notes.empty()&&seq.cc.empty()) {
                    data.signal=std::make_shared<const Audio>(dspFrames);
                    remember(key,data.signal);return data;
                }
                if(track["instrument"].is_null()||flag(track["instrument"],"bypass"))owned=synth(track,seq,clock,dspFrames);
                else {
                    owned.resize(dspFrames);
                    if(auto processed=process(track["instrument"],seq,owned))owned=std::move(*processed);
                }
                for(auto& clip:p["clips"])if(clip["track"]==track["id"]&&flag(clip,"reverseAudio")) {
                    Tick tick=clip["tick"],finish=tick+clip["length"].get<Tick>();
                    size_t from=std::llround(clock.seconds(tick)*Rate),to=std::llround(clock.seconds(finish)*Rate);
                    if(from>=dspFrames||to>dspFrames)continue;
                    require(to<=owned.size(),"Reverse audio requires the entire source region");
                    std::reverse(owned.begin()+from,owned.begin()+to);
                    size_t fade=std::min<size_t>(Rate/250,(to-from)/2);
                    for(size_t i=0;i<fade;++i) {
                        float g=float(i+1)/float(fade+1);auto& x=owned[from+i];auto& y=owned[to-1-i];
                        x.l*=g;x.r*=g;y.l*=g;y.r*=g;
                    }
                }
                data.signal=std::make_shared<const Audio>(std::move(owned));
                if(data.warnings.empty())remember(dryKey,data.signal);
            }
        } else {
            if(owned.empty())return Prepared{std::make_shared<const Audio>(dspFrames),{},0,0};
            data.signal=std::make_shared<const Audio>(std::move(owned));
        }
        if(hasFx) {
            for(auto& plug:track["inserts"])
                if(auto processed=process(plug,{},*data.signal))data.signal=std::make_shared<const Audio>(std::move(*processed));
            if(instrument&&data.warnings.empty())remember(key,data.signal);
        }
        return data;
    };
    std::map<std::string,std::future<Prepared>> pending;
    // Independent instrument chains can initialize while the first chain is loading samples.
    auto dispatch=[&] {
        for(auto& id:q) {
            if(pending.size()>=3)break;
            const auto& t=*nodes.at(id);
            if(t["kind"]!="instrument"||flag(t,"mute")||!live.contains(id)||pending.contains(id))continue;
            pending.emplace(id,std::async(std::launch::async,[&,track=&t]{return prepare(*track,{});}));
        }
    };
    dispatch();
    while(!q.empty()) {
        check();
        auto id=q.front();q.pop_front();
        for(auto& dest:downstream[id])if(--degree[dest]==0)q.push_back(dest);
        const auto& t=*nodes[id];
        bool mute=flag(t,"mute")||!live.contains(id);
        Audio owned=std::move(buffers[id]);buffers.erase(id);
        if(mute) {
            if(id=="master")result.mix.resize(end-begin);
            else if(wantStems)result.stems[id].resize(end-begin);
            continue;
        }
        Prepared data;
        if(auto it=pending.find(id);it!=pending.end()) {
            data=it->second.get();pending.erase(it);
        } else data=prepare(t,std::move(owned));
        dispatch();
        result.warnings.insert(result.warnings.end(),data.warnings.begin(),data.warnings.end());
        result.reusedTracks+=data.hits;result.renderedTracks+=data.rendered;
        const auto& signal=data.signal;
        const auto& audio=*signal;
        Fader fader(t,clock);
        for(auto& s:t["sends"]) {
            auto dst=str(s,"bus");double send=amplitude(num(s,"gain",0,-100,12));
            if(flag(s,"pre"))add(buffers[dst],audio,send);
            else fader.sum(buffers[dst],audio,send);
        }
        if(id=="master")result.mix=fader.slice(audio,begin);
        else {
            fader.sum(buffers[str(t,"output")],audio);
            if(wantStems)result.stems[id]=fader.slice(audio,begin);
        }
    }
    if(result.mix.size()>end-begin)result.mix.resize(end-begin);
    for(auto& [id,stem]:result.stems)if(stem.size()>end-begin)stem.resize(end-begin);
    require(result.mix.size()==end-begin,"Invalid mixer topology");
    return result;
}
}
