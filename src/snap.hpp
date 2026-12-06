#pragma once
#include "core.hpp"

namespace te {
inline constexpr std::array<Tick,6> SnapGrids{PPQ,PPQ/2,PPQ/3,PPQ/4,PPQ/6,PPQ/8};
inline bool validSnapGrid(Tick value) {
    return std::find(SnapGrids.begin(),SnapGrids.end(),value)!=SnapGrids.end();
}
inline Tick nearestGrid(Tick tick,Tick origin,Tick grid) {
    if(grid<=0)return tick;
    auto delta=tick-origin;
    auto rounding=delta<0?-grid/2:grid/2;
    return origin+(delta+rounding)/grid*grid;
}
}
