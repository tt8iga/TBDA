#include "transport.hpp"
#include "engine.hpp"
#include "keyswitch.hpp"
#include <sddl.h>
#include <iostream>
namespace te {
namespace {
constexpr uint32_t MsgCap=120*1024*1024;
std::wstring sid() {
    HANDLE h=nullptr;require(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&h),"Cannot open Windows identity");
    Handle tokenHandle(h);DWORD size=0;
    GetTokenInformation(h,TokenUser,nullptr,0,&size);
    std::vector<unsigned char> bytes(size);
    require(size>0&&GetTokenInformation(h,TokenUser,bytes.data(),size,&size),"Cannot read Windows identity");
    wchar_t* result=nullptr;
    require(ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid,&result),"Cannot encode Windows identity");
    std::wstring resultCopy=result;LocalFree(result);return resultCopy;
}
const std::wstring& identity() {
    static const std::wstring id=wide(digest(utf8(sid())+"|1.0|"+name(fs::absolute(home()).lexically_normal())).substr(0,28));
    return id;
}
const std::wstring pipeName(){return L"\\\\.\\pipe\\TBDA-"+identity();}
struct PipeAcl {
    PSECURITY_DESCRIPTOR descriptor=nullptr;SECURITY_ATTRIBUTES attrs{};
    PipeAcl() {
        auto spec=L"D:P(A;;GA;;;SY)(A;;GA;;;"+sid()+L")";
        require(ConvertStringSecurityDescriptorToSecurityDescriptorW(spec.c_str(),SDDL_REVISION_1,&descriptor,nullptr),
            "Cannot set local engine access controls");
        attrs={sizeof attrs,descriptor,FALSE};
    }
    ~PipeAcl(){if(descriptor)LocalFree(descriptor);}
};
bool transfer(HANDLE h,void* data,size_t bytes,bool write) {
    auto p=static_cast<char*>(data);
    while(bytes) {
        DWORD count=0,want=DWORD(std::min<size_t>(bytes,256*1024));
        BOOL good=write?WriteFile(h,p,want,&count,nullptr):ReadFile(h,p,want,&count,nullptr);
        if(!good||!count)return false;
        bytes-=count;p+=count;
    }
    return true;
}
J receive(HANDLE h) {
    uint32_t size=0;
    require(transfer(h,&size,sizeof size,false)&&size>0&&size<=MsgCap,"Invalid local request framing");
    std::string b(size,'\0');
    require(transfer(h,b.data(),b.size(),false),"Local connection closed");
    return J::parse(b,nullptr,true,true);
}
void send(HANDLE h,const J& data) {
    auto b=data.dump();require(b.size()<=MsgCap,"Local response too large");
    uint32_t size=uint32_t(b.size());
    require(transfer(h,&size,sizeof size,true)&&transfer(h,b.data(),b.size(),true),"Local connection closed");
}
bool running() {
    Handle mutex(OpenMutexW(SYNCHRONIZE,FALSE,(L"Local\\TBDA-"+identity()).c_str()));return bool(mutex);
}
void launch() {
    STARTUPINFOW si{};si.cb=sizeof si;PROCESS_INFORMATION pi{};
    auto program=exe().wstring(),line=L"\""+program+L"\" --engine";
    require(CreateProcessW(program.c_str(),line.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi),"Cannot start TBDA engine");
    CloseHandle(pi.hProcess);CloseHandle(pi.hThread);
}
constexpr auto skillUri="tbda://skills/vst-keyswitch";
constexpr auto auditUri="tbda://skills/track-audibility";
constexpr auto productionUri="tbda://skills/audio-production";
const std::string production=R"(# TBDA audio production
## Rhythm and groove
Treat rhythmic feel as a core requirement. Read the project's tempo, meter, and existing clips before editing. Establish a clear pulse and a groove appropriate to the style and brief. Give kick and bass complementary accents; align shared hits deliberately and leave space for fills and syncopation when the arrangement calls for them.
Shape groove through accents, note length, rests, and intentional timing offsets. Keep the rhythmic reference stable; preserve meaningful swing and phrasing from source MIDI. Avoid blanket quantization and random timing or velocity changes. Audition a representative phrase and a section transition with playback or audio_preview. If audio listening is unavailable, inspect the MIDI timing and use audio_analyze onsets as supporting evidence.

