namespace {
class LiveReaper {
    std::mutex mutex;
    std::condition_variable wake;
    std::vector<std::unique_ptr<WorkerClient>> retired;
    std::jthread thread{[this](std::stop_token stop) {
        for(;;) {
            std::vector<std::unique_ptr<WorkerClient>> batch;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock,[&]{return stop.stop_requested()||!retired.empty();});
                batch.swap(retired);
            }
            for(auto& worker:batch)SetEvent(worker->stop.h);
            batch.clear();
            if(stop.stop_requested())return;
        }
    }};
public:
    ~LiveReaper(){thread.request_stop();wake.notify_all();}
    void retire(std::unique_ptr<WorkerClient> worker) {
        if(!worker)return;
        {std::scoped_lock lock(mutex);retired.push_back(std::move(worker));}
        wake.notify_one();
    }
};
LiveReaper& liveReaper(){static LiveReaper reaper;return reaper;}

J pluginRequest(const J& instance,const J& track,const J& project,const Sequence& sequence) {
    J notes=arr(),cc=arr(),automation=arr();
    for(auto& note:sequence.notes)notes.push_back({note.at,note.len,note.key,note.velocity,note.channel});
    for(auto& event:sequence.cc)cc.push_back({event.at,event.channel,event.cc,event.value});
    auto prefix="plugin:"+str(instance,"id")+":";
    for(auto& lane:track["automation"])if(str(lane,"target").starts_with(prefix))automation.push_back(lane);
    return {{"instance",instance},{"clock",{{"tempo",project["tempo"]},{"meter",project["meter"]}}},
        {"automation",std::move(automation)},{"notes",std::move(notes)},{"cc",std::move(cc)}};
}
}
struct LivePlugin::Impl {
    std::wstring channel=L"Local\\TBDA.Stream."+wide(token());
    LiveLink link{channel,true};
    std::unique_ptr<WorkerClient> worker;
    std::string label,name,reason;
    uint32_t latency=0,pid=0;
    size_t frames=0;
    double elapsed=0;
    std::chrono::steady_clock::time_point submitted;
    std::atomic_bool failed=false;
    bool active=false,sent=false;
    Impl(J config,const std::atomic_bool* cancel):worker(std::make_unique<WorkerClient>()),
        label(str(config["instance"],"id")),name(str(config["instance"],"name")) {
        config["mode"]="live_open";config["channel"]=utf8(channel);
        auto reply=worker->send(config,90000,cancel);
        latency=reply["latencySamples"];pid=reply["pid"];active=true;
    }
    ~Impl(){liveReaper().retire(std::move(worker));}
    void stats(bool error) {
        std::scoped_lock guard(performanceMutex);
        performance[label]={{"plugin",label},{"name",name},{"error",error},{"workerPid",pid},{"mode","realtime"},
            {"frames",frames},{"milliseconds",elapsed},{"realtimePercent",frames?100.0*elapsed*Rate/(1000*frames):0}};
    }
    bool fail(std::string message) {
        reason=std::move(message);active=false;failed=true;sent=false;
        TerminateProcess(worker->process.h,7);
        stats(true);return false;
    }
};
LivePlugin::LivePlugin(J config,const std::atomic_bool* cancel):impl(std::make_unique<Impl>(std::move(config),cancel)){}
LivePlugin::~LivePlugin()=default;
size_t LivePlugin::latency() const{return impl->latency;}
bool LivePlugin::healthy() const{return !impl->failed;}
const std::string& LivePlugin::error()const{return impl->reason;}
bool LivePlugin::begin(size_t at,std::span<const Frame> input,bool jump) {
    auto& s=*impl;
    if(!s.active)return false;
    if(!s.worker->alive())return s.fail("VST3 realtime worker exited");
    auto& block=*s.link.block;
    block.sample=at;block.count=uint32_t(input.size());block.jump=jump;block.result=0;
    std::copy(input.begin(),input.end(),block.signal.begin());
    s.submitted=std::chrono::steady_clock::now();
    if(!SetEvent(s.link.request.h))return s.fail("Cannot signal VST3 realtime worker");
    s.sent=true;return true;
}
bool LivePlugin::finish(std::span<Frame> output) {
    auto& s=*impl;
    if(!s.sent)return false;
    HANDLE events[]={s.link.reply.h,s.worker->process.h};
    auto spent=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-s.submitted).count();
    // The Windows device queues several blocks, which absorb short vendor CPU spikes.
    constexpr int64_t initialBudget=250,blockBudget=165;
    DWORD wait=DWORD(std::max<int64_t>(0,(s.frames==0?initialBudget:blockBudget)-spent));
    auto status=WaitForMultipleObjects(2,events,FALSE,wait);
    s.sent=false;
    if(status==WAIT_TIMEOUT)return s.fail("VST3 missed the realtime audio deadline");
    if(status!=WAIT_OBJECT_0||s.link.block->result!=1)return s.fail("VST3 realtime processing failed");
    std::copy_n(s.link.block->signal.begin(),output.size(),output.begin());
    s.frames+=output.size();
    s.elapsed+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-s.submitted).count();
    if(s.frames==output.size()||s.frames%Rate<output.size())s.stats(false);
    return true;
}
std::shared_ptr<LivePlugin> prepareLivePlugin(const J& plug,const J& track,const J& project,
                                            const Sequence& sequence,const std::atomic_bool* cancel) {
    static std::mutex mutex;
    static std::map<std::string,std::weak_ptr<LivePlugin>> cache;
    auto request=pluginRequest(plug,track,project,sequence);
    auto signature=digest(request.dump());
    {
        std::scoped_lock guard(mutex);
        std::erase_if(cache,[](const auto& entry){return entry.second.expired();});
        if(auto it=cache.find(signature);it!=cache.end())if(auto old=it->second.lock();old&&old->healthy())return old;
    }
    auto fresh=std::make_shared<LivePlugin>(std::move(request),cancel);
    std::scoped_lock guard(mutex);
    cache[signature]=fresh;
    return fresh;
}
