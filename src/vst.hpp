#pragma once
#include "audio.hpp"
namespace te {
class LivePlugin {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    LivePlugin(J config,const std::atomic_bool* cancel);
    ~LivePlugin();
    size_t latency() const;
    bool healthy() const;
    const std::string& error() const;
    bool begin(size_t at,std::span<const Frame>,bool jump);
    bool finish(std::span<Frame>);
};
std::shared_ptr<LivePlugin> prepareLivePlugin(const J&,const J&,const J&,const Sequence&,const std::atomic_bool*);

J scanPlugins();
J inspectPlugin(const J& instance);
Audio runPlugin(const J& instance,const J& track,const J& project,const Sequence& events,const Audio& signal,const std::atomic_bool* cancel=nullptr);
J pluginEditor(const J& instance,std::string_view mode,const J& args);
J pluginPerformance();
void releasePlugin(std::string_view instance);
void releasePlugins();
int pluginWorker(const fs::path&,std::wstring_view channel,std::wstring_view desktop);
}
