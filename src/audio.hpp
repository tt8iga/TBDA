#pragma once
#include "project.hpp"
namespace te {
struct Frame {float l=0,r=0;};
using Audio=std::vector<Frame>;
struct Render {Audio mix;std::map<std::string,Audio> stems;Tick start=0,end=0;std::vector<std::string> warnings;size_t reusedTracks=0,renderedTracks=0;};
class Curve {
    std::vector<std::pair<int64_t,double>> points;
public:
    Curve()=default;
    Curve(const J& lanes,std::string_view target,const Clock&);
    double at(int64_t sample,double baseline) const;
    bool empty()const{return points.empty();}
};
class SynthStream {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    SynthStream(const J& track,Sequence,const Clock&);
    ~SynthStream();
    void process(size_t first,std::span<Frame>,bool jump);
};
Audio synth(const J& track,const Sequence&,const Clock&,size_t frames);
Render render(const J&,Tick,Tick,double tail,bool stems=false,const std::atomic_bool* cancel=nullptr);
void clearRenderCache();
double finitePeak(const Audio&);
void writePcm24(const fs::path&,const Audio&,double gain=1,bool softenEnd=false,const std::atomic_bool* cancel=nullptr);
std::string wav(const Audio&, bool compressed=false);
J analyse(const Audio&,int points);
constexpr size_t PlaybackBlock=1024;
using PlaybackGains=std::map<std::string,float>;
class RealtimeGraph {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    RealtimeGraph(const J&,const std::atomic_bool* cancel);
    ~RealtimeGraph();
    size_t length() const;
    size_t latency() const;
    bool hasPlugins() const;
    void process(size_t first,std::span<Frame>,const PlaybackGains&,bool jump);
    std::vector<std::string> warnings() const;
};
PlaybackGains playbackGains(const J&);
class Player {
    struct Impl;
    std::unique_ptr<Impl> state;
public:
    Player();
    ~Player();
    void play(size_t frame);
    void seek(size_t frame);
    void offer(std::shared_ptr<RealtimeGraph>);
    void gains(PlaybackGains);
    void stop();
    J report();
};
}
