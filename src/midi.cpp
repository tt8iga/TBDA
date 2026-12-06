#include "project.hpp"
#include <deque>
namespace te {
namespace {
struct Reader {
    std::string_view data;size_t at=0;
    size_t left()const{return data.size()-at;}
    std::string_view take(size_t n){require(n<=left(),"Truncated MIDI");auto x=data.substr(at,n);at+=n;return x;}
    unsigned byte(){return static_cast<unsigned char>(take(1)[0]);}
    unsigned be(int n){unsigned v=0;while(n--)v=(v<<8)|byte();return v;}
    unsigned vlq(){unsigned v=0;for(int i=0;i<4;++i){auto b=byte();v=(v<<7)|(b&127);if(b<128)return v;}throw std::runtime_error("Invalid MIDI VLQ");}
};
void be(std::string& s,unsigned x,int n){while(n--)s+=char((x>>(n*8))&255);}
void vlq(std::string& s,Tick n) {
    require(n>=0 && n<=0x0fffffff,"MIDI delta exceeds format limits");
    std::array<char,4> b{};int i=3;b[i]=char(n&127);
    while((n>>=7)>0)b[--i]=char((n&127)|128);
    s.append(b.data()+i,4-i);
}
void midiChunk(std::string& out,std::string id,const std::string& content){out+=id;be(out,unsigned(content.size()),4);out+=content;}
std::string midiName(std::string_view bytes){
    if(bytes.empty())return {};
    try {wide(bytes);return std::string(bytes);}catch(...) {
        std::string s;
        for(unsigned char c:bytes)if(c>=32&&c<127)s+=char(c);
        return s;
    }
}
}
J readMidi(std::string_view bytes) {
    Reader file{bytes};
    require(file.take(4)=="MThd","Expected Standard MIDI File");
    Reader h{file.take(file.be(4))};
    unsigned format=h.be(2),count=h.be(2),division=h.be(2);
    require(format<=1&&count>0&&count<=512&&division>0&&division<32768,"MIDI requires format 0/1 and PPQ timing");
    if(format==0)require(count==1,"Format 0 must contain one track");
    std::map<Tick,double> tempos;
    std::map<Tick,std::pair<int,int>> meters;
    J result={{"tracks",arr()},{"tempo",arr()},{"meter",arr()},{"warnings",arr()}};
    for(unsigned ti=0;ti<count;) {
        auto tag=file.take(4);Reader track{file.take(file.be(4))};
        if(tag!="MTrk")continue;
        Tick raw=0;unsigned running=0;std::string title="MIDI "+std::to_string(ti+1);
        using Active=std::pair<Tick,unsigned>;
        std::map<std::pair<int,int>,std::deque<Active>> active;
        J notes=arr(),cc=arr();
        auto close=[&](int ch,int key,Active note,Tick t) {
            notes.push_back({{"tick",note.first},{"length",std::max<Tick>(1,t-note.first)},{"key",key},{"velocity",note.second},{"channel",ch}});
        };
        while(track.left()) {
            raw+=track.vlq();Tick t=(raw*PPQ+division/2)/division;
            require(t<MaxTick,"MIDI exceeds tick limit");
            auto status=track.byte();int first=-1;
            if(status<128){require(running!=0,"Invalid MIDI running status");first=status;status=running;}
            if(status==0xff) {
                running=0;auto type=track.byte();auto data=track.take(track.vlq());
                if(type==0x2f)break;
                if(type==0x03) {
                    auto s=midiName(data.substr(0,128));
                    if(!s.empty()&&s.find('\0')==std::string::npos)title=s;
                }
                if(type==0x51&&data.size()==3) {
                    Reader b{data};auto micros=b.be(3);
                    if(micros)tempos[t]=std::clamp(60000000.0/micros,20.0,400.0);
                }
                if(type==0x58&&data.size()>=2) {
                    int beats=static_cast<unsigned char>(data[0]),pow=static_cast<unsigned char>(data[1]);
                    if(beats>=1&&beats<=32&&pow<=5)meters[t]={beats,1<<pow};
                }
                continue;
            }
            if(status==0xf0||status==0xf7) {running=0;track.take(track.vlq());continue;}
            require(status>=0x80&&status<0xf0,"Unsupported MIDI status");
            running=status;int ch=status&15,op=status&0xf0;
            int one=first<0?int(track.byte()):first,two=(op==0xc0||op==0xd0)?0:int(track.byte());
            require(one<128&&two<128,"Invalid MIDI channel data");
            if(op==0x90&&two)active[{ch,one}].push_back({t,unsigned(two)});
            if(op==0x80||(op==0x90&&!two)) {
                auto& stack=active[{ch,one}];
                if(!stack.empty()){close(ch,one,stack.front(),t);stack.pop_front();}
            }
            if(op==0xb0)cc.push_back({{"tick",t},{"channel",ch},{"cc",one},{"value",two}});
            require(notes.size()+cc.size()<200000,"Too many MIDI events in track");
        }
        Tick end=(raw*PPQ+division/2)/division;
        for(auto& [key,pending]:active)for(auto& n:pending)close(key.first,key.second,n,end);
        if(!notes.empty()||!cc.empty()) {
            for(auto& n:notes)end=std::max(end,n["tick"].get<Tick>()+n["length"].get<Tick>());
            for(auto& c:cc)end=std::max(end,c["tick"].get<Tick>()+1);
            result["tracks"].push_back({{"id",token()},{"name",title},{"trackIndex",ti},{"length",std::max<Tick>(1,end)},{"notes",notes},{"cc",cc}});
        }
        ++ti;
    }
    if(!tempos.contains(0))tempos[0]=120;
    if(!meters.contains(0))meters[0]={4,4};
    for(auto& [at,bpm]:tempos)result["tempo"].push_back({{"tick",at},{"bpm",bpm}});
    Tick before=0,len=PPQ*4;
    for(auto& [at,m]:meters) {
        if((at-before)%len) {
            result["warnings"].push_back("Skipped off-bar time signature at tick "+std::to_string(at));
            continue;
        }
        result["meter"].push_back({{"tick",at},{"beats",m.first},{"unit",m.second}});
        before=at;len=PPQ*4*m.first/m.second;
    }
    return result;
}
std::string writeMidi(const J& p) {
    struct Event {Tick tick;int order;std::string bytes;};
    auto encode=[](std::vector<Event>& v,Tick until) {
        std::stable_sort(v.begin(),v.end(),[](auto& a,auto& b){return std::tie(a.tick,a.order)<std::tie(b.tick,b.order);});
        std::string bytes;Tick prev=0;
        for(auto& e:v){vlq(bytes,e.tick-prev);bytes+=e.bytes;prev=e.tick;}
        vlq(bytes,std::max(prev,until)-prev);bytes.append("\xff\x2f\0",3);
        return bytes;
    };
    std::vector<Event> master;
    for(auto& t:p["tempo"]) {
        std::string msg("\xff\x51\x03",3);be(msg,unsigned(std::llround(60000000.0/t["bpm"].get<double>())),3);
        master.push_back({t["tick"],0,msg});
    }
    for(auto& t:p["meter"]) {
        auto unit=t["unit"].get<unsigned>();int pow=0;while(unit>1){unit>>=1;++pow;}
        master.push_back({t["tick"],1,{char(0xff),0x58,0x04,char(t["beats"].get<int>()),char(pow),24,8}});
    }
    Tick end=endTick(p);
    std::vector<std::string> chunks{encode(master,0)};
    for(auto& t:p["tracks"]) {
        if(t["kind"]!="instrument")continue;
        auto s=sequence(p,t);
        std::vector<Event> ev;
        auto title=str(t,"name");std::string header("\xff\x03",2);vlq(header,title.size());header+=title;
        ev.push_back({0,-2,header});
        for(auto& cc:s.cc)ev.push_back({cc.at,0,{char(0xb0|cc.channel),char(cc.cc),char(cc.value)}});
        for(auto& n:s.notes) {
            ev.push_back({n.at,2,{char(0x90|n.channel),char(n.key),char(n.velocity)}});
            ev.push_back({n.at+n.len,1,{char(0x80|n.channel),char(n.key),0}});
        }
        chunks.push_back(encode(ev,end));
    }
    std::string out,header;be(header,1,2);be(header,unsigned(chunks.size()),2);be(header,PPQ,2);midiChunk(out,"MThd",header);
    for(auto& c:chunks)midiChunk(out,"MTrk",c);
    return out;
}
}
