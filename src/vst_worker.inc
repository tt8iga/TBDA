struct AudioMapping {
    Handle handle;
    std::span<Frame> frames;
    static HANDLE open(const std::wstring& key,uint64_t size,bool create) {
        require(size>0&&size<=2*MaxFrames*sizeof(Frame),"Invalid shared audio size");
        if(create)return CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,DWORD(size>>32),DWORD(size),key.c_str());
        return OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,key.c_str());
    }
    AudioMapping(const std::wstring& key,size_t count,bool create):
        handle(open(key,count*sizeof(Frame),create)) {
        require(bool(handle),"Cannot open the shared audio mapping");
        auto p=static_cast<Frame*>(MapViewOfFile(handle.h,FILE_MAP_ALL_ACCESS,0,0,count*sizeof(Frame)));
        require(p,"Cannot map shared audio");frames={p,count};
    }
    ~AudioMapping(){if(!frames.empty())UnmapViewOfFile(frames.data());}
};
#include "vst_live.inc"
struct WorkerProgress {
    AudioMapping shared;
    WorkerProgress(const std::wstring& name,bool create):shared(name+L".progress",1,create) {}
    volatile LONG64* counter()const{return reinterpret_cast<volatile LONG64*>(shared.frames.data());}
    void pulse(){InterlockedIncrement64(counter());}
    auto value()const{return InterlockedCompareExchange64(counter(),0,0);}
};
struct Desktop {
    HDESK h=nullptr;
    ~Desktop(){if(h)CloseDesktop(h);}
};
struct JobFiles {
    fs::path dir=home()/L"jobs"/wide(token());
    JobFiles(){fs::create_directories(dir);}
    ~JobFiles(){std::error_code ec;fs::remove_all(dir,ec);}
};
struct WorkerClient {
    JobFiles files;
    std::wstring channel=L"Local\\TBDA.Worker."+wide(token()),desktopName=L"TBDA-VST-"+wide(token());
    Handle request{CreateEventW(nullptr,FALSE,FALSE,(channel+L".request").c_str())};
    Handle reply{CreateEventW(nullptr,FALSE,FALSE,(channel+L".reply").c_str())};
    Handle stop{CreateEventW(nullptr,TRUE,FALSE,(channel+L".stop").c_str())};
    WorkerProgress progress{channel,true};
    Desktop desktop;
    Handle process,job;
    std::mutex command;
    std::atomic_bool editor{false};
    const bool human;
    explicit WorkerClient(bool visible=false):human(visible) {
        require(bool(request)&&bool(reply)&&bool(stop),"Cannot initialize the VST3 worker events");
        if(!human)desktop.h=CreateDesktopW(desktopName.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        std::wstring program=exe().wstring(),args=L"\""+program+L"\" --plugin-worker \""+files.dir.wstring()+
            L"\" \""+channel+L"\" "+(desktop.h?L"private":human?L"human":L"headless");
        STARTUPINFOW si{};si.cb=sizeof(si);si.lpDesktop=desktop.h?desktopName.data():nullptr;
        PROCESS_INFORMATION pi{};
        require(CreateProcessW(program.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED|NORMAL_PRIORITY_CLASS,
            nullptr,nullptr,&si,&pi),"Cannot start the VST3 process");
        process.h=pi.hProcess;Handle thread(pi.hThread);
        job.h=CreateJobObjectW(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
        lim.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        bool assigned=job&&SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&lim,sizeof(lim))
            &&AssignProcessToJobObject(job.h,process.h);
        if(!assigned){TerminateProcess(process.h,7);throw std::runtime_error("Cannot isolate VST3 worker in its job object");}
        ResumeThread(thread.h);
    }
    ~WorkerClient() {
        if(process&&alive()) {
            SetEvent(stop.h);
            if(WaitForSingleObject(process.h,200)!=WAIT_OBJECT_0){
                TerminateProcess(process.h,7);WaitForSingleObject(process.h,1000);
            }
        }
    }
    bool alive()const{return process&&WaitForSingleObject(process.h,0)==WAIT_TIMEOUT;}
    J send(const J& payload,DWORD timeout,const std::atomic_bool* cancellation=nullptr) {
        std::scoped_lock hold(command);
        require(alive(),"VST3 worker exited");require(!cancellation||!cancellation->load(),"Render cancelled");
        save(files.dir/L"request.json",payload);
        require(SetEvent(request.h),"Cannot signal VST3 worker");
        HANDLE handles[]={reply.h,process.h};
        auto start=std::chrono::steady_clock::now(),last=start;
        auto previous=progress.value();
        DWORD status=WAIT_TIMEOUT;
        for(;;) {
            status=WaitForMultipleObjects(2,handles,FALSE,std::min<DWORD>(100,timeout));
            if(status!=WAIT_TIMEOUT)break;
            auto now=std::chrono::steady_clock::now();auto tick=progress.value();
            if(tick!=previous){last=now;previous=tick;}
            bool cancelled=cancellation&&cancellation->load();
            bool stalled=now-last>std::chrono::seconds(24);
            if(cancelled||stalled||now-start>std::chrono::milliseconds(timeout)) {
                TerminateProcess(process.h,7);WaitForSingleObject(process.h,1500);editor=false;
                throw std::runtime_error(cancelled?"Render cancelled":stalled?"VST3 stopped responding and was isolated":"VST3 worker exceeded time limit");
            }
        }
        if(status!=WAIT_OBJECT_0) {
            DWORD code=0;GetExitCodeProcess(process.h,&code);editor=false;
            throw std::runtime_error("VST3 worker crashed or failed (exit "+std::to_string(code)+")");
        }
        auto r=J::parse(read(files.dir/L"result.json"));
        if(r.contains("error"))throw std::runtime_error(str(r,"error","",8192));
        if(payload["mode"]=="gui_open"||payload["mode"]=="gui_manual_open")editor=true;
        if(payload["mode"]=="gui_close")editor=false;
        return r;
    }
};
std::mutex performanceMutex,poolMutex;
std::map<std::string,J> performance;
std::list<std::pair<std::string,std::shared_ptr<WorkerClient>>> pool;
std::shared_ptr<WorkerClient> workerFor(const J& x,std::optional<bool> mode={}) {
    const auto id=str(x,"id");
    if(id.empty())return std::make_shared<WorkerClient>();
    std::scoped_lock guard(poolMutex);
    auto it=std::find_if(pool.begin(),pool.end(),[&](const auto& a){return a.first==id;});
    if(it!=pool.end()) {
        if(it->second->alive()&&(!mode||it->second->human==*mode)){pool.splice(pool.begin(),pool,it);return pool.front().second;}
        require(!it->second->editor||!it->second->alive(),"Close the current editor before switching desktop modes");
        pool.erase(it);
    }
    MEMORYSTATUSEX memory{};memory.dwLength=sizeof memory;
    constexpr uint64_t GiB=1024ULL*1024*1024;
    const auto free=GlobalMemoryStatusEx(&memory)?memory.ullAvailPhys:0;
    const size_t limit=free>8*GiB?8:free>3*GiB?6:4;
    if(pool.size()>=limit) {
        auto old=std::find_if(pool.rbegin(),pool.rend(),[](const auto& a){return a.second.use_count()==1&&!a.second->editor;});
        require(old!=pool.rend(),"All VST3 worker slots are busy; close an editor first");
        pool.erase(std::prev(old.base()));
    }
    pool.emplace_front(id,std::make_shared<WorkerClient>(mode.value_or(false)));
    return pool.front().second;
}
class WorkerServer {
    fs::path dir;
    Handle request,reply,stop;
    WorkerProgress progress;
    HANDLE waiter=nullptr,stopper=nullptr,blockWait=nullptr;
    std::unique_ptr<LiveLink> liveLink;
    bool privateDesktop,human;
    HWND own=nullptr;
    std::unique_ptr<Plug> instance;
    std::unique_ptr<Plug::Processing> live;
    std::unique_ptr<VstEditor> gui;
    std::string loaded;
    bool guiDirty=false;
    constexpr static UINT Request=WM_APP+81,Stop=WM_APP+82,ProcessBlock=WM_APP+83;
    static VOID CALLBACK blockReady(void* data,BOOLEAN){PostMessageW(static_cast<HWND>(data),ProcessBlock,0,0);}
    void endLive() {
        if(blockWait){UnregisterWaitEx(blockWait,INVALID_HANDLE_VALUE);blockWait=nullptr;}
        live.reset();liveLink.reset();
    }
    void realtimeBlock() {
        if(!live)return;
        auto& msg=*liveLink->block;
        try {
            require(msg.count>0&&msg.count<=PlaybackBlock&&msg.sample>=0,"Invalid realtime block");
            auto samples=std::span(msg.signal).first(msg.count);
            live->block(msg.sample,int(msg.count),samples,samples,msg.jump!=0);
            msg.result=1;
        }catch(const std::exception&){msg.result=-1;}
        SetEvent(liveLink->reply.h);
    }
    static VOID CALLBACK waiting(void* data,BOOLEAN){PostMessageW(static_cast<HWND>(data),Request,0,0);}
    static VOID CALLBACK ending(void* data,BOOLEAN){PostMessageW(static_cast<HWND>(data),Stop,0,0);}
    static LRESULT CALLBACK message(HWND window,UINT m,WPARAM a,LPARAM b) {
        if(m==WM_NCCREATE){
            auto self=static_cast<WorkerServer*>(reinterpret_cast<CREATESTRUCTW*>(b)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,LONG_PTR(self));
        }
        auto self=reinterpret_cast<WorkerServer*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if(self&&m==ProcessBlock){self->realtimeBlock();return 0;}
        if(self&&m==Request){self->execute();return 0;}
        if(self&&m==Stop){PostQuitMessage(0);return 0;}
        return DefWindowProcW(window,m,a,b);
    }
    J run(const J& req) {
        auto m=str(req,"mode");const auto& cfg=req["instance"];
        if(m=="enumerate") {
            Module mod(path(str(cfg,"path","",32768)));return {{"classes",mod.classes()}};
        }
        std::string key=str(cfg,"path","",32768)+":"+str(cfg,"class");
        if(!instance||loaded!=key) {
            endLive();gui.reset();guiDirty=false;instance=std::make_unique<Plug>(cfg);loaded=std::move(key);
        }
        auto& plug=*instance;
        if(m=="inspect"){if(!guiDirty&&(!gui||plug.module.host.guiEdits.empty()))plug.restore(cfg);return plug.details(cfg);}
        if(m=="live_open") {
            endLive();SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
            liveLink=std::make_unique<LiveLink>(wide(str(req,"channel")),false);
            live=std::make_unique<Plug::Processing>(plug,req,true,[&]{progress.pulse();});
            require(RegisterWaitForSingleObject(&blockWait,liveLink->request.h,blockReady,own,INFINITE,WT_EXECUTEDEFAULT),
                "Cannot register VST3 audio event");
            return {{"latencySamples",live->latency},{"pid",GetCurrentProcessId()}};
        }
        if(m=="render") {
            require(!guiDirty&&(!gui||plug.module.host.guiEdits.empty()),"Apply or close the changed VST3 editor before rendering");
            require(!gui||!gui->hasDialog(),"Close the VST3 file dialog before rendering");
            size_t count=integer(req,"frames",0,1,MaxFrames);
            AudioMapping audio(wide(str(req,"mapping")),count,false);
            auto latency=plug.render(req,audio.frames,audio.frames,[&]{progress.pulse();});
            PROCESS_MEMORY_COUNTERS_EX counters{};counters.cb=sizeof counters;
            K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),sizeof counters);
            return {{"latencySamples",latency},{"pid",GetCurrentProcessId()},{"dspMilliseconds",plug.processingMs},
                {"privateMiB",double(counters.PrivateUsage)/(1024*1024)}};
        }
        const auto& args=req["arguments"];
        if(m=="gui_open"||m=="gui_manual_open") {
            require(m=="gui_open"?privateDesktop:human,"The requested editor desktop is unavailable");
            if(!gui){plug.restore(cfg);gui=std::make_unique<VstEditor>(plug.controller.p,human);}
            else if(human)gui->show();
            return {{"open",true},{"privateDesktop",privateDesktop},{"human",human},{"pid",GetCurrentProcessId()}};
        }
        if(m=="gui_close") {
            require(!gui||!gui->hasDialog(),"Close the plug-in dialog before closing its editor");
            gui.reset();guiDirty=false;plug.restore(cfg,true);return {{"open",false}};
        }
        require(bool(gui),"Open a VST3 editor first");
        if(m=="gui_screenshot"){require(privateDesktop,"Screenshots require a private VST desktop");return gui->screenshot();}
        if(m=="gui_action"){require(privateDesktop,"MCP input requires a private VST desktop");auto answer=gui->action(args);if(args["action"]!="move")guiDirty=true;return answer;}
        if(m=="gui_file"){require(privateDesktop,"MCP file selection requires a private VST desktop");auto answer=gui->selectFile(path(str(args,"path","",32768)));guiDirty=true;return answer;}
        if(m=="gui_commit") {
            require(!gui->hasDialog(),"Close the plug-in file dialog before committing");
            auto result=plug.editorState(cfg);guiDirty=false;
            plug.loadedState=result["state"];plug.loadedParams=result["overrides"];plug.module.host.guiEdits.clear();
            return {{"state",result["state"]},{"parameters",result["overrides"]}};
        }
        throw std::runtime_error("Unsupported VST3 worker request");
    }
    void execute() {
        progress.pulse();
        try {
            J result;
            try{result=run(J::parse(read(dir/L"request.json")));}
            catch(const std::exception& e){result={{"error",e.what()}};}
            save(dir/L"result.json",result);
            SetEvent(reply.h);
        }catch(...){PostQuitMessage(5);}
    }
