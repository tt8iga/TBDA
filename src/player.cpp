#include "audio.hpp"
#include <mmsystem.h>

namespace te {
namespace {
constexpr size_t Block=PlaybackBlock, Slots=10, BasicDepth=4, Ramp=192;
struct Packet {
    WAVEHDR header{};
    std::array<int16_t,Block*2> pcm{};
    uint64_t deviceFrame=0;
    size_t start=0,valid=0;
    float left=0,right=0;
    bool queued=false,jump=false;
};
size_t wavePosition(HWAVEOUT out) {
    MMTIME t{};t.wType=TIME_SAMPLES;
    if(waveOutGetPosition(out,&t,sizeof t)!=MMSYSERR_NOERROR)return 0;
    if(t.wType==TIME_BYTES)return t.u.cb/4;
    if(t.wType==TIME_MS)return size_t(t.u.ms)*Rate/1000;
    return t.u.sample;
}
int16_t sample16(float x) {
    if(!std::isfinite(x))return 0;
    return int16_t(std::lround(std::clamp(x,-1.0f,1.0f)*32767.0f));
}
}
struct Player::Impl {
    std::mutex mutex;
    std::shared_ptr<RealtimeGraph> next;
    std::shared_ptr<const PlaybackGains> gains=std::make_shared<const PlaybackGains>();
    std::jthread thread;
    std::atomic_bool playing=false,buffering=false;
    std::atomic<size_t> position=0,seekRequest=SIZE_MAX,displaySeek=SIZE_MAX;
    std::atomic<float> left=0,right=0;
    std::atomic_size_t blocks=0,underruns=0;
    std::string error;

