#include "audio.hpp"
#include <mmsystem.h>
namespace te {
namespace {
void le(std::string& b,uint32_t x,unsigned n=2){for(unsigned i=0;i<n;++i)b+=char((x>>(8*i))&255);}
void chunk(std::string& b,std::string_view id,const std::string& source){b+=id;le(b,uint32_t(source.size()),4);b+=source;if(source.size()%2)b+='\0';}
int pcm16(float x){return int(std::lround(std::clamp(x,-1.0f,1.0f)*32767.0f));}
constexpr int Steps[]={
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,
    173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,
    1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,
    12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
struct IMA {
    int predictor=0,index=0;
    unsigned encode(int sample) {
        int step=Steps[index],diff=sample-predictor,delta=step>>3;
        unsigned code=diff<0?8:0;diff=std::abs(diff);
        if(diff>=step){code|=4;diff-=step;delta+=step;}
        if(diff>=(step>>1)){code|=2;diff-=step>>1;delta+=step>>1;}
        if(diff>=(step>>2)){code|=1;delta+=step>>2;}
        constexpr int advance[]={-1,-1,-1,-1,2,4,6,8};
        index=std::clamp(index+advance[code&7],0,88);
        predictor=std::clamp(predictor+((code&8)?-delta:delta),-32768,32767);
        return code;
    }
};
}
std::string wav(const Audio& a,bool compressed) {
    std::string fmt,body,data;
    constexpr int ch=2;
    if(compressed) {
        constexpr int block=512,frames=505;
        le(fmt,0x11);le(fmt,ch);le(fmt,Rate,4);le(fmt,Rate*block/frames,4);le(fmt,block);le(fmt,4);
        le(fmt,2);le(fmt,frames);
        chunk(body,"fmt ",fmt);
        std::string count;le(count,uint32_t(a.size()),4);chunk(body,"fact",count);
        data.reserve(((a.size()+frames-1)/frames)*block);
        std::array<IMA,ch> state{};
        for(size_t at=0;at<a.size();at+=frames) {
            for(int c=0;c<ch;++c) {
                auto& s=state[c];auto x=a[at];s.predictor=pcm16(c?x.r:x.l);
                le(data,uint32_t(s.predictor));data+=char(s.index);data+='\0';
            }
            for(int i=1;i<frames;i+=8)for(int c=0;c<ch;++c)for(int j=0;j<8;j+=2) {
                auto x=a[std::min(at+i+j,a.size()-1)],y=a[std::min(at+i+j+1,a.size()-1)];
                auto lo=state[c].encode(pcm16(c?x.r:x.l));auto hi=state[c].encode(pcm16(c?y.r:y.l));
                data+=char(lo|(hi<<4));
            }
        }
    } else {
        le(fmt,1);le(fmt,ch);le(fmt,Rate,4);le(fmt,Rate*ch*3,4);le(fmt,ch*3);le(fmt,24);
        chunk(body,"fmt ",fmt);
        data.reserve(a.size()*ch*3);
        for(auto& x:a)for(float v:{x.l,x.r})le(data,uint32_t(std::lround(std::clamp(v,-1.f,1.f)*8388607.f)),3);
    }
    chunk(body,"data",data);
    std::string bytes="RIFF";le(bytes,uint32_t(body.size()+4),4);bytes+="WAVE";bytes+=body;return bytes;
}
double finitePeak(const Audio& frames) {
    double peak=0;
    for(auto f:frames) {
        require(std::isfinite(f.l)&&std::isfinite(f.r),"Non-finite sample in mixdown");
        peak=std::max({peak,double(std::abs(f.l)),double(std::abs(f.r))});
    }
    return peak;
}
void writePcm24(const fs::path& path,const Audio& frames,double gain,bool softenEnd,const std::atomic_bool* cancel) {
    constexpr size_t Block=8192,Fade=Rate/250;
    const auto bytes=uint32_t(frames.size()*6);
    std::string header="RIFF";le(header,bytes+36,4);header+="WAVEfmt ";
    le(header,16,4);le(header,1);le(header,2);le(header,Rate,4);le(header,Rate*6,4);le(header,6);le(header,24);
    header+="data";le(header,bytes,4);
    atomicWrite(path,[&](HANDLE h) {
        writeBytes(h,header);
        std::string block;block.reserve(Block*6);
        for(size_t i=0;i<frames.size();i+=Block) {
            require(!cancel||!cancel->load(),"Render cancelled");
            block.clear();
            for(size_t j=i;j<std::min(i+Block,frames.size());++j) {
                auto f=frames[j];
                require(std::isfinite(f.l)&&std::isfinite(f.r),"Non-finite sample in mixdown");
                auto r=frames.size()-1-j;
                double g=gain;
                if(softenEnd&&r<Fade)g*=0.5-0.5*std::cos(std::numbers::pi*double(r)/Fade);
                for(auto v:{f.l,f.r}) {
                    double x=std::clamp(double(v)*g,-1.0,1.0);
                    auto q=int32_t(std::lround(x*(x<0?8388608.0:8388607.0)));
                    le(block,uint32_t(q),3);
                }
            }
            writeBytes(h,block);
        }
    });
}
}