public:
    WorkerServer(const fs::path& p,std::wstring_view chan,std::wstring_view mode):dir(p),
        request(OpenEventW(SYNCHRONIZE,FALSE,(std::wstring(chan)+L".request").c_str())),
        reply(OpenEventW(EVENT_MODIFY_STATE,FALSE,(std::wstring(chan)+L".reply").c_str())),
        stop(OpenEventW(SYNCHRONIZE,FALSE,(std::wstring(chan)+L".stop").c_str())),progress(std::wstring(chan),false),privateDesktop(mode==L"private"),human(mode==L"human") {}
    int loop() {
        SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
        require(bool(request)&&bool(reply)&&bool(stop),"Cannot open VST3 worker events");
        auto co=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=message;cls.lpszClassName=L"TBDA.Private.Commands";
        RegisterClassW(&cls);
        own=CreateWindowW(cls.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,cls.hInstance,this);
        require(own,"Cannot create VST3 command window");
        require(RegisterWaitForSingleObject(&waiter,request.h,waiting,own,INFINITE,WT_EXECUTEDEFAULT)&&
            RegisterWaitForSingleObject(&stopper,stop.h,ending,own,INFINITE,WT_EXECUTEONLYONCE),"Cannot register worker events");
        MSG m{};
        while(GetMessageW(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessageW(&m);}
        UnregisterWaitEx(waiter,INVALID_HANDLE_VALUE);UnregisterWaitEx(stopper,INVALID_HANDLE_VALUE);
        endLive();gui.reset();instance.reset();DestroyWindow(own);
        if(SUCCEEDED(co))CoUninitialize();
        return int(m.wParam);
    }
};
