#pragma once
#include "audio.hpp"
namespace te {
J tools();
class Engine {
    struct ExportTask {
        std::atomic_bool cancel=false;
        std::mutex mutex;
        J state;
        std::jthread thread;
        ~ExportTask(){cancel=true;}
    };
    std::mutex stateMutex;
    std::map<std::string,std::unique_ptr<ExportTask>> exports;
    std::vector<std::string> exportOrder;
    std::map<size_t,J> auditPayloads;
    std::atomic_bool quit=false;
    size_t playRequest=0,auditCount=0;
    J project,settings,log=arr(),discovered=arr();
    std::vector<std::string> undo,redo;
    std::string currentArchive;
    fs::path file;
    Player player;
    Tick cursor=0;
    size_t serial=0;
    bool dirty=false,recovered=false;
    struct PreviewRequest {
        J session;
        size_t generation=0;
        std::shared_ptr<std::atomic_bool> cancelled;
    };
    std::shared_ptr<RealtimeGraph> playback;
    std::mutex previewMutex;
    std::condition_variable previewWake;
    std::optional<PreviewRequest> previewQueue;
    std::shared_ptr<std::atomic_bool> previewCancelled;
    std::jthread previewThread;
    std::string previewError;
    bool previewPending=false;
    void queuePreview();
    void cancelPreview();
    void previewLoop(std::stop_token);
    void updatePlayback(bool liveMix);
    J apply(J&,std::string_view,const J&,const J* prepared=nullptr);
    J run(std::string_view,const J&);
    J transport(std::string_view,const J&,std::unique_lock<std::mutex>&);
    J startExport(const J&);
    std::string checkpoint(const J&,const fs::path&,bool);
    std::string takeArchive();
    void replace(J,fs::path,bool);
    void commit(J,bool liveMix=false);
    J status(bool);
public:
    Engine();
    ~Engine();
    J call(std::string_view tool,const J& args,std::string_view origin);
    bool closing()const{return quit.load();}
};
}
