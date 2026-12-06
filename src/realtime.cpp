#include "audio.hpp"
#include "vst.hpp"
#include <deque>
#include <future>

namespace te {
namespace {
#include "fader.inc"

size_t sampleAt(const Clock& clock,Tick tick){return size_t(std::llround(clock.seconds(tick)*Rate));}

struct Delay {
    Audio frames;
    size_t cursor=0;
    void sum(std::span<Frame> to,std::span<const Frame> from,float scale,bool jump) {
        if(jump){std::fill(frames.begin(),frames.end(),Frame{});cursor=0;}
        if(frames.empty()) {
            for(size_t i=0;i<to.size();++i){to[i].l+=from[i].l*scale;to[i].r+=from[i].r*scale;}
            return;
        }
        for(size_t i=0;i<to.size();++i) {
            auto& sample=frames[cursor];
            to[i].l+=sample.l*scale;to[i].r+=sample.r*scale;
            sample=from[i];
            if(++cursor==frames.size())cursor=0;
        }
    }
};
struct Route {
    size_t source=0;
    bool pre=false;
    float scale=1;
    Delay delay;
};
struct Stage {
    std::string name;
    std::shared_ptr<LivePlugin> plugin;
    bool instrument=false;
    bool warned=false;
};
struct ReverseRange {
    size_t first;
    Audio audio;
};
struct Node {
    std::string id,name;
    Fader fader;
    std::unique_ptr<SynthStream> synth;
    std::vector<Stage> stages;
    std::vector<Route> inputs;
    std::vector<ReverseRange> reversed;
    size_t dependency=0,latency=0,instrumentLatency=0;
    float lastGain=0;
    bool started=false;
    std::array<Frame,PlaybackBlock> signal{},post{};
    Node(const J& row,const Clock& clock):id(str(row,"id")),name(str(row,"name")),fader(row,clock){}
};
}

PlaybackGains playbackGains(const J& p) {
    std::map<std::string,std::vector<std::string>> upstream,downstream;
    std::set<std::string> solo,live;
    for(auto& t:p["tracks"]) {
        auto id=str(t,"id");
        auto route=[&](std::string to){upstream[to].push_back(id);downstream[id].push_back(std::move(to));};
        route(str(t,"output"));
        for(auto& s:t["sends"])route(str(s,"bus"));
        if(flag(t,"solo"))solo.insert(std::move(id));
    }
    auto visit=[](const std::string& id,auto& links,auto& seen,auto&& recurse)->void {
        if(seen.insert(id).second)for(auto& next:links[id])recurse(next,links,seen,recurse);
    };
    if(!solo.empty()) {
        std::set<std::string> sources;
        for(auto& id:solo)visit(id,upstream,sources,visit);
        for(auto& id:sources)visit(id,downstream,live,visit);
    }
    PlaybackGains out;
    auto set=[&](const J& t){
        auto id=str(t,"id");out[id]=(!flag(t,"mute")&&(solo.empty()||live.contains(id)))?1.f:0.f;
    };
    for(auto& t:p["tracks"])set(t);
    set(p["master"]);
    return out;
}

struct RealtimeGraph::Impl {
    Clock clock;
    size_t end=0;
    std::vector<Node> nodes;
    std::vector<std::vector<size_t>> layers;
    std::mutex warningMutex;
    std::vector<std::string> messages;
    const size_t master;
    bool firstBlock=true,external=false;