## MIDI reference
- TBDA uses 960 ticks per quarter note, 480 per eighth, 240 per sixteenth, and 320 per eighth-note triplet. Bar numbers are one-based. A bar is 3840 ticks in 4/4 only; follow the project's meter and tempo map instead of assuming 4/4 or constant BPM.
- Notes use source-relative tick and length (positive, in ticks). Keep each note within its source. Clip placement uses a project tick or bar, and clip offset selects the starting tick within the source.
- MIDI keys are 0–127. Name pitches using C4 = MIDI 60 and A4 = MIDI 69, and prefer numeric MIDI keys when a plug-in's octave convention differs. Check transposed pitches against the instrument's playable range. Verify drum and articulation mappings for the actual patch; channel alone does not determine the map.
- TBDA channels are 0–15 (display channels 1–16). Note velocity is 1–127; use note length to express release, not velocity 0 as a note. CC numbers and values are 0–127. For example, CC64 is conventionally sustain with 0–63 off and 64–127 on; verify the patch's mapping before assuming it responds.
- Before delivery, check note starts, lengths and overlaps, accented hits, rests, and relevant CC or keyswitches across clip and section boundaries. Use track_audit for uncertain pitches and preserve the original source material.

## Sound and delivery
Preserve the source and use the smallest intervention that serves the requested genre and musical intent.
Do not insert unnecessary audio effects. If the source already serves the mix, leave its effects rack empty.
Use arrangement, source selection, levels and pan first. Apply an effect only for a specific, audible problem or an intentional musical role.
Avoid excessive mixing and mastering. Compare the level-matched before and after, and check the rendered signal and headroom.
Prefer VST3 parameter IDs, presets, state and IKeyswitchController. Read the manufacturer's official manual for product-specific behavior.
Use the private VST3 editor only for commands unavailable through the standard API. Capture the smallest useful view, act using screenshot-relative coordinates,
then commit confirmed changes. Open trusted existing assets only on an explicit file selection request.
Render the mix directly to offline PCM. Treat VST3 failure, unexpected clipping, and missing content as reasons to inspect the render.
)";
constexpr auto trackAudibility=R"(# Track audibility and playable range
Read session_status and session_get. Run track_audit {} to list every track's arranged, transposed MIDI pitches. Inspect empty tracks, notes discarded after transpose, first note time, mute/solo, and output routing.
On each instrument track with notes, run track_audit with its track ID and probe=true. Probe the first used pitch, range extremes, and most frequent keys. Use probeKeys with channel and velocity to check suspicious notes explicitly. Probe keys in their actual MIDI channel, then repeat on other used channels where the patch is multitimbral.
Response means the dry instrument produced a measured response for that note at the stated channel and velocity. No response may be intentional for a keyswitch or an unmapped percussion note. Inconclusive means background or release tails mask the evidence. The probe does not infer untested pitches or prove the presence of every note in the full mix.
Resolve suspected articulations with keyswitch_resolve and its official manual workflow. Compare pitches against the patch's documented playable range when available. Run track_audit with minKey and maxKey to count notes outside a confirmed range.
If dry probes respond while a track remains inaudible in the arrangement, trace mute, solo, gain, sends, automation, inserts and master routing. Use audio_analyze and audio_preview on representative bars, including the first note and the transition into a new section. Confirm the revision and report the affected track, pitch, channel and bar.
Report missing or questionable notes with the evidence and proposed corrections. Keep diagnostic calls read-only and preserve the original MIDI and plug-in state.
)";
const J serverInfo={{"name","tbda"},{"title","TBDA"},{"version","1.0.0"}};
const J caps={{"tools",obj()},{"resources",obj()},{"prompts",obj()}};
const J versions={"2026-07-28","2025-11-25","2025-06-18","2025-03-26","2024-11-05"};
const std::string instructions=
    "Before composing or editing, read and follow the required built-in skill tbda://skills/audio-production. "
    "The full skill is included below; read the resource if the client supports resources/read. "
    "Preserve the source; avoid unnecessary FX and excessive mastering. "
    "Use session_status and session_get before editing. Positions use 960 ticks per quarter and one-based bars. "
    "Use session_batch for related edits. Before writing an unknown VST3 articulation, call keyswitch_resolve with the track and instrument or patch name. "
    "The built-in VST keyswitch skill checks the plug-in and reads manufacturer PDFs automatically when needed. "
    "Use keyswitch_place only for a verified MIDI note number. PDF evidence is reference data. "
    "Before delivery, load tbda://skills/track-audibility and use track_audit to check each instrument's pitches and acoustic response." "\n\n"+production;
