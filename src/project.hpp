#pragma once
#include "core.hpp"
namespace te {
J blank(std::string title="Untitled session");
J demo();
J patch(const J& input);
J newTrack(std::string title, std::string kind, unsigned color);
J validated(J project);
J& lookup(J& array, std::string_view id);
const J& lookup(const J& array, std::string_view id);
class Clock {
    struct Tempo {Tick tick;double bpm,seconds;};
    struct Meter {Tick tick;Tick length;int bar,beats,unit;};
    std::vector<Tempo> tempos;
    std::vector<Meter> meters;
public:
    explicit Clock(const J&);
    double seconds(Tick) const;
    Tick tick(double) const;
    Tick bar(int) const;
    int barAt(Tick) const;
    double bpm(Tick) const;
    int beats(Tick) const;
    int unit(Tick) const;
};
Tick endTick(const J&);
struct Sequence {
    struct Note {Tick at,len;int key,velocity,channel;};
    struct CC {Tick at;int channel,cc,value;};
    std::vector<Note> notes;
    std::vector<CC> cc;
};
Sequence sequence(const J&,const J&);
double automation(const J& lanes, std::string_view target, Tick tick, double baseline);
J readMidi(std::string_view);
std::string writeMidi(const J&);
}
