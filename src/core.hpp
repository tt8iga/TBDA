#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "json.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
namespace te {
using J = nlohmann::json;
namespace fs = std::filesystem;
using Tick = int64_t;
constexpr Tick PPQ = 960, MaxTick = PPQ * 4 * 4096;
constexpr int Rate = 48000;
constexpr size_t MaxFrames = Rate * 300;
constexpr double Tau = 2 * std::numbers::pi;
inline J arr() { return J::array(); }
inline J obj() { return J::object(); }
void require(bool, std::string_view);
std::wstring wide(std::string_view);
std::string utf8(std::wstring_view);
fs::path path(std::string_view);
std::string name(const fs::path&);
std::string read(const fs::path&, size_t limit = 128 * 1024 * 1024);
void writeBytes(HANDLE, std::string_view);
void atomicWrite(const fs::path&, const std::function<void(HANDLE)>&);
void atomic(const fs::path&, std::string_view);
void save(const fs::path&, const J&);
std::string token();
fs::path home();
fs::path exe();
void setHomeForTests(const fs::path&);
std::string b64(std::string_view);
std::string unb64(std::string_view);
std::string digest(std::string_view);
std::string timestamp();
bool flag(const J&, const char*, bool = false);
double num(const J&, const char*, double, double, double);
int64_t integer(const J&, const char*, int64_t, int64_t, int64_t);
std::string str(const J&, const char*, std::string = "", size_t = 512);
void fields(const J&, std::initializer_list<const char*>);
J merge(J base, const J& patch);
struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE p):h(p){}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& x) noexcept : h(std::exchange(x.h,nullptr)) {}
    ~Handle(){if (*this) CloseHandle(h);}
    explicit operator bool() const {return h && h != INVALID_HANDLE_VALUE;}
};
}
