#include "project.hpp"
namespace te {
J demo() {
    auto p=blank("After the rain");
    p["tempo"][0]["bpm"]=94.0;
    auto add=[&](std::string text,J sound,unsigned color,double gain,double pan) {
        auto t=newTrack(text,"instrument",color);
        t["patch"]=patch(sound);t["gain"]=gain;t["pan"]=pan;
        p["tracks"].push_back(t);
    };
    add("Felt keys",{{"mode","fm"},{"gain",0.38},{"index",0.86},{"ratio",2.0},{"attack",0.012},{"decay",0.46},{"sustain",0.22},{"release",0.46},
        {"matrix",{{{"source","envelope"},{"target","index"},{"amount",0.08}}}}},0,-9,-0.13);
    add("Glass canopy",{{"mode","wavetable"},{"gain",0.28},{"attack",0.48},{"release",0.9},{"cutoff",3400},{"decay",1.8},{"sustain",0.83},{"lfo",{{"hz",0.21},{"wave","sine"}}},
        {"matrix",{{{"source","lfo"},{"target","morph"},{"amount",0.3}},{{"source","lfo"},{"target","pan"},{"amount",0.21}}}}},1,-16,0.19);
    add("Low current",{{"mode","subtractive"},{"wave","triangle"},{"gain",0.55},{"attack",0.027},{"release",0.18},{"cutoff",2300},{"decay",0.28},{"sustain",0.52}},2,-10,0);
    add("Porcelain ticks",{{"mode","modal"},{"gain",0.29},{"attack",0.002},{"release",0.16},{"decay",0.08},{"sustain",0.1},{"modes",
        {{{"ratio",1},{"gain",0.47},{"decay",0.13}},{{"ratio",2.76},{"gain",0.38},{"decay",0.044}},{{"ratio",5.4},{"gain",0.16},{"decay",0.020}}}}},3,-18,0.24);
    add("Rain air",{{"mode","noise"},{"gain",0.30},{"attack",0.82},{"release",1.5},{"noiseColor",0.78},{"cutoff",2300},{"sfx",true},{"sweep",-17.0}},4,-20,-0.1);
    auto ambience= newTrack("Atmosphere","bus",5);ambience["gain"]=-3;
    auto bus=str(ambience,"id");p["tracks"].push_back(ambience);
    p["tracks"][1]["sends"].push_back({{"bus",bus},{"gain",-16},{"pre",false}});
    p["tracks"][4]["output"]=bus;
    p["tracks"][1]["automation"].push_back({{"target","cutoff"},{"points",
        {{{"tick",0},{"value",1700}},{{"tick",8*PPQ*4},{"value",4200}},{{"tick",15*PPQ*4},{"value",2100}}}}});
    int chords[4][4]={{60,63,67,74},{56,60,63,67},{63,67,70,77},{58,62,65,72}};
    int roots[]={36,32,39,34};
    auto region=[&](int tr,int first,int bars,std::string label,int style) {
        auto id=token();Tick len=bars*4*PPQ;
        J notes=arr();
        auto n=[&](Tick at,Tick l,int k,int v){notes.push_back({{"tick",at},{"length",std::min(l,len-at)},{"key",k},{"velocity",v},{"channel",0}});};
        if(tr==4)n(0,len,52,71);
        for(int b=0;b<bars && tr<4;++b) {
            int h=(first+b)%4;Tick at=b*4*PPQ;
            if(tr==0) {
                constexpr int pick[]={0,2,1,3,2,1,3,2};
                for(int i=0;i<8;++i) {
                    int k=chords[h][pick[(i+(style%3))%8]];
                    if(style==2&&i==6)k+=12;
                    n(at+i*480, i%3==0?900:550,k, i%4==0?94:71+(i*5)%17);
                }
            }
            if(tr==1)for(int i=0;i<4;++i)n(at+i*27,PPQ*4-i*27-80,chords[h][i]-(i==0?12:0),60+i*4);
            if(tr==2) {n(at,PPQ*2+240,roots[h],93);n(at+PPQ*3,740,roots[h]+(style==2?12:7),74);}
            if(tr==3)for(int i:{1,3,4,7})if(style||i!=4)n(at+i*480,100,81+(i*3+h)%11,55+(i*7)%26);
        }
        p["sources"].push_back({{"id",id},{"name",label},{"length",len},{"notes",notes},{"cc",arr()},{"sfx",tr==4}});
        p["clips"].push_back({{"id",token()},{"source",id},{"track",p["tracks"][tr]["id"]},{"tick",first*4*PPQ},
            {"offset",0},{"length",len},{"name",label},{"transpose",0},{"velocity",1.0}});
    };
    region(0,0,4,"First light",0);region(0,4,4,"Felt motif",1);region(0,8,4,"Higher water",2);region(0,12,4,"Return",0);
    region(1,0,4,"Soft horizon",0);region(1,4,8,"Open canopy",1);region(1,12,4,"Distant glass",0);
    region(2,2,2,"Undertow",0);region(2,4,4,"Pulse A",0);region(2,8,4,"Pulse B",2);region(2,12,4,"Pulse A",0);
    region(3,4,4,"Porcelain",0);region(3,8,4,"Brush pattern",1);region(3,12,2,"Last drops",1);
    region(4,0,3,"Rain bed",0);region(4,8,2,"Air swell",0);region(4,13,3,"Rain out",0);
    return validated(p);
}
}
