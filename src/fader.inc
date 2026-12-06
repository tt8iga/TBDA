double amplitude(double db){return db<=-100?0:std::pow(10,db/20);}
struct Fader {
    Curve volume,pan;
    double gain,pos;
    float left,right;
    Fader(const J& t,const Clock& clock):volume(t["automation"],"gain",clock),pan(t["automation"],"pan",clock),
        gain(t["gain"]),pos(t["pan"]),left(float(amplitude(gain)*std::sqrt(1-pos))),right(float(amplitude(gain)*std::sqrt(1+pos))){}
    bool fixed()const{return volume.empty()&&pan.empty();}
    Frame apply(Frame f,size_t i)const {
        if(fixed())return {f.l*left,f.r*right};
        auto v=amplitude(volume.at(i,gain)),d=pan.at(i,pos);
        return {float(f.l*v*std::sqrt(1-d)),float(f.r*v*std::sqrt(1+d))};
    }
    void sum(Audio& dest,const Audio& src,double gain=1)const {
        if(gain==0||(fixed()&&left==0&&right==0))return;
        if(dest.empty())dest.resize(src.size());
        if(fixed()) {
            float l=float(left*gain),r=float(right*gain);
            for(size_t i=0;i<src.size();++i){dest[i].l+=src[i].l*l;dest[i].r+=src[i].r*r;}
        } else {
            for(size_t i=0;i<src.size();++i){
                auto f=apply(src[i],i);dest[i].l+=float(f.l*gain);dest[i].r+=float(f.r*gain);
            }
        }
    }
    Audio slice(const Audio& src,size_t at)const {
        Audio out(src.size()-at);
        if(fixed()){for(size_t i=0;i<out.size();++i)out[i]={src[at+i].l*left,src[at+i].r*right};}
        else for(size_t i=0;i<out.size();++i)out[i]=apply(src[at+i],at+i);
        return out;
    }
};
