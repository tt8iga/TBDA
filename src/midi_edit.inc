namespace {
J& editSource(J& p,J& clip) {
    auto source=str(clip,"source");
    auto& old=lookup(p["sources"],source);
    size_t refs=std::count_if(p["clips"].begin(),p["clips"].end(),[&](const J& c){return c["source"]==source;});
    if(old.contains("parent")&&refs==1)return old;
    J copy=old;
    copy["id"]=token();copy["parent"]=old.value("parent",source);
    auto next=copy["id"];p["sources"].push_back(std::move(copy));clip["source"]=next;
    return p["sources"].back();
}
J editMaterial(J& p,std::string_view tool,const J& a) {
    auto& clip=lookup(p["clips"],str(a,"clip"));auto source=str(clip,"source");
    auto op=str(a,"operation");
    if(a.contains("expectedSource"))require(str(a,"expectedSource")==source,"Clip material has changed; reload notes");
    if(a.contains("revision"))require(a["revision"]==p["revision"],"Project has changed; reload notes");
    if(op=="reverse_audio") {
        require(tool=="clip_transform","Unknown MIDI edit");
        bool active=!flag(clip,"reverseAudio");
        if(active) {
            Tick start=clip["tick"],end=start+clip["length"].get<Tick>();
            for(auto& c:p["clips"])if(c["id"]!=clip["id"]&&c["track"]==clip["track"]) {
                Tick a=c["tick"],b=a+c["length"].get<Tick>();
                require(a>=end||b<=start,"Trim or move overlapping clips before reversing this audio region");
            }
        }
        clip["reverseAudio"]=active;return {{"clip",clip["id"]},{"reverseAudio",active}};
    }
    auto& src=editSource(p,clip);
    auto& notes=src["notes"];
    const Tick offset=clip["offset"],length=clip["length"],end=offset+length;
    if(tool=="clip_midi_edit") {
        require(op=="add"||op=="update"||op=="remove","Choose add, update or remove");
        if(op=="add"||op=="update") {
            require(a.contains("note"),"Supply note fields");
            fields(a["note"],{"tick","length","key","velocity","channel"});
        }
        if(op=="add") {
            auto note=merge({{"tick",offset},{"length",std::min<Tick>(PPQ/4,length)},{"key",60},{"velocity",96},{"channel",0}},a["note"]);
            Tick at=integer(note,"tick",offset,offset,end-1);
            require(integer(note,"length",0,1,end-at)>0,"Note exceeds the clip");
            notes.push_back(std::move(note));
        } else {
            require(a.contains("index")&&!notes.empty(),"Choose an existing note");
            size_t i=integer(a,"index",-1,0,notes.size()-1);
            if(op=="remove")notes.erase(notes.begin()+i);
            else {
                auto note=merge(notes[i],a["note"]);
                Tick at=integer(note,"tick",0,0,src["length"].get<Tick>()-1);
                Tick span=integer(note,"length",1,1,src["length"].get<Tick>()-at);
                require(at<end&&at+span>offset,"Note must remain visible in the clip");
                notes[i]=std::move(note);
            }
        }
        return {{"clip",clip["id"]},{"source",src["id"]},{"notes",notes.size()}};
    }
    require(op=="reverse_midi"||op=="quantize"||op=="transpose","Unknown clip transform");
    if(op=="reverse_midi") {
        J reversed=arr(),controllers=arr();
        for(auto n:notes) {
            Tick a=n["tick"],b=a+n["length"].get<Tick>();
            if(a>=end||b<=offset)continue;
            Tick lo=std::max(offset,a),hi=std::min(end,b);
            n["tick"]=end-hi;n["length"]=hi-lo;reversed.push_back(std::move(n));
        }
        for(auto c:src["cc"]) {
            Tick a=c["tick"];
            if(a>=offset&&a<end){c["tick"]=end-1-a;controllers.push_back(std::move(c));}
        }
        auto order=[](const J& a,const J& b){return a["tick"].get<Tick>()<b["tick"].get<Tick>();};
        std::stable_sort(reversed.begin(),reversed.end(),order);
        std::stable_sort(controllers.begin(),controllers.end(),order);
        notes=std::move(reversed);src["cc"]=std::move(controllers);src["length"]=length;clip["offset"]=0;
    } else if(op=="quantize") {
        Tick grid=integer(a,"grid",PPQ/4,1,PPQ*4);
        for(auto& n:notes) {
            Tick a=n["tick"],l=n["length"];
            if(a<offset||a>=end)continue;
            Tick snap=offset+((a-offset+grid/2)/grid)*grid;
            n["tick"]=std::clamp(snap,offset,std::max(offset,end-l));
        }
    } else {
        int delta=integer(a,"semitones",0,-48,48);
        for(auto& n:notes) {
            Tick a=n["tick"],b=a+n["length"].get<Tick>();
            if(a<end&&b>offset)n["key"]=std::clamp(n["key"].get<int>()+delta,0,127);
        }
    }
    return {{"clip",clip["id"]},{"source",src["id"]},{"operation",op}};
}
}
