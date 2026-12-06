#pragma once
#include "core.hpp"
namespace te {
J remote(std::string_view tool,const J& args,std::string_view origin);
int serve();
int mcp();
int cli(const std::vector<std::wstring>&);
int desktop(const std::vector<std::wstring>&);
}
