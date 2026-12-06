namespace {
std::string midiName(int key) {
    static const std::array names{"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    return names[key%12]+std::to_string(key/12-1);
}
struct Energy {
    double rms=0,peak=0;
};
Energy energy(std::span<const Frame> signal) {
    Energy e;
    for(auto f:signal) {
        e.rms+=double(f.l)*f.l+double(f.r)*f.r;
        e.peak=std::max({e.peak,double(std::abs(f.l)),double(std::abs(f.r))});
    }
    if(!signal.empty())e.rms=std::sqrt(e.rms/(2.0*signal.size()));
    return e;
}
double db(double x){return std::round(20*std::log10(std::max(x,1e-6))*10)/10;}
std::vector<int> auditKeys(const J& args,const std::map<int,size_t>& histogram,const Sequence& used) {
    std::vector<int> keys;
    auto add=[&](int key) {
        if(std::find(keys.begin(),keys.end(),key)==keys.end())keys.push_back(key);
    };
    if(args.contains("probeKeys")) {
        const auto& supplied=args["probeKeys"];
        require(!supplied.empty()&&supplied.size()<=24,"Choose 1–24 MIDI notes to probe");
        for(auto& v:supplied) {
            require(v.is_number_integer()&&v>=0&&v<=127,"Probe notes must be MIDI numbers from 0 to 127");
            add(v.get<int>());
        }
    } else if(!histogram.empty()) {
        auto count=size_t(integer(args,"maxProbes",12,1,24));
        add(used.notes.front().key);
        if(keys.size()<count)add(histogram.begin()->first);
        if(keys.size()<count)add(histogram.rbegin()->first);
        std::vector<std::pair<int,size_t>> ranked(histogram.begin(),histogram.end());
        std::stable_sort(ranked.begin(),ranked.end(),[](auto& a,auto& b){return a.second>b.second;});
        for(auto [key,uses]:ranked)if(keys.size()<count)add(key);
        std::sort(keys.begin(),keys.end());
    }
    return keys;
}
J audibleProbes(const J& track,const std::vector<int>& keys,const Sequence& sequence,const J& args) {
    auto channel=int(integer(args,"channel",sequence.notes.empty()?0:sequence.notes.front().channel,0,15));
    auto velocity=int(integer(args,"velocity",96,1,127));
    auto shortProject=blank("Audibility check");
    shortProject["tempo"][0]["bpm"]=60;
    auto dry=track;dry["automation"]=arr();
    Sequence probe;
    constexpr Tick slot=PPQ*5/4,onset=PPQ/4;
    constexpr size_t slotFrames=Rate*5/4,onsetFrames=Rate/4;
    for(size_t i=0;i<keys.size();++i)probe.notes.push_back({Tick(i)*slot+onset,PPQ*7/16,keys[i],velocity,channel});
    Audio audio(slotFrames*keys.size());
    bool external=!track["instrument"].is_null()&&!flag(track["instrument"],"bypass");
    if(external)audio=runPlugin(track["instrument"],dry,shortProject,probe,audio);
    else audio=synth(dry,probe,Clock(shortProject),audio.size());
    J results=arr();
    for(size_t i=0;i<keys.size();++i) {
        auto slotAudio=std::span(audio).subspan(i*slotFrames,slotFrames);
        auto noise=energy(slotAudio.subspan(onsetFrames-Rate/6,Rate/6));
        auto hit=energy(slotAudio.subspan(onsetFrames,Rate*9/10));
        double above=20*std::log10(std::max(hit.rms,1e-6)/std::max(noise.rms,1e-6));
        std::string outcome="inconclusive";
        if(hit.peak<0.00032&&hit.rms<0.0001)outcome="no_response";
        else if(hit.peak>=0.00032&&above>=8)outcome="response";
        results.push_back({{"key",keys[i]},{"note",midiName(keys[i])},{"result",outcome},
            {"peakDbfs",db(hit.peak)},{"rmsDbfs",db(hit.rms)},{"backgroundDbfs",db(noise.rms)}});
    }
    return {{"instrument",external?track["instrument"]["name"]:J("TBDA synth")},{"channel",channel},{"velocity",velocity},
        {"signalPath","dry-instrument-pcm-in-memory"},{"samples",std::move(results)}};
}
J auditTracks(const J& project,const J& args) {
    auto filter=str(args,"track");
    if(!filter.empty())lookup(project["tracks"],filter);
    bool probe=flag(args,"probe",args.contains("probeKeys"));
    require(!probe||!filter.empty(),"Specify one instrument track for acoustic probes");
    Clock clock(project);
    int bar=int(integer(args,"firstBar",1,1,65536));
    Tick start=clock.bar(bar),finish=args.contains("bars")?clock.bar(bar+int(integer(args,"bars",1,1,1024))):endTick(project);
    int low=int(integer(args,"minKey",0,0,127)),high=int(integer(args,"maxKey",127,low,127));
    J tracks=arr();
    auto audible=playbackGains(project);
    for(auto& track:project["tracks"]) {
        auto id=str(track,"id");
        if(!filter.empty()&&id!=filter)continue;
        auto used=sequence(project,track);
        std::erase_if(used.notes,[&](auto& n){return n.at>=finish||n.at+n.len<=start;});
        std::map<int,size_t> pitches;
        std::set<int> channels;
        size_t outside=0,discarded=0;
        for(auto& n:used.notes){++pitches[n.key];channels.insert(n.channel);outside+=n.key<low||n.key>high;}
        for(auto& clip:project["clips"])if(clip["track"]==id) {
            Tick at=clip["tick"],offset=clip["offset"],length=clip["length"];
            auto transposition=clip.value("transpose",0);
            if(!transposition||at>=finish||at+length<=start||clip["velocity"]==0)continue;
            for(auto& n:lookup(project["sources"],str(clip,"source"))["notes"]) {
                int key=n["key"].get<int>()+transposition;
                if(key>=0&&key<=127)continue;
                Tick from=n["tick"],to=from+n["length"].get<Tick>();
                if(std::max({from,offset,start-at+offset})<std::min({to,offset+length,finish-at+offset}))++discarded;
            }
        }
        J counts=arr();
        for(auto [key,count]:pitches)counts.push_back({{"key",key},{"count",count}});
        J info={{"track",id},{"name",track["name"]},{"kind",track["kind"]},{"noteCount",used.notes.size()},
            {"firstNoteTick",used.notes.empty()?J(nullptr):J(used.notes.front().at)},{"channels",channels},{"pitches",std::move(counts)},
            {"low",pitches.empty()?J(nullptr):J(pitches.begin()->first)},{"high",pitches.empty()?J(nullptr):J(pitches.rbegin()->first)},
            {"outsideDeclaredRange",outside},{"discardedByMidiRange",discarded},
            {"audibleByMuteSolo",audible[id]>0},{"masterMute",flag(project["master"],"mute")},
            {"gainDb",track["gain"]},{"output",track["output"]},{"inserts",track["inserts"].size()}};
        if(probe) {
            require(track["kind"]=="instrument","Acoustic probing requires an instrument track");
            auto keys=auditKeys(args,pitches,used);
            if(!keys.empty())try{info["probe"]=audibleProbes(track,keys,used,args);}
            catch(const std::exception& e){info["probe"]={{"error",e.what()}};}
        }
        tracks.push_back(std::move(info));
    }
    return {{"revision",project["revision"]},{"fromTick",start},{"toTick",std::max(start,finish)},
        {"declaredRange",{low,high}},{"tracks",std::move(tracks)}};
}
}