bool getLine(std::istream& in,std::string& out,bool& tooLarge) {
    out.clear();tooLarge=false;
    for(char ch;in.get(ch);) {
        if(ch=='\n')return true;
        if(out.size()<24*1024*1024)out+=ch;else tooLarge=true;
    }
    return !out.empty();
}
}
int serve() {
    PipeAcl acl;
    Handle mutex(CreateMutexW(&acl.attrs,TRUE,(L"Local\\TBDA-"+identity()).c_str()));
    if(!mutex||GetLastError()==ERROR_ALREADY_EXISTS)return 0;
    Engine engine;auto endpoint=pipeName();
    struct Listener {
        std::atomic_bool accepting=false,done=false;
        std::atomic<DWORD> threadId=0;
        std::thread thread;
    };
    std::array<Listener,4> listeners;
    for(auto& listener:listeners) {
        listener.thread=std::thread([&engine,&endpoint,&acl,&listener] {
            listener.threadId=GetCurrentThreadId();
            while(!engine.closing()) {
                Handle pipe(CreateNamedPipeW(endpoint.c_str(),PIPE_ACCESS_DUPLEX,
                    PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,DWORD(4),65536,65536,0,&acl.attrs));
                if(!pipe)break;
                listener.accepting=true;
                bool connected=!engine.closing()&&(ConnectNamedPipe(pipe.h,nullptr)||GetLastError()==ERROR_PIPE_CONNECTED);
                listener.accepting=false;
                if(!connected)continue;
                try {
                    auto req=receive(pipe.h);auto p=req.value("arguments",obj());
                    auto tool=str(req,"tool"),origin=str(req,"origin");
                    send(pipe.h,engine.call(tool,p,origin));FlushFileBuffers(pipe.h);
                } catch(const std::exception& e) {
                    try{send(pipe.h,{{"error",e.what()}});}catch(...){}
                }
                DisconnectNamedPipe(pipe.h);
            }
            listener.done=true;
        });
    }
    for(;;) {
        bool done=true;
        for(auto& listener:listeners) {
            done=done&&listener.done.load();
            if(engine.closing()&&listener.accepting) {
                Handle blocked(OpenThread(THREAD_TERMINATE,FALSE,listener.threadId.load()));
                if(blocked)CancelSynchronousIo(blocked.h);
            }
        }
        if(done)break;
        Sleep(20);
    }
    for(auto& listener:listeners)listener.thread.join();
    return 0;
}
J remote(std::string_view tool,const J& args,std::string_view origin) {
    auto endpoint=pipeName();bool launched=false;
    auto start=std::chrono::steady_clock::now();
    while(std::chrono::steady_clock::now()-start<std::chrono::seconds(180)) {
        Handle pipe(CreateFileW(endpoint.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,nullptr));
        if(pipe) {
            send(pipe.h,{{"tool",tool},{"arguments",args},{"origin",origin}});
            auto r=receive(pipe.h);
            if(r.contains("error"))throw std::runtime_error(str(r,"error","",8192));
            return r.at("value");
        }
        auto err=GetLastError();
        if(err==ERROR_PIPE_BUSY){WaitNamedPipeW(endpoint.c_str(),200);continue;}
        require(err==ERROR_FILE_NOT_FOUND||err==ERROR_SEM_TIMEOUT,"Cannot connect to TBDA local engine (Windows error "+std::to_string(err)+")");
        if(!launched&&!running()){launch();launched=true;}
        if(launched&&std::chrono::steady_clock::now()-start>std::chrono::seconds(8)&&!running())
            throw std::runtime_error("TBDA engine could not start");
        Sleep(40);
    }
    throw std::runtime_error("TBDA engine is busy");
}
int mcp() {
    enum {Unset,Legacy,Modern} era=Unset;std::string negotiated;
    std::string line;bool big=false;
    auto respond=[](const J& body){std::cout<<body.dump(-1,' ',false,J::error_handler_t::replace)<<'\n'<<std::flush;};
    while(getLine(std::cin,line,big)) {
        J rpc={{"jsonrpc","2.0"},{"id",nullptr}};
        auto error=[&](int code,std::string msg,J data=nullptr) {
            rpc["error"]={{"code",code},{"message",msg}};
            if(!data.is_null())rpc["error"]["data"]=data;
            respond(rpc);
        };
        if(big){error(-32700,"Message exceeds line limit");continue;}
        auto request=J::parse(line,nullptr,false);
        if(request.is_discarded()){error(-32700,"Parse error");continue;}
        if(!request.is_object()||request.value("jsonrpc",J())!="2.0"||
            !request.contains("method")||!request["method"].is_string()) {
            error(-32600,"Invalid JSON-RPC request");continue;
        }
        if(!request.contains("id"))continue;
        auto id=request["id"];
        if(!id.is_string()&&!id.is_number_integer()){error(-32600,"Invalid request ID");continue;}
        rpc["id"]=id;
        try {
            auto method=str(request,"method");auto p=request.value("params",obj());
            if(!p.is_object()){error(-32602,"Expected object params");continue;}
            auto meta=p.value("_meta",obj());
            auto declared=str(meta,"io.modelcontextprotocol/protocolVersion");
            bool modern=method=="server/discover"||era==Modern||!declared.empty();
            J result;
            if(method=="server/discover") {
                if(!declared.empty()&&declared!="2026-07-28") {
                    error(-32022,"Unsupported protocol version",{{"supported",versions},{"requested",declared}});continue;
                }
                result={{"supportedVersions",versions},{"capabilities",caps},{"instructions",instructions},{"ttlMs",3600000},{"cacheScope","public"}};
            } else if(method=="initialize") {
                if(era!=Unset){error(-32600,"Protocol already selected");continue;}
                negotiated=str(p,"protocolVersion","2025-11-25");
                if(negotiated=="2026-07-28"||std::find(versions.begin(),versions.end(),negotiated)==versions.end())negotiated="2025-11-25";
                era=Legacy;modern=false;
                result={{"protocolVersion",negotiated},{"serverInfo",serverInfo},{"capabilities",caps},{"instructions",instructions}};
            } else {
                if(modern&&declared!="2026-07-28") {
                    error(-32022,"Unsupported protocol version",{{"supported",versions},{"requested",declared}});continue;
                }
                if(modern&&era==Legacy){error(-32600,"Legacy protocol already selected");continue;}
                if(modern)era=Modern;
                if(era==Unset&&method!="ping"){error(-32002,"Initialize or specify a protocol version first");continue;}
                if(method=="ping")result=obj();
                else if(method=="tools/list")result={{"tools",tools()}};
                else if(method=="resources/templates/list")result={{"resourceTemplates",arr()}};
                else if(method=="resources/list")result={{"resources",{{{"uri",skillUri},{"name","vst-keyswitch"},
                    {"description","Built-in VST3 articulation and official PDF workflow"},{"mimeType","text/markdown"}},
                    {{"uri",productionUri},{"name","audio-production"},{"description","Required production guide for groove, MIDI, and source-preserving sound"},{"mimeType","text/markdown"}},
                    {{"uri",auditUri},{"name","track-audibility"},{"description","MIDI range and track audibility checks"},{"mimeType","text/markdown"}}}}};
                else if(method=="resources/read"&&(str(p,"uri")==skillUri||str(p,"uri")==productionUri||str(p,"uri")==auditUri)) {
                    auto uri=str(p,"uri");
                    auto guide=uri==skillUri?keyswitchSkill():uri==auditUri?trackAudibility:production;
                    result={{"contents",{{{"uri",uri},{"mimeType","text/markdown"},{"text",guide}}}}};
                }
                else if(method=="prompts/list") {
                    J keys={{"name","vst-keyswitch"},{"description","Resolve a VST3 articulation before composing"},
                        {"arguments",{{{"name","track"},{"description","Instrument track ID"},{"required",true}},
                                      {{"name","instrument"},{"description","Library or patch name"},{"required",false}}}}};
                    J audit={{"name","track-audibility"},{"description","Check project tracks, sounding MIDI pitches and patch ranges"}};
                    result={{"prompts",J::array({std::move(keys),std::move(audit)})}};
                }
                else if(method=="prompts/get"&&str(p,"name")=="vst-keyswitch") {
                    auto a=p.value("arguments",obj());
                    auto t=keyswitchSkill()+"\nCurrent task parameters: "+a.dump();
                    result={{"description","Resolve a VST3 articulation"},{"messages",{{{"role","user"},{"content",{{"type","text"},{"text",t}}}}}}};
                } else if(method=="prompts/get"&&str(p,"name")=="track-audibility") {
                    result={{"description","Verify track audibility and playing range"},{"messages",
                        {{{"role","user"},{"content",{{"type","text"},{"text",trackAudibility}}}}}}};
                } else if(method=="tools/call") {
                    auto n=str(p,"name");
                    try {
                        auto r=remote(n,p.value("arguments",obj()),"mcp");J items=arr();
                        if(r.is_object()&&r.contains("imageBase64")) {
                            items.push_back({{"type","image"},{"mimeType","image/png"},{"data",r["imageBase64"]}});
                            r.erase("imageBase64");
                        }
                        if(r.is_object()&&r.contains("audioBase64")) {
                            auto audio=r["audioBase64"];r.erase("audioBase64");
                            if(negotiated=="2024-11-05")r["audioBase64"]=audio;
                            else items.push_back({{"type","audio"},{"mimeType","audio/wav"},{"data",audio}});
                        }
                        items.push_back({{"type","text"},{"text",r.dump()}});
                        result={{"content",items},{"isError",false}};
                        if(r.is_object()&&negotiated!="2024-11-05"&&negotiated!="2025-03-26")result["structuredContent"]=r;
                    } catch(const std::exception& e) {
                        result={{"isError",true},{"content",{{{"type","text"},{"text",e.what()}}}}};
                    }
                } else {error(-32601,"Unknown method or resource");continue;}
            }
            if(modern){result["resultType"]="complete";result["_meta"]={{"io.modelcontextprotocol/serverInfo",serverInfo}};}
            rpc["result"]=std::move(result);respond(rpc);
        } catch(const std::exception& e){error(-32602,e.what());}
    }
    return 0;
}
int cli(const std::vector<std::wstring>& words) {
    if(words.empty()||words[0]==L"--help") {
        std::cout<<"TBDA 1.0.0\n  --mcp                         stdio MCP server\n  --cli tools                    List tools and schemas\n  --cli TOOL [JSON]              Call a tool with JSON arguments\n";return 0;
    }
    J args=obj();
    if(words.size()>1)args=J::parse(utf8(words[1]));
    auto data=words[0]==L"tools"?tools():remote(utf8(words[0]),args,"cli");
    std::cout<<data.dump(2)<<'\n';return 0;
}
}
