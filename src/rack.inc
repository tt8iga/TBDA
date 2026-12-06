void Desk::pickPlugin(std::string role) {
    if(track().empty())return;
    wchar_t p[32768]{},common[32768]{};
    DWORD length=GetEnvironmentVariableW(L"CommonProgramFiles",common,DWORD(std::size(common)));
    auto start=length&&length<std::size(common)?fs::path(common)/L"VST3":fs::path();
    OPENFILENAMEW f{};f.lStructSize=sizeof f;f.hwndOwner=h;f.lpstrFile=p;f.nMaxFile=DWORD(std::size(p));
    f.lpstrFilter=L"VST3 (*.vst3)\0*.vst3\0";f.lpstrInitialDir=start.empty()?nullptr:start.c_str();
    auto title=role=="effect"?tr(L"Choose a VST3 effect",L"VST3エフェクトを選択"):tr(L"Choose a VST3 instrument",L"VST3音源を選択");
    f.lpstrTitle=title.c_str();f.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|OFN_FILEMUSTEXIST;
    if(!GetOpenFileNameW(&f))return;
    pluginTarget=selected;pluginRole=std::move(role);
    run("plugin_probe",{{"path",utf8(p)}});
}
void Desk::pickClass(const J& discovered) {
    if(pluginTarget.empty()||pluginRole.empty())return;
    auto target=std::exchange(pluginTarget,std::string());auto role=std::exchange(pluginRole,std::string());
    J candidates=arr();
    for(auto& c:discovered["classes"]) {
        auto type=str(c,"category");
        if(type.empty()||(role=="instrument"?type.find("Instrument")!=std::string::npos:
            type.find("Fx")!=std::string::npos||type.find("Effect")!=std::string::npos))candidates.push_back(c);
    }
    if(candidates.empty()){notice=tr(L"No matching VST3 class was found.",L"指定した種類のVST3が見つかりません。");return;}
    int selection=1;
    if(candidates.size()>1) {
        auto m=CreatePopupMenu();
        for(size_t i=0;i<candidates.size()&&i<128;++i)AppendMenuW(m,MF_STRING,UINT_PTR(i+1),val(candidates[i],"name").c_str());
        POINT p{};GetCursorPos(&p);selection=TrackPopupMenu(m,TPM_RETURNCMD|TPM_NONOTIFY,p.x,p.y,0,h,nullptr);DestroyMenu(m);
    }
    if(selection)run("plugin_add",{{"track",target},{"role",role},{"path",discovered["path"]},{"class",candidates[selection-1]["id"]}});
}
void Desk::showPlugin(std::string id) {run("plugin_gui_manual_open",{{"plugin",id}});}
void Desk::rackMenu(const J& plug,int slot,size_t count) {
    auto m=CreatePopupMenu();auto id=str(plug,"id");
    auto item=[&](int n,std::wstring s,bool on=true){AppendMenuW(m,MF_STRING|(on?0:MF_GRAYED),n,s.c_str());};
    item(1,tr(L"Open editor",L"VST画面を開く"));
    item(2,tr(L"Apply editor changes",L"VSTの変更を適用"));
    item(3,tr(L"Close editor",L"VST画面を閉じる"));
    item(4,flag(plug,"bypass")?tr(L"Enable",L"有効にする"):tr(L"Bypass",L"バイパス"));
    item(5,tr(L"Move up",L"上へ"),slot>0);item(6,tr(L"Move down",L"下へ"),slot>=0&&size_t(slot+1)<count);
    item(7,tr(L"Remove",L"削除"));
    POINT p{};GetCursorPos(&p);int action=TrackPopupMenu(m,TPM_RETURNCMD|TPM_NONOTIFY,p.x,p.y,0,h,nullptr);DestroyMenu(m);
    if(action==1)showPlugin(id);
    if(action==2)run("plugin_gui_commit",{{"plugin",id}});
    if(action==3)run("plugin_gui_close",{{"plugin",id}});
    if(action==4)run("plugin_bypass",{{"plugin",id},{"bypass",!flag(plug,"bypass")}});
    if(action==5||action==6)run("plugin_move",{{"plugin",id},{"position",slot+(action==5?-1:1)}});
    if(action==7)run("plugin_remove",{{"plugin",id}});
}
void Desk::effects(Draw& d,const Theme& t,Box b) {
    float x=b.x+16,w=b.w-32,y=b.y;
    d.text(tr(L"Effect rack",L"エフェクトラック"),{x,y+4,w-66,40},t.text,16,true);
    button(d,t,{x+w-64,y+10,64,27},tr(L"Inspector",L"情報"),[&]{rack=false;invalidate();});
    d.line(b.x,y+47,b.x+b.w,y+47,t.line);
    const auto& selectedTrack=track();
    if(selectedTrack.empty()) {
        d.text(tr(L"Select a track",L"トラックを選択"),{x,y+63,w,30},t.muted,13);return;
    }
    d.text(val(selectedTrack,"name"),{x,y+53,w,34},t.text,20,true);
    const bool inst=!selectedTrack["instrument"].is_null();
    const auto& inserts=selectedTrack["inserts"];
    button(d,t,{x,y+91,w/2-5,27},tr(L"+ Effect",L"+ エフェクト"),[&]{pickPlugin("effect");},2,inserts.size()>=8);
    if(selectedTrack["kind"]=="instrument"&&!inst)
        button(d,t,{x+w/2+3,y+91,w/2-3,27},tr(L"+ Instrument",L"+ 音源"),[&]{pickPlugin("instrument");});
    else if(inst)
        button(d,t,{x+w/2+3,y+91,w/2-3,27},tr(L"Open instrument",L"音源を開く"),
            [&,id=str(selectedTrack["instrument"],"id")]{showPlugin(id);});
    if(!inst&&inserts.empty()) {
        d.text(tr(L"The effect rack is empty.",L"エフェクトはありません。"),{x,y+135,w,31},t.muted,13);return;
    }
    auto perf=s.value("pluginPerformance",arr());
    int visible=std::max(1,int((b.h-141)/57));
    rackScroll=std::clamp(rackScroll,0,std::max(0,int(inserts.size())+int(inst)-visible));
    auto show=[&](const J& plug,int order,int slot) {
        if(order<rackScroll||order>=rackScroll+visible)return;
        float at=y+132+(order-rackScroll)*57;
        auto id=str(plug,"id");bool bypass=flag(plug,"bypass");
        auto record=std::find_if(perf.begin(),perf.end(),[&](const J& a){return a["plugin"]==id;});
        d.round({x,at,w,49},t.recess,t.line,6);
        d.dot(x+11,at+15,3,bypass?t.muted:t.mint);
        auto title=slot<0?val(plug,"name"):std::to_wstring(slot+1)+L"  "+val(plug,"name");
        d.text(title,{x+20,at+2,w-63,21},t.text,12,true);
        auto state=bypass?tr(L"Bypassed",L"バイパス"):slot<0?tr(L"Instrument",L"音源"):tr(L"Active",L"有効");
        if(record!=perf.end()) {
            if(flag(*record,"error"))state+=tr(L"  /  Error",L"  /  エラー");
            else state+=L"   "+fmt(record->value("realtimePercent",0.0))+L"% RT";
        }
        d.text(state,{x+20,at+22,w-63,20},t.muted,11);
        add({x,at,w-36,48},[&,id]{showPlugin(id);});
        button(d,t,{x+w-34,at+11,25,26},L"⋯",[&,plug,slot,count=inserts.size()]{rackMenu(plug,slot,count);});
    };
    if(inst)show(selectedTrack["instrument"],0,-1);
    for(int i=0;i<int(inserts.size());++i)show(inserts[i],i+int(inst),i);
}
