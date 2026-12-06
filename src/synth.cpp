#include "audio.hpp"
namespace te {
Curve::Curve(const J& lanes,std::string_view target,const Clock& clock) {
    for(auto& lane:lanes) {
        if(lane["target"]!=target)continue;
        for(auto& p:lane["points"]) {
            auto sample=std::llround(clock.seconds(p["tick"])*Rate);
            if(!points.empty()&&sample==points.back().first)points.pop_back();
            points.emplace_back(sample,p["value"]);
        }
    }
}
double Curve::at(int64_t s,double baseline)const {
    if(points.empty()||s<points.front().first)return baseline;
    auto next=std::upper_bound(points.begin(),points.end(),s,[](auto a,const auto& p){return a<p.first;});
    auto prev=std::prev(next);
    if(next==points.end())return prev->second;
    return std::lerp(prev->second,next->second,double(s-prev->first)/(next->first-prev->first));
}
namespace {
enum Wave {Sine,Triangle,Saw,Square,Noise};
enum Mode {Subtractive,Additive,FM,Wavetable,Noisy,Modal};
enum Mod {Lfo,Env,Velocity,Key,Wheel,Random};
enum Target {Pitch,Cutoff,Amplitude,Index,Morph,Pan};
int indexOf(std::string_view name,std::initializer_list<std::string_view> choices) {
    return int(std::find(choices.begin(),choices.end(),name)-choices.begin());
}
int waveOf(const J& q) {return indexOf(str(q,"wave"),{"sine","triangle","saw","square","noise"});}
struct RNG {
    uint32_t seed;
    float next() {
        seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
        return float(seed>>8)*(2.0f/16777216.0f)-1.0f;
    }
};
double wrap(double x) {return x-std::floor(x);}
double blep(double phase,double inc) {
    if(phase<inc){double x=phase/inc;return 2*x-x*x-1;}
    if(phase>1-inc){double x=(phase-1)/inc;return x*x+2*x+1;}
    return 0;
}
double basic(int wave,double p,double inc,double random) {
    switch(wave) {
        case Triangle: {
            double sum=0;
            for(int h=1;h<=17&&h*inc<0.49;h+=2)sum+= ((h&2)?-1.0:1.0)*std::sin(Tau*h*p)/(h*h);
            return sum*8/(std::numbers::pi*std::numbers::pi);
        }
        case Saw:return 2*p-1-blep(p,inc);
        case Square:return (p<0.5?1.0:-1.0)+blep(p,inc)-blep(wrap(p+0.5),inc);
        case Noise:return random;
        default:return std::sin(Tau*p);
    }
}
double spectrum(const std::vector<double>& h,double phase,double inc) {
    double output=0,total=0;
    for(size_t i=0;i<h.size();++i) {
        double f=(i+1)*inc;
        if(f>=0.49)break;
        double w=h[i]*std::clamp((0.49-f)/0.07,0.0,1.0);
        output+=w*std::sin(Tau*phase*(i+1));total+=std::abs(w);
    }
    return output/std::max(1.0,total);
}
struct Table {
    static constexpr size_t Size=512,Levels=7;
    std::vector<std::array<std::array<float,Size>,Levels>> frames;
    explicit Table(const J& q) {
        for(auto& shape:q) {
            auto h=shape.get<std::vector<double>>();
            auto& frame=frames.emplace_back();
            for(size_t m=0;m<Levels;++m) {
                auto count=std::min(h.size(),size_t(64)>>m);
                std::vector<double> band(h.begin(),h.begin()+count);
                for(size_t p=0;p<Size;++p)frame[m][p]=float(spectrum(band,double(p)/Size,0));
            }
        }
    }
    double sample(double phase,double inc,double morph)const {
        double level=std::clamp(std::log2(64*inc/0.44),0.0,double(Levels-1));
        size_t m=size_t(level),next=std::min(m+1,Levels-1);
        double pos=phase*Size,shape=morph*(frames.size()-1);
        size_t p=size_t(pos)&(Size-1),q=(p+1)&(Size-1),a=size_t(shape),b=std::min(a+1,frames.size()-1);
        auto lerp=[&](size_t s,size_t l){return std::lerp(double(frames[s][l][p]),double(frames[s][l][q]),pos-std::floor(pos));};
        return std::lerp(std::lerp(lerp(a,m),lerp(a,next),level-m),std::lerp(lerp(b,m),lerp(b,next),level-m),shape-a);
    }
};
struct Params {
    int mode,wave,lwave;
    double gain,a,d,s,r,cutoff,resonance,ratio,index,morph,noise,sweep,lfo;
    uint32_t seed;
    bool sfx;
    std::vector<double> harmonics;
    std::optional<Table> table;
    struct Resonator {double ratio,gain,decay;};
    struct Route {int source,target;double amount;};
    std::vector<Resonator> modes;
    std::vector<Route> matrix;
    std::array<bool,6> driven{};
    bool lfoUsed=false;
    explicit Params(const J& q):
        mode(indexOf(str(q,"mode"),{"subtractive","additive","fm","wavetable","noise","modal"})),wave(waveOf(q)),lwave(waveOf(q["lfo"])),
        gain(q["gain"]),a(q["attack"]),d(q["decay"]),s(q["sustain"]),r(q["release"]),cutoff(q["cutoff"]),resonance(q["resonance"]),
        ratio(q["ratio"]),index(q["index"]),morph(q["morph"]),noise(q["noiseColor"]),sweep(q["sweep"]),lfo(q["lfo"]["hz"]),
        seed(q["seed"]),sfx(q["sfx"]),harmonics(q["harmonics"].get<std::vector<double>>()) {
        if(mode==Wavetable)table.emplace(q["tables"]);
        for(auto& m:q["modes"])modes.push_back({m["ratio"],m["gain"],m["decay"]});
        for(auto& m:q["matrix"])matrix.push_back({indexOf(str(m,"source"),{"lfo","envelope","velocity","key","modwheel","random"}),
            indexOf(str(m,"target"),{"pitch","cutoff","amplitude","index","morph","pan"}),m["amount"]});
        for(auto& route:matrix) {
            driven[route.target]=true;
            lfoUsed=lfoUsed||route.source==Lfo;
        }
    }
    double env(double t) const {
        return t<a? t/a : std::lerp(1.0,s,std::clamp((t-a)/d,0.0,1.0));
    }
};
struct Voice {
    int key,channel;double velocity,frequency,phase=0,modPhase=0,noiseMem=0,sv1=0,sv2=0,lfoRandom=0,lfoCycle=-1;
    size_t first,off,release=SIZE_MAX;
    RNG random;
    double fixedRandom,releaseEnv=0;
    std::array<double,9> fmHistory{};
    int fmCursor=0;
};
struct Channel {
    double volume=1,expression=1,wheel=0,pan=0;
    bool sustain=false;
};
double pole(double hz) {return std::tan(std::numbers::pi*std::clamp(hz,20.0,Rate*0.44)/Rate);}
double filter(Voice& v,double x,double g,double res) {
    double k=2.0-1.8*res;
    double a=1/(1+g*(g+k)),z1=a*(v.sv1+g*(x-v.sv2)),z2=v.sv2+g*z1;
    v.sv1=2*z1-v.sv1;v.sv2=2*z2-v.sv2;return z2;
}
double calcFM(Voice& v,double inc,double ratio,double index) {
    // Two-times oversampling plus a low-pass half-band decimator.
    constexpr std::array coeff={0.0,-0.022,0.0,0.272,0.5,0.272,0.0,-0.022,0.0};
    index=std::min(index,std::max(0.0,(0.92/std::max(inc*ratio,1e-8)-1/ratio)-2.0));
    for(int i=0;i<2;++i) {
        v.fmHistory[v.fmCursor]=std::sin(Tau*v.phase+index*std::sin(Tau*v.modPhase));
        v.fmCursor=(v.fmCursor+1)%int(coeff.size());
        v.phase=wrap(v.phase+inc*0.5);v.modPhase=wrap(v.modPhase+inc*ratio*0.5);
    }
    double result=0;
    for(size_t i=0;i<coeff.size();++i)result+=coeff[i]*v.fmHistory[(v.fmCursor+i)%coeff.size()];
    return result;
}
}
struct SynthStream::Impl {
    Sequence data;
    Params p;
    Curve cutoff;
    std::vector<size_t> starts,ends,ccFrames;
    double constantPole;
    bool movingCutoff,pitchSweep;
    std::array<Channel,16> channels{};
    std::vector<Voice> voices;
    size_t note=0,cc=0;
    Impl(const J& track,Sequence sequence,const Clock& clock):
        data(std::move(sequence)),p(track["patch"]),cutoff(track["automation"],"cutoff",clock),
        constantPole(pole(p.cutoff)),movingCutoff(!cutoff.empty()),pitchSweep(p.sfx&&p.sweep!=0) {
        auto frameAt=[&](Tick t){return size_t(std::max(0LL,std::llround(clock.seconds(t)*Rate)));};
        starts.reserve(data.notes.size());ends.reserve(data.notes.size());ccFrames.reserve(data.cc.size());
        for(auto& n:data.notes){starts.push_back(frameAt(n.at));ends.push_back(std::max(starts.back()+1,frameAt(n.at+n.len)));}
        for(auto& c:data.cc)ccFrames.push_back(frameAt(c.at));
        voices.reserve(96);
    }
    void release(Voice& v,size_t at) {
        if(v.release==SIZE_MAX){v.release=at;v.releaseEnv=p.env(double(at-v.first)/Rate);}
    }
    void startVoice(size_t i,size_t at) {
        auto n=data.notes[i];
        if(voices.size()>=96)voices.erase(voices.begin());
        uint32_t rand=p.seed^(uint32_t(n.at)*0x9e3779b9u)^(uint32_t(n.key+128*n.channel)*0x85ebca6bu)^uint32_t(i+1);
        Voice v{n.key,n.channel,n.velocity/127.0,440*std::exp2((n.key-69)/12.0)};
        v.first=at;v.off=ends[i];v.random={rand?rand:1u};v.fixedRandom=v.random.next();
        voices.push_back(v);
    }
    void control(size_t at) {
        auto c=data.cc[cc++];auto& ch=channels[c.channel];double v=c.value/127.0;
        switch(c.cc){
            case 1:ch.wheel=v;break;
            case 7:ch.volume=v;break;
            case 10:ch.pan=std::clamp((c.value-64)/63.0,-1.0,1.0);break;
            case 11:ch.expression=v;break;
            case 64:ch.sustain=c.value>=64;break;
            case 120:std::erase_if(voices,[&](const auto& n){return n.channel==c.channel;});break;
            case 121:ch=Channel{};break;
            case 123:for(auto& n:voices)if(n.channel==c.channel)release(n,at);break;
        }
    }
    void process(size_t first,std::span<Frame> out,bool jump) {
        std::fill(out.begin(),out.end(),Frame{});
        if(data.notes.empty())return;
        if(jump) {
            channels={};voices.clear();note=cc=0;
            while(cc<ccFrames.size()&&ccFrames[cc]<first)control(first);
            while(note<starts.size()&&starts[note]<first){if(ends[note]>first)startVoice(note,first);++note;}
        }
        const size_t frames=first+out.size();
        for(size_t s=first;s<frames;++s) {
            while(cc<ccFrames.size()&&ccFrames[cc]<=s)control(s);
            std::erase_if(voices,[&](const auto& n){return n.release!=SIZE_MAX&&s-n.release>=size_t(p.r*Rate);});
            while(note<starts.size()&&starts[note]<=s){startVoice(note,s);++note;}
            if(voices.empty()) {
                size_t next=std::min(note<starts.size()?starts[note]:frames,cc<ccFrames.size()?ccFrames[cc]:frames);
                if(next>s)s=std::min(next,frames)-1;
                continue;
            }
            double baseCutoff=movingCutoff?cutoff.at(s,p.cutoff):p.cutoff;
            double basePole=movingCutoff?pole(baseCutoff):constantPole;
            double left=0,right=0;
            for(auto& v:voices) {
                auto& ch=channels[v.channel];
                if(!ch.sustain&&s>=v.off)release(v,s);
                double age=(s-v.first)/double(Rate);
                double env=v.release==SIZE_MAX?p.env(age):v.releaseEnv*std::max(0.0,1.0-double(s-v.release)/(Rate*p.r));
                double lfoPhase=age*p.lfo, cycle=std::floor(lfoPhase);
                if(cycle!=v.lfoCycle){v.lfoCycle=cycle;v.lfoRandom=v.random.next();}
                const double sources[]={p.lfoUsed?basic(p.lwave,wrap(lfoPhase),p.lfo/Rate,v.lfoRandom):0,env,v.velocity,v.key/127.0,ch.wheel,v.fixedRandom};
                double mod[6]{};
                for(auto& m:p.matrix)mod[m.target]+=sources[m.source]*m.amount;
                double sweep=pitchSweep?p.sweep*std::exp(-age*5):0;
                double factor=p.driven[Pitch]||pitchSweep?std::exp2(std::clamp(mod[Pitch],-3.0,3.0)+sweep/12):1;
                double inc=std::clamp(v.frequency*factor/Rate,0.000001,0.445);
                double white=v.random.next(),value=0;
                switch(p.mode) {
                    case Subtractive:value=basic(p.wave,v.phase,inc,white);break;
                    case Additive:value=spectrum(p.harmonics,v.phase,inc);break;
                    case FM:value=calcFM(v,inc,p.ratio,std::clamp(p.index+mod[Index]*8,0.0,16.0));break;
                    case Wavetable:value=p.table->sample(v.phase,inc,std::clamp(p.morph+mod[Morph],0.0,1.0));break;
                    case Noisy:
                        v.noiseMem+=0.11*(white-v.noiseMem);
                        value=std::lerp(white,v.noiseMem*2,p.noise);break;
                    case Modal:
                        for(auto& m:p.modes)if(inc*m.ratio<0.45)value+=m.gain*std::exp(-age/m.decay)*std::sin(Tau*v.phase*m.ratio);
                        value/=std::max(1.0,double(p.modes.size())/3);break;
                }
                if(p.mode!=FM) v.phase=p.mode==Modal?v.phase+inc:wrap(v.phase+inc);
                double g=p.driven[Cutoff]?pole(baseCutoff*std::exp2(std::clamp(mod[Cutoff],-3.0,3.0)*3)):basePole;
                value=filter(v,value,g,p.resonance);
                value*=p.gain*env*v.velocity*ch.volume*ch.expression*std::clamp(1+mod[Amplitude],0.0,2.0);
                double pan=std::clamp(ch.pan+mod[Pan],-1.0,1.0);
                if(pan==0){left+=value;right+=value;}
                else {left+=value*std::sqrt(1-pan);right+=value*std::sqrt(1+pan);}
            }
            out[s-first]={float(left),float(right)};
        }
    }
};
SynthStream::SynthStream(const J& track,Sequence data,const Clock& clock):impl(std::make_unique<Impl>(track,std::move(data),clock)){}
SynthStream::~SynthStream()=default;
void SynthStream::process(size_t first,std::span<Frame> out,bool jump){impl->process(first,out,jump);}
Audio synth(const J& track,const Sequence& sequence,const Clock& clock,size_t frames) {
    Audio out(frames);
    SynthStream synth(track,sequence,clock);
    synth.process(0,out,false);
    return out;
}
}