    void output(std::stop_token cancelled,size_t cursor) {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
        Handle notify(CreateEventW(nullptr,FALSE,FALSE,nullptr));
        HWAVEOUT device=nullptr;
        std::array<Packet,Slots> slots;
        for(auto& p:slots)p.header.lpData=reinterpret_cast<char*>(p.pcm.data());
        struct Device {
            HWAVEOUT& h;std::array<Packet,Slots>& packets;
            ~Device(){
                if(!h)return;
                waveOutReset(h);
                for(auto& p:packets)if(p.header.dwFlags&WHDR_PREPARED)waveOutUnprepareHeader(h,&p.header,sizeof p.header);
                waveOutClose(h);
            }
        } cleanup{device,slots};
        try {
            require(bool(notify),"Cannot initialize audio device notification");
            WAVEFORMATEX format{WAVE_FORMAT_PCM,2,Rate,Rate*4,4,16,0};
            auto code=waveOutOpen(&device,WAVE_MAPPER,&format,DWORD_PTR(notify.h),0,CALLBACK_EVENT);
            require(code==MMSYSERR_NOERROR,"Windows audio output unavailable ("+std::to_string(code)+")");
            for(auto& p:slots) {
                p.header.dwBufferLength=DWORD(p.pcm.size()*sizeof(int16_t));
                require(waveOutPrepareHeader(device,&p.header,sizeof p.header)==MMSYSERR_NOERROR,"Cannot prepare audio buffer");
            }
            size_t sequence=0,retired=cursor;
            uint64_t written=0,retiredDevice=0;
            bool markSeek=false;
            bool wasGap=false;
            Frame last{};
            float volume=1;
            std::shared_ptr<RealtimeGraph> active;
            while(!cancelled.stop_requested()) {
                size_t clock=wavePosition(device),positionAt=retired;
                for(auto& p:slots)if(p.queued&&(p.header.dwFlags&WHDR_DONE)){
                    p.queued=false;
                    auto stop=p.deviceFrame+p.header.dwBufferLength/4;
                    if(stop>=retiredDevice){retiredDevice=stop;retired=p.start+p.valid;}
                    if(p.jump&&displaySeek.load()==p.start)displaySeek=SIZE_MAX;
                }
                positionAt=retired;float lPeak=0,rPeak=0;
                bool hearing=false;
                for(const auto& p:slots)if(p.queued&&clock>=p.deviceFrame&&clock<p.deviceFrame+p.header.dwBufferLength/4) {
                    positionAt=p.start+std::min(p.valid,size_t(clock-p.deviceFrame));
                    lPeak=p.left;rPeak=p.right;hearing=p.valid!=0;
                    if(p.jump&&displaySeek.load()==p.start)displaySeek=SIZE_MAX;
                    break;
                }
                position=positionAt;left=lPeak;right=rPeak;buffering=!hearing&&wasGap;
                size_t queued=std::count_if(slots.begin(),slots.end(),[](const auto& p){return p.queued;});
                bool drained=queued==0;
                std::shared_ptr<RealtimeGraph> now;
                std::shared_ptr<const PlaybackGains> target;
                {
                    std::scoped_lock guard(mutex);now=next;target=gains;
                }
                auto& p=slots[sequence%Slots];
                size_t depth=now&&now->hasPlugins()?Slots:BasicDepth;
                if(!p.queued&&queued<depth) {
                    if(auto request=seekRequest.exchange(SIZE_MAX);request!=SIZE_MAX){cursor=request;markSeek=true;}
                    bool has=now&&cursor<now->length();
                    if(!has&&now) {
                        if(drained)break;
                    } else {
                        size_t count=has?std::min(Block,now->length()-cursor):Block;
                        bool changed=now!=active;
                        std::array<Frame,Block> buffer{};float peak=0;
                        if(has){
                            if(drained&&blocks.load()>0&&!markSeek&&!changed)++underruns;
                            now->process(cursor,std::span(buffer).first(count),*target,markSeek||changed);
                            ++blocks;
                        }
                        for(size_t i=0;i<count;++i) {
                            float ratio=std::min(1.0f,float(i+1)/Ramp);
                            auto f=buffer[i];
                            if(has&&i<Ramp&&(markSeek||changed||wasGap)) {
                                f={std::lerp(last.l,f.l,ratio),std::lerp(last.r,f.r,ratio)};
                            } else if(!has&&!wasGap&&i<Ramp)f={last.l*(1-ratio),last.r*(1-ratio)};
                            if(has) {
                                size_t remaining=now->length()-cursor-i-1;
                                if(remaining<Ramp){float fade=float(remaining)/Ramp;f.l*=fade;f.r*=fade;}
                            }
                            if(!std::isfinite(f.l)||!std::isfinite(f.r))f={};
                            peak=std::max({peak,std::abs(f.l),std::abs(f.r)});buffer[i]=f;
                        }
                        float safe=peak>0.98855f?0.98855f/peak:1.0f;
                        volume=std::min(safe,volume+0.012f);
                        p.left=p.right=0;
                        for(size_t i=0;i<count;++i) {
                            const auto f=buffer[i];p.left=std::max(p.left,std::abs(f.l*volume));p.right=std::max(p.right,std::abs(f.r*volume));
                            p.pcm[i*2]=sample16(f.l*volume);p.pcm[i*2+1]=sample16(f.r*volume);
                        }
                        last=buffer[count-1];active=now;wasGap=!has;
                        p.start=cursor;p.valid=has?count:0;p.deviceFrame=written;p.jump=markSeek;markSeek=false;p.header.dwBufferLength=DWORD(count*4);
                        require(waveOutWrite(device,&p.header,sizeof p.header)==MMSYSERR_NOERROR,"Cannot submit Windows audio buffer");
                        p.queued=true;written+=count;cursor+=p.valid;++sequence;continue;
                    }
                }
                WaitForSingleObject(notify.h,6);
            }
        } catch(const std::exception& e) {
            std::scoped_lock guard(mutex);error=e.what();
        }
        playing=false;buffering=false;left=right=0;
    }
};
Player::Player():state(std::make_unique<Impl>()){}
Player::~Player(){stop();}
void Player::play(size_t frame) {
    stop();
    {std::scoped_lock guard(state->mutex);state->error.clear();}
    state->blocks=0;state->underruns=0;
    state->position=frame;state->seekRequest=SIZE_MAX;state->displaySeek=SIZE_MAX;state->buffering=true;state->playing=true;
    state->thread=std::jthread([worker=state.get(),frame](std::stop_token stop){worker->output(stop,frame);});
}
void Player::seek(size_t frame) {
    if(state->playing){state->displaySeek=frame;state->seekRequest=frame;}
    else state->position=frame;
}
void Player::offer(std::shared_ptr<RealtimeGraph> audio){std::scoped_lock guard(state->mutex);state->next=std::move(audio);}
void Player::gains(PlaybackGains g) {
    auto fresh=std::make_shared<const PlaybackGains>(std::move(g));
    std::scoped_lock guard(state->mutex);state->gains=std::move(fresh);
}
void Player::stop() {
    if(state->thread.joinable()){state->thread.request_stop();state->thread.join();}
    if(auto at=state->displaySeek.exchange(SIZE_MAX);at!=SIZE_MAX)state->position=at;
    state->seekRequest=SIZE_MAX;state->playing=false;state->buffering=false;
}
J Player::report() {
    std::scoped_lock guard(state->mutex);
    auto pending=state->displaySeek.load();
    return {{"playing",state->playing.load()},{"buffering",state->buffering.load()},{"seconds",double(pending==SIZE_MAX?state->position.load():pending)/Rate},
        {"renderedBlocks",state->blocks.load()},{"underruns",state->underruns.load()},{"signalPath","realtime-blocks"},
        {"left",state->left.load()},{"right",state->right.load()},{"error",state->error}};
}
}
