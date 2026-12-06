void Desk::selectClip(const std::string& trackId,const std::string& clipId) {
    if(clip!=clipId) {
        clipDetail=obj();chosenNote=-1;pitchScroll=0;pianoScroll=0;zoom=1;
    }
    selected=trackId;clip=clipId;roll=true;invalidate();
    if(!busy)run("clip_midi_get",{{"clip",clip}});
}
void Desk::seek(Tick tick) {
    if(!ready){pendingSeek=-1;return;}
    pendingSeek=std::clamp<Tick>(tick,0,s.value("endTick",Tick(0)));
    auto targetBar=Clock(project).barAt(pendingSeek);
    if(targetBar<firstBar||targetBar>=firstBar+bars)firstBar=((targetBar-1)/bars)*bars+1;
    run("transport_seek",{{"tick",pendingSeek}});invalidate();
}
Tick Desk::rulerTick(float x,bool piano)const {
    auto box=piano?pianoRuler:rulerHit;
    Tick from=piano?pianoOrigin+pianoFrom:rulerFrom,to=piano?pianoOrigin+pianoTo:rulerTo;
    return snapTime(from+Tick(std::llround((to-from)*std::clamp(double(x-box.x)/std::max(1.f,box.w),0.,1.))));
}
Tick Desk::rollTick(float x)const {
    auto at=pianoFrom+Tick(std::llround((pianoTo-pianoFrom)*std::clamp(double(x-pianoGrid.x)/std::max(1.f,pianoGrid.w),0.,1.)));
    return snapNote(at);
}
Tick Desk::snapNote(Tick at)const {
    if(!snapEnabled||(GetKeyState(VK_MENU)&0x8000))return at;
    return nearestGrid(at,pianoOffset,snapGrid);
}
void Desk::zoomPiano(bool in) {
    auto shown=std::max<Tick>(1,pianoLength/zoom);
    auto mid=pianoScroll+shown/2;
    zoom=std::clamp(in?zoom*2:zoom/2,1,16);
    shown=std::max<Tick>(1,pianoLength/zoom);
    pianoScroll=std::clamp<Tick>(mid-shown/2,0,std::max<Tick>(0,pianoLength-shown));invalidate();
}
void Desk::noteCommand(std::string action,const J& note,int index) {
    if(clip.empty()||!ready||busy)return;
    auto& clips=project["clips"];
    auto found=std::find_if(clips.begin(),clips.end(),[&](const J& c){return c["id"]==clip;});
    if(found==clips.end())return;
    J args={{"clip",clip},{"operation",action},{"expectedSource",(*found)["source"]},{"revision",project["revision"]}};
    if(index>=0)args["index"]=index;
    if(action!="remove")args["note"]=note;
    run("clip_midi_edit",args);
}
void Desk::transformMenu() {
    if(clip.empty())return;
    auto menu=CreatePopupMenu();
    const std::array<std::wstring,5> names{
        tr(L"Reverse MIDI notes",L"MIDIノートを反転"),tr(L"Toggle audio reverse",L"音声リバースの切り替え"),
        tr(L"Quantize to grid",L"グリッドにクオンタイズ"),tr(L"Transpose up one octave",L"1オクターブ上げる"),
        tr(L"Transpose down one octave",L"1オクターブ下げる")};
    for(size_t i=0;i<names.size();++i)AppendMenuW(menu,MF_STRING,UINT_PTR(i+1),names[i].c_str());
    POINT p{};GetCursorPos(&p);int id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,p.x,p.y,0,h,nullptr);DestroyMenu(menu);
    if(id) {
        const char* op[]={"reverse_midi","reverse_audio","quantize","transpose","transpose"};
        J args={{"clip",clip},{"operation",op[id-1]}};
        if(id==3)args["grid"]=snapGrid;
        if(id>=4)args["semitones"]=id==4?12:-12;
        run("clip_transform",args);
    }
}
void Desk::piano(Draw& d,const Theme& t,Box b) {
    pianoBounds=b;
    d.round(b,t.panel,t.line,11);
    d.line(b.x+b.w/2-24,b.y-5,b.x+b.w/2+24,b.y-5,t.muted,2);
    d.text(tr(L"Piano roll",L"ピアノロール"),{b.x+15,b.y+2,112,33},t.text,17,true);
    float right=b.x+b.w;
    button(d,t,{right-94,b.y+5,77,26},tr(L"Mixer",L"ミキサー"),[&]{roll=false;invalidate();});
    button(d,t,{right-218,b.y+5,108,26},tr(L"Process",L"加工"),[&]{transformMenu();},0,clip.empty());
    button(d,t,{right-256,b.y+5,30,26},L"+",[&]{zoomPiano(true);},0,zoom>=16||clip.empty());
    d.text(std::to_wstring(zoom)+L"×",{right-300,b.y+4,42,28},t.muted,12,false,1,true);
    button(d,t,{right-334,b.y+5,30,26},L"−",[&]{zoomPiano(false);},0,zoom<=1||clip.empty());
    float x=b.x+58,w=b.w-76,ry=b.y+39,top=ry+24,hh=std::max(54.f,b.h-122);
    d.line(b.x,b.y+36,right,b.y+36,t.line);
    if(!ready||clip.empty()) {
        d.text(tr(L"Select a MIDI clip to edit its notes.",L"MIDIクリップを選ぶとノートを編集できます。"),
            {b.x+15,b.y+75,b.w-30,35},t.soft,14);return;
    }
    const auto& clips=project["clips"];
    auto region=std::find_if(clips.begin(),clips.end(),[&](const J& c){return c["id"]==clip;});
    if(region==clips.end())return;
    const auto& preview=lookup(project["sources"],str(*region,"source"));
    bool exact=clipDetail.contains("clip")&&clipDetail["clip"]["id"]==clip&&clipDetail["clip"]["source"]==(*region)["source"]
        &&clipDetail["revision"]==project["revision"];
    const auto& material=exact?clipDetail:preview;
    pianoOffset=(*region)["offset"];pianoLength=(*region)["length"];
    pianoOrigin=(*region)["tick"].get<Tick>()-pianoOffset;
    pianoShift=region->value("transpose",0);
    auto shown=std::max<Tick>(1,pianoLength/zoom);
    pianoScroll=std::clamp<Tick>(pianoScroll,0,pianoLength-shown);
    pianoFrom=pianoOffset+pianoScroll;pianoTo=pianoFrom+shown;
    pianoGrid={x,top,w,hh};pianoRuler={x,ry,w,24};
    const auto& notes=material["notes"];
    int low=127,high=0;
    for(auto& n:notes) {
        Tick a=n["tick"],z=a+n["length"].get<Tick>();int k=n["key"].get<int>()+pianoShift;
        if(a<pianoTo&&z>pianoFrom&&k>=0&&k<=127){low=std::min(low,k);high=std::max(high,k);}
    }
    if(high<low){low=48;high=60;}
    low=std::clamp(low-2,0,115);high=std::min(127,std::max(high+2,low+12));
    int count=std::min(35,high-low+1);
    pianoLow=std::clamp(low+pitchScroll,0,128-count);pianoHigh=pianoLow+count-1;
    float row=hh/count;
    auto px=[&](Tick at){return x+w*float(double(at-pianoFrom)/shown);};
    Clock clock(project);Tick play=pendingSeek>=0?pendingSeek:transport().value("tick",Tick(0));
    float pxPlay=px(play-pianoOrigin);
    int playingBar=clock.barAt(play);
    d.text(val(*region,"name"),{b.x+135,b.y+2,std::max(70.f,b.w-492),34},t.soft,13);
    const char* names[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    d.fill(pianoRuler,t.recess);
    for(int k=pianoHigh;k>=pianoLow;--k) {
        float y=top+(pianoHigh-k)*row;
        bool dark=k%12==1||k%12==3||k%12==6||k%12==8||k%12==10;
        d.fill({x,y,w,row},dark?t.recess:t.panel);d.line(x,y,x+w,y,t.grid);
        if(k%12==0||row>14)
            d.text(wide(names[k%12])+std::to_wstring(k/12-1),{b.x+11,y-2,42,std::max(10.f,row+3)},t.muted,10,false,0,true);
    }
    for(int n=clock.barAt(pianoOrigin+pianoFrom);clock.bar(n)<pianoOrigin+pianoTo;++n) {
        float left=std::max(x,px(clock.bar(n)-pianoOrigin)),r=std::min(x+w,px(clock.bar(n+1)-pianoOrigin));
        if(n==playingBar){d.fill({left,ry,r-left,24},mix(t.panel,t.accent,.22f));d.fill({left,top,r-left,hh},Color(28,t.accent.GetR(),t.accent.GetG(),t.accent.GetB()));}
        d.line(left,ry,left,top+hh,t.line);
        if(r-left>21)d.text(std::to_wstring(n),{left+3,ry,r-left-4,24},t.soft,11,true,0,true);
    }
    Tick step=snapEnabled?snapGrid:PPQ;
    while(shown/step>52)step*=2;
    for(Tick beat=pianoOffset+((pianoFrom-pianoOffset+step-1)/step)*step;beat<pianoTo;beat+=step)
        d.line(px(beat),top,px(beat),top+hh+48,t.grid);
    auto color=t.colors[track().value("color",0)%6];
    const float velBase=top+hh+24;
    auto clipGraphics=d.g.Save();d.g.SetClip(Box{x,top,w,hh+50}.rect());
    for(size_t i=0;i<notes.size();++i) {
        const auto& n=notes[i];Tick a=n["tick"],len=n["length"],z=a+len;int raw=n["key"],k=raw+pianoShift;
        if(a>=pianoTo||z<=pianoFrom||k<pianoLow||k>pianoHigh)continue;
        int index=exact?int(i):n.value("index",int(i)),v=n["velocity"];
        auto l=std::max(x,px(a)),r=std::min(x+w,px(z));
        float y=top+(pianoHigh-k)*row;
        Box box{l,y+1,std::max(3.f,r-l),std::max(2.f,row-1)};
        bool chosen=index==chosenNote;
        d.round(box,mix(t.panel,color,.44f+float(v)*.004f),chosen?std::optional<Color>(t.text):std::nullopt,1.8f);
        d.line(l+1,velBase,l+1,velBase-20.f*v/127,chosen?t.text:color,1.3f);
        noteHits.push_back({box,index,a,len,raw,v});
        if(chosen&&!noteDrag)add({x,velBase-22,w,25},[&,index,velBase]{
            int level=std::clamp(int(std::round((velBase-my)*127/20)),1,127);
            noteCommand("update",{{"velocity",level}},index);
        });
    }
    if(noteDrag) {
        auto g=noteDrag->box;
        if(resizeNote)g.w=std::max(3.f,g.w+mx-dragX);
        else {g.x+=mx-dragX;g.y+=my-dragY;}
        d.round(g,Color(90,color.GetR(),color.GetG(),color.GetB()),color,2);
    }
    std::map<int,PointF> cc;
    for(auto& c:material["cc"]) {
        Tick a=c["tick"];if(a<pianoFrom||a>=pianoTo)continue;
        int id=c["cc"],value=c["value"];auto tint=t.colors[id%6];
        PointF q(px(a),top+hh+48-16.f*value/127);
        if(auto it=cc.find(id);it!=cc.end()){
            d.line(it->second.X,it->second.Y,q.X,it->second.Y,tint);d.line(q.X,it->second.Y,q.X,q.Y,tint);
        }
        d.dot(q.X,q.Y,1.4f,tint);cc[id]=q;
    }
    for(auto& [id,last]:cc)d.line(last.X,last.Y,x+w,last.Y,t.colors[id%6]);
    d.g.Restore(clipGraphics);
    d.line(x,top+hh,x+w,top+hh,t.line);
    if(pxPlay>=x&&pxPlay<x+w) {
        d.line(pxPlay,ry,pxPlay,top+hh+49,t.accent,1.4f);
        d.poly({{pxPlay-4,ry},{pxPlay+4,ry},{pxPlay,ry+8}},t.accent);
    }
    d.text(tr(L"Vel",L"速度"),{b.x+12,top+hh+1,42,22},t.muted,10);
    d.text(L"CC",{b.x+12,top+hh+25,42,22},t.muted,10);
}
