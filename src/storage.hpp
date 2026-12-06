#pragma once
#include "core.hpp"
namespace te {
std::string packDocument(const J&);
J unpackDocument(std::string_view);
J openProject(const fs::path&);
fs::path projectDestination(fs::path);
}
