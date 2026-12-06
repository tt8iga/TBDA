#include "audio.hpp"
namespace te {
namespace {
constexpr int FFT=2048,Hop=480,Bands=40;
using Complex=std::complex<double>;
void fft(std::array<Complex,FFT>& data) {
    for(size_t i=1,j=0;i<FFT;++i) {
        size_t bit=FFT>>1;for(;j&bit;bit>>=1)j^=bit;j^=bit;
        if(i<j)std::swap(data[i],data[j]);
    }
    for(int len=2;len<=FFT;len*=2) {
        Complex unit=std::polar(1.0,-Tau/len);
        for(int i=0;i<FFT;i+=len) {
            Complex w=1;
            for(int j=0;j<len/2;++j) {
                auto a=data[i+j],b=data[i+j+len/2]*w;
                data[i+j]=a+b;data[i+j+len/2]=a-b;w*=unit;
            }
        }
    }
}
struct Biquad {
    double b0,b1,b2,a1,a2,s1=0,s2=0;
    double process(double x) {
        double y=b0*x+s1;s1=b1*x-a1*y+s2;s2=b2*x-a2*y;return y;
    }
};
double db(double v){return v>1e-15?20*std::log10(v):-300;}
double loud(double v){return v>1e-15?-0.691+10*std::log10(v):-300;}
double mel(double hz){return 2595*std::log10(1+hz/700);}
template<size_t N> J vec(std::array<double,N> a,int count=1) {
    J j=arr();for(double x:a)j.push_back(std::round(x/std::max(1,count)*10000)/10000);return j;
}
}
J analyse(const Audio& a,int count) {
    require(!a.empty(),"No audio to analyze");
    require(count>=1&&count<=128,"Feature frame count must be 1–128");
    std::array<Biquad,2> shelf,high;
    for(int i=0;i<2;++i) {
        shelf[i]={1.53512485958697,-2.69169618940638,1.19839281085285,-1.69065929318241,0.73248077421585};
        high[i]={1.,-2.,1.,-1.99004745483398,0.99007225036621};
    }
    double energy=0,peak=0,kw=0;size_t clipped=0;
    std::array<double,4> window{};size_t block=0,windowAt=0;
    std::vector<double> loudBlocks;
    for(auto& x:a) {
        double l=x.l,r=x.r;energy+=l*l+r*r;double p=std::max(std::abs(l),std::abs(r));peak=std::max(peak,p);clipped+=p>1;
        double kl=high[0].process(shelf[0].process(l)),kr=high[1].process(shelf[1].process(r));kw+=kl*kl+kr*kr;
        if(++block==Rate/10) {
            window[windowAt%4]=kw;block=0;++windowAt;kw=0;
            if(windowAt>=4)loudBlocks.push_back(std::accumulate(window.begin(),window.end(),0.0)/(Rate*0.4));
        }
    }
    double sum=0;int n=0;
    for(double z:loudBlocks)if(loud(z)>=-70){sum+=z;++n;}
    double gate=n?std::max(-70.0,loud(sum/n)-10):-70.0;
    sum=0;n=0;
    for(double z:loudBlocks)if(loud(z)>=gate){sum+=z;++n;}
    J integrated=n?J(loud(sum/n)):J(nullptr);
    size_t frames=(a.size()+Hop-1)/Hop;
    count=std::min(count,int(frames));
    struct Pool {std::array<double,Bands> mel{};std::array<double,12> chroma{};std::array<double,13> mfcc{};int n=0;};
    std::vector<Pool> pools(count);
    std::vector<double> flux(frames);
    std::array<double,Bands+2> edges;
    for(size_t i=0;i<edges.size();++i)edges[i]=std::lerp(mel(25),mel(18000),double(i)/(Bands+1));
    struct BinInfo {int band=-1,pitch=0;double l=0,r=0;bool chroma=false;};
    std::array<BinInfo,FFT/2> mapping;
    for(size_t k=1;k<mapping.size();++k) {
        double hz=double(k)*Rate/FFT,m=mel(hz);
        auto i=std::upper_bound(edges.begin(),edges.end(),m)-edges.begin()-1;
        if(i>=0&&i<=Bands) {
            double r=(m-edges[i])/(edges[i+1]-edges[i]);
            mapping[k]={int(i),0,1-r,r,false};
        }
        if(hz>=50&&hz<=5000) {
            int pitch=int(std::lround(69+12*std::log2(hz/440)));
            mapping[k].pitch=(pitch+120)%12;mapping[k].chroma=true;
        }
    }
    std::array<double,FFT> hann{};
    for(int i=0;i<FFT;++i)hann[i]=0.5-0.5*std::cos(Tau*i/(FFT-1));
    std::array<std::array<double,Bands>,13> dct{};
    for(int q=0;q<13;++q)for(int j=0;j<Bands;++j)dct[q][j]=std::cos(std::numbers::pi*q*(j+0.5)/Bands)*std::sqrt((q?2.0:1.0)/Bands);
    std::array<double,Bands> previous{};
    for(size_t fr=0;fr<frames;++fr) {
        std::array<Complex,FFT> spectrum{};
        int64_t center=int64_t(fr*Hop)-FFT/2;
        for(int i=0;i<FFT;++i) {
            int64_t s=center+i;
            if(s>=0&&size_t(s)<a.size())spectrum[i]=Complex(a[s].l,a[s].r)*hann[i];
        }
        fft(spectrum);
        std::array<double,Bands> logMel{},melEnergy{};
        std::array<double,12> chroma{};
        for(size_t k=1;k<mapping.size();++k) {
            // Recover independent left/right spectra from one complex FFT.
            const auto positive=spectrum[k],negative=std::conj(spectrum[FFT-k]);
            double power=(std::norm(positive+negative)+std::norm(positive-negative))/(2.0*FFT*FFT);
            auto b=mapping[k];
            if(b.band>=0) {
                if(b.band>0)melEnergy[b.band-1]+=power*b.l;
                if(b.band<Bands)melEnergy[b.band]+=power*b.r;
            }
            if(b.chroma)chroma[b.pitch]+=power;
        }
        auto& p=pools[fr*count/frames];++p.n;
        for(int j=0;j<Bands;++j) {
            logMel[j]=std::log(std::max(melEnergy[j],1e-12));
            p.mel[j]+=10*std::log10(std::max(melEnergy[j],1e-12));
            if(fr)flux[fr]+=std::max(0.0,std::log1p(melEnergy[j]*10000)-previous[j]);
            previous[j]=std::log1p(melEnergy[j]*10000);
        }
        double total=std::accumulate(chroma.begin(),chroma.end(),0.0);
        if(total>1e-12)for(int j=0;j<12;++j)p.chroma[j]+=chroma[j]/total;
        for(int q=0;q<13;++q)p.mfcc[q]+=std::inner_product(logMel.begin(),logMel.end(),dct[q].begin(),0.0);
    }
    J melFrames=arr(),chroma=arr(),mfcc=arr(),onsets=arr();
    for(auto& p:pools){melFrames.push_back(vec(p.mel,p.n));chroma.push_back(vec(p.chroma,p.n));mfcc.push_back(vec(p.mfcc,p.n));}
    size_t last=SIZE_MAX;
    for(size_t i=1;i+1<frames&&onsets.size()<256;++i) {
        size_t from=i>12?i-12:0,to=std::min(frames,i+13);
        double local=std::accumulate(flux.begin()+from,flux.begin()+to,0.0)/(to-from);
        if(flux[i]>std::max(0.18,local*2.0)&&flux[i]>=flux[i-1]&&flux[i]>flux[i+1]&&(last==SIZE_MAX||i-last>=8)) {
            onsets.push_back({{"seconds",double(i*Hop)/Rate},{"strength",flux[i]}});last=i;
        }
    }
    double rms=std::sqrt(energy/(2*a.size()));
    return {{"sampleRate",Rate},{"seconds",double(a.size())/Rate},{"frames",count},{"rms",rms},{"rmsDbfs",db(rms)},
        {"peak",peak},{"peakDbfs",db(peak)},{"clippedFrames",clipped},{"lufsIntegrated",integrated},
        {"melDb",melFrames},{"melRangeHz",{25,18000}},{"chroma",chroma},{"mfcc",mfcc},{"onsets",onsets}};
}
}
