#pragma once
#include "core.hpp"
namespace te {
std::string keyswitchSkill();
J resolveKeyswitch(const J&,const J&);
J ocrPdf(const fs::path&,int,int);
}