    Impl(const J& project,const std::atomic_bool* cancel):clock(project),
        end(sampleAt(clock,endTick(project))),master(project["tracks"].size()) {
        auto check=[&]{require(!cancel||!cancel->load(),"Playback preparation superseded");};
        std::vector<const J*> rows;
        for(auto& t:project["tracks"])rows.push_back(&t);
        rows.push_back(&project["master"]);
        nodes.reserve(rows.size());
        std::map<std::string,size_t> ids;
        for(auto row:rows){ids[str(*row,"id")]=nodes.size();nodes.emplace_back(*row,clock);}
        std::vector<Sequence> sequences(master+1);
        struct Task {size_t node,stage;const J* plug;bool instrument;};
        std::vector<Task> tasks;
        for(size_t i=0;i<rows.size();++i) {
            const auto& row=*rows[i];auto& node=nodes[i];
            if(i!=master) {
                auto route=[&](const std::string& destination,bool pre,float gain){
                    nodes.at(ids.at(destination)).inputs.push_back({i,pre,gain,{}});
                };
                route(str(row,"output"),false,1.f);
                for(auto& send:row["sends"])route(str(send,"bus"),flag(send,"pre"),float(amplitude(send["gain"])));
            }
            auto add=[&](const J& plug,bool instrument) {
                if(plug.is_null()||flag(plug,"bypass"))return;
                tasks.push_back({i,node.stages.size(),&plug,instrument});
                node.stages.push_back({str(plug,"name"),{},instrument});
            };
            if(row["kind"]=="instrument") {
                sequences[i]=sequence(project,row);
                const auto& seq=sequences[i];
                if(!seq.notes.empty()||!seq.cc.empty()) {
                    add(row["instrument"],true);
                    if(node.stages.empty())node.synth=std::make_unique<SynthStream>(row,seq,clock);
                }
            }
            for(auto& effect:row["inserts"])add(effect,false);
        }
        external=!tasks.empty();
        std::atomic_size_t task=0;
        std::vector<std::future<void>> setup;
        for(size_t i=0;i<std::min<size_t>(4,tasks.size());++i)setup.push_back(std::async(std::launch::async,[&] {
            for(size_t n=task++;n<tasks.size();n=task++) {
                check();
                auto job=tasks[n];auto& node=nodes[job.node];auto& stage=node.stages[job.stage];
                try {stage.plugin=prepareLivePlugin(*job.plug,*rows[job.node],project,
                    job.instrument?sequences[job.node]:Sequence{},cancel);}
                catch(const std::exception& e){check();stage.warned=true;warn(node,stage,e.what());}
            }
        }));
        for(auto& worker:setup)worker.get();
        check();
        for(size_t i=0;i<master;++i)prepareReverse(project,*rows[i],nodes[i],cancel);
        order();
        end+=size_t(Rate*0.6)+nodes[master].latency;
    }
    void warn(const Node& node,const Stage& stage,std::string_view error) {
        std::scoped_lock lock(warningMutex);
        messages.push_back(node.name+" / "+stage.name+": "+std::string(error));
    }
    void prepareReverse(const J& p,const J& row,Node& node,const std::atomic_bool* cancel) {
        std::vector<std::pair<Tick,Tick>> spans;
        for(auto& clip:p["clips"])if(clip["track"]==row["id"]&&flag(clip,"reverseAudio")) {
            Tick from=clip["tick"],to=from+clip["length"].get<Tick>();spans.emplace_back(from,to);
        }
        if(spans.empty())return;
        std::sort(spans.begin(),spans.end());
        auto isolated=blank();
        isolated["tempo"]=p["tempo"];isolated["meter"]=p["meter"];isolated["sources"]=p["sources"];
        auto dry=row;dry["inserts"]=arr();dry["gain"]=0;dry["pan"]=0;dry["mute"]=false;dry["solo"]=false;
        dry["output"]="master";dry["sends"]=arr();
        std::erase_if(dry["automation"].get_ref<J::array_t&>(),[](auto& lane){return lane["target"]=="gain"||lane["target"]=="pan";});
        isolated["tracks"].push_back(std::move(dry));
        for(auto& clip:p["clips"])if(clip["track"]==row["id"])isolated["clips"].push_back(clip);
        size_t first=sampleAt(clock,spans.front().first);
        auto rendered=render(isolated,spans.front().first,spans.back().second,0,false,cancel);
        for(auto& warning:rendered.warnings)messages.push_back(std::move(warning));
        if(!rendered.warnings.empty())return;
        for(auto [a,b]:spans) {
            size_t begin=sampleAt(clock,a),finish=sampleAt(clock,b);
            node.reversed.push_back({begin,Audio(rendered.mix.begin()+begin-first,rendered.mix.begin()+finish-first)});
        }
    }
    void order() {
        std::vector<std::vector<size_t>> outputs(nodes.size());
        std::vector<size_t> degrees(nodes.size());
        std::vector<size_t> ready;
        for(size_t i=0;i<nodes.size();++i) {
            auto& node=nodes[i];degrees[i]=node.inputs.size();
            if(!degrees[i])ready.push_back(i);
            for(auto& r:node.inputs)outputs[r.source].push_back(i);
        }
        size_t processed=0,delayFrames=0;
        while(!ready.empty()) {
            auto& layer=layers.emplace_back(std::move(ready));ready.clear();
            for(auto i:layer) {
                ++processed;
                auto& node=nodes[i];
                for(auto& r:node.inputs)node.dependency=std::max(node.dependency,nodes[r.source].latency);
                for(auto& r:node.inputs) {
                    auto needed=node.dependency-nodes[r.source].latency;
                    delayFrames+=needed;
                    require(delayFrames<=Rate*240,"Realtime latency compensation exceeds the memory limit");
                    r.delay.frames.resize(needed);
                }
                node.latency=node.dependency;
                for(auto& stage:node.stages)if(stage.plugin) {
                    node.latency+=stage.plugin->latency();
                    if(stage.instrument)node.instrumentLatency=stage.plugin->latency();
                }
                for(auto j:outputs[i])if(--degrees[j]==0)ready.push_back(j);
            }
        }
        require(processed==nodes.size(),"Realtime routing must be acyclic");
    }
    void reverse(Node& node,size_t at,size_t count) {
        for(auto& part:node.reversed) {
            size_t first=part.first+node.instrumentLatency;
            size_t lo=std::max(at,first),hi=std::min(at+count,first+part.audio.size());
            if(lo<hi)std::copy_n(part.audio.begin()+lo-first,hi-lo,node.signal.begin()+lo-at);
        }
    }
    void process(size_t at,std::span<Frame> out,const PlaybackGains& gains,bool jump) {
        bool reset=jump||firstBlock;firstBlock=false;
        const auto count=out.size();
        for(auto& layer:layers) {
            size_t passes=0;
            for(auto i:layer) {
                auto& node=nodes[i];auto signal=std::span(node.signal).first(count);
                std::fill(signal.begin(),signal.end(),Frame{});
                for(auto& r:node.inputs) {
                    auto& source=nodes[r.source];
                    r.delay.sum(signal,std::span(r.pre?source.signal:source.post).first(count),r.scale,reset);
                }
                if(node.synth)node.synth->process(at,signal,reset);
                if(node.stages.empty()||!node.stages.front().instrument)reverse(node,at,count);
                passes=std::max(passes,node.stages.size());
            }
            for(size_t p=0;p<passes;++p) {
                for(auto i:layer) {
                    auto& node=nodes[i];
                    if(p<node.stages.size())if(auto& plugin=node.stages[p].plugin)
                        plugin->begin(at,std::span(node.signal).first(count),reset);
                }
                for(auto i:layer) {
                    auto& node=nodes[i];if(p>=node.stages.size())continue;
                    auto& stage=node.stages[p];
                    if(stage.plugin&&!stage.plugin->finish(std::span(node.signal).first(count))&&!stage.warned) {
                        stage.warned=true;warn(node,stage,stage.plugin->error());
                    }
                    if(stage.instrument)reverse(node,at,count);
                }
            }
            for(auto i:layer) {
                auto& node=nodes[i];
                float target=0;
                if(auto g=gains.find(node.id);g!=gains.end())target=g->second;
                if(!node.started){node.lastGain=target;node.started=true;}
                for(size_t s=0;s<count;++s) {
                    float gain=std::lerp(node.lastGain,target,std::min(1.f,float(s+1)/(Rate*.004f)));
                    auto f=node.signal[s];node.signal[s]={f.l*gain,f.r*gain};
                    node.post[s]=node.fader.apply(node.signal[s],at+s);
                }
                node.lastGain=target;
            }
        }
        std::copy_n(nodes[master].post.begin(),count,out.begin());
    }
};
RealtimeGraph::RealtimeGraph(const J& project,const std::atomic_bool* cancel):impl(std::make_unique<Impl>(project,cancel)){}
RealtimeGraph::~RealtimeGraph()=default;
size_t RealtimeGraph::length() const{return impl->end;}
size_t RealtimeGraph::latency() const{return impl->nodes[impl->master].latency;}
bool RealtimeGraph::hasPlugins() const{return impl->external;}
void RealtimeGraph::process(size_t first,std::span<Frame> out,const PlaybackGains& gains,bool jump) {
    impl->process(first,out,gains,jump);
}
std::vector<std::string> RealtimeGraph::warnings() const {
    std::scoped_lock lock(impl->warningMutex);
    return impl->messages;
}
}
