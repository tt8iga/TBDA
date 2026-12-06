#include "engine.hpp"
#include "keyswitch.hpp"
#include "storage.hpp"
#include <iostream>
#include <iomanip>
using namespace te;
namespace {
void check(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
J call(Engine& engine,const char* name,J a=obj()) {
    auto r=engine.call(name,a,"test");
    if(r.contains("error"))throw std::runtime_error(str(r,"error"));
    return r.at("value");
}
std::string simplePdf() {
    std::string layout="BT /F1 21 Tf 50 680 Td (Orchestra Instrument Reference) Tj 0 -40 Td (Keyswitch Legato: MIDI note 24) Tj ET\n";
    std::vector<std::string> objects{
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>",
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        "<< /Length "+std::to_string(layout.size())+" >>\nstream\n"+layout+"endstream"
    };
    std::string pdf="%PDF-1.4\n";std::vector<size_t> offsets;int index=1;
    for(auto& x:objects) {offsets.push_back(pdf.size());pdf+=std::to_string(index++)+" 0 obj\n"+x+"\nendobj\n";}
    auto xref=pdf.size();pdf+="xref\n0 6\n0000000000 65535 f \n";
    for(auto offset:offsets){std::ostringstream s;s<<std::setfill('0')<<std::setw(10)<<offset<<" 00000 n \n";pdf+=s.str();}
    return pdf+"trailer\n<< /Root 1 0 R /Size 6 >>\nstartxref\n"+std::to_string(xref)+"\n%%EOF\n";
}
}
int main(int argc,char** argv) {
    try {
        check(argc==2,"Test directory required");
        auto root=fs::absolute(path(argv[1]))/wide("core-"+token());
        setHomeForTests(root);
        Engine engine;
        auto project=demo();
        const auto encoded=packDocument(project);
        check(encoded.starts_with("TBDA")&&unpackDocument(encoded)==project,"Compressed TBDA roundtrip");
        check(encoded.size()<project.dump(2).size(),"Session compresses below JSON size");
        auto corrupted=encoded;corrupted[20]=corrupted[20]=='a'?'b':'a';
        bool rejected=false;try{unpackDocument(corrupted);}catch(const std::exception&){rejected=true;}
        check(rejected,"Corrupted TBDA checksum is rejected");
        auto legacy=project;legacy["format"]="tessera.session";legacy["version"]=1;
        auto legacyFile=root/L"Legacy.tessera";save(legacyFile,legacy);
        check(openProject(legacyFile)==project&&projectDestination(legacyFile).extension()==L".tbda","Tessera migration");
        auto midi=writeMidi(project);auto round=readMidi(midi);
        check(round["tracks"].size()==5,"MIDI musical tracks");
        check(b64(midi).size()>10&&unb64(b64(midi))==midi,"Base64 roundtrip");
        auto a=render(project,0,PPQ*4,0,true);
        auto a2=render(project,0,PPQ*4,0,false);
        check(wav(a.mix)==wav(a2.mix),"Deterministic stereo rendering");
        check(a2.reusedTracks==5&&a2.renderedTracks==0,"Warm cache reuses all instrument tracks");
        auto changed=project;changed["tracks"][0]["gain"]=-5;
        auto cached=render(changed,0,PPQ*4,0);
        check(cached.reusedTracks==5&&cached.renderedTracks==0,"Fader edit reuses pre-fader audio");
        changed["tracks"][0]["patch"]["gain"]=0.5;
        auto delta=render(changed,0,PPQ*4,0);
        check(delta.reusedTracks==4&&delta.renderedTracks==1,"Patch edit renders only the changed track");
        auto digital=root/L"Offline.wav";writePcm24(digital,a.mix);
        auto wave=read(digital);
        check(wave.starts_with("RIFF")&&wave.size()==44+6*a.mix.size(),"Streaming PCM24 container");
        check(a.stems.size()==6,"All stems included");
        auto features=analyse(a.mix,8);
        check(features["melDb"].size()==8&&features["melDb"][0].size()==40,"Mel matrix dimensions");
        check(features["chroma"][0].size()==12&&features["mfcc"][0].size()==13,"Feature vector dimensions");
        check(features["peak"].get<double>()>0.01&&features["peak"].get<double>()<1,"Demo headroom");
        check(features["lufsIntegrated"].is_number(),"LUFS gating");
        auto silent=analyse(Audio(Rate),3);
        check(silent["lufsIntegrated"].is_null()&&silent["rms"]==0,"Silence");
        auto isolated=project;isolated["tracks"][0]["solo"]=true;
        auto b=render(isolated,0,PPQ,0,true);
        check(analyse(b.stems.at(str(isolated["tracks"][1],"id")),1)["peak"]==0,"Solo routing");
        for(auto mode:{"subtractive","additive","fm","wavetable","noise","modal"}) {
            auto q=project["tracks"][0];q["patch"]=patch({{"mode",mode}});
            Sequence seq;seq.notes.push_back({0,PPQ,60,100,0});
            auto signal=synth(q,seq,Clock(project),4096);
            check(analyse(signal,1)["peak"].get<double>()>0.0001,"Synth mode must generate audio");
        }
        call(engine,"session_new",{{"title","Automated session"}});
        auto track=call(engine,"track_add",{{"name","Keys"}})["track"];
        auto src=call(engine,"source_create",{{"length",PPQ*8},{"notes",{{{"tick",PPQ*3},{"length",PPQ*3},{"key",60},{"velocity",80}}}},
            {"cc",{{{"tick",0},{"cc",1},{"value",30}}}}})["source"];
        auto clip=call(engine,"clip_place",{{"source",src},{"track",track},{"bar",1}})["clip"];
        auto before=call(engine,"session_get");
        auto first=call(engine,"clip_midi_get",{{"clip",clip}});
        call(engine,"clip_midi_edit",{{"clip",clip},{"operation","update"},{"index",0},{"expectedSource",src},{"note",{{"key",67}}}});
        auto edited=call(engine,"clip_midi_get",{{"clip",clip}});
        check(edited["notes"][0]["key"]==67&&edited["clip"]["source"]!=src,"Clip-local non-destructive MIDI edit");
        check(lookup(call(engine,"session_get")["sources"],src.get<std::string>())["notes"][0]["key"]==60,"Original MIDI remains intact");
        call(engine,"clip_transform",{{"clip",clip},{"operation","reverse_midi"}});
        auto reverse=call(engine,"clip_midi_get",{{"clip",clip}});
        check(reverse["notes"][0]["tick"]==PPQ*2,"MIDI reverse moves the note end to the reflected start");
        call(engine,"session_undo");call(engine,"session_undo");
        before=call(engine,"session_get");
        check(call(engine,"clip_midi_get",{{"clip",clip}})["clip"]["source"]==src,"Undo restores original source reference");

        auto parts=call(engine,"clip_split_bars",{{"clip",clip}})["clips"];
        check(parts.size()==2,"Clip should split at both bars");
        auto after=call(engine,"session_get");
        check(before["sources"]==after["sources"],"Splitting preserves immutable source");
        check(writeMidi(before)==writeMidi(after),"Split must preserve continuous playback and CC");
        auto invalid=engine.call("session_batch",{{"operations",{
            {{"name","track_add"},{"arguments",{{"name","Rolled back"}}}},
            {{"name","synth_set"},{"arguments",{{"track",track},{"patch",{{"resonance",2}}}}}}
        }}},"test");
        check(invalid.contains("error")&&call(engine,"session_get")==after,"Atomic batch rollback");
        call(engine,"session_undo");check(call(engine,"session_get")["clips"].size()==1,"Undo");
        call(engine,"session_redo");check(call(engine,"session_get")["clips"].size()==2,"Redo");
        call(engine,"settings_set",{{"language","ja"},{"theme","light"}});
        Engine restarted;
        check(flag(call(restarted,"session_status"),"recovered"),"Recovery on restart");
        check(call(restarted,"settings_get")["theme"]=="light","Settings persisted");
        const auto pdf=root/L"manual-test.pdf";atomic(pdf,simplePdf());
        if(std::getenv("TBDA_TEST_OCR")) {
            auto scan=ocrPdf(pdf,1,1);
            auto text=scan["pages"].dump();
            check(scan["total"]==1&&text.find("Keyswitch")!=std::string::npos&&text.find("24")!=std::string::npos,"Native Windows PDF/OCR");
        }
        std::cout<<"Core: format, MIDI, split, undo, recovery, synthesis, mix, delta cache and features passed\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
