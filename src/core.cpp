#include "core.hpp"
#include <bcrypt.h>
#include <wincrypt.h>
#include <iomanip>

namespace te {
void require(bool value, std::string_view msg) { if (!value) throw std::runtime_error(std::string(msg)); }
std::wstring wide(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    require(n > 0, "Invalid UTF-8");
    std::wstring out(n,L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n);
    return out;
}
std::string utf8(std::wstring_view s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    require(n > 0, "Invalid UTF-16");
    std::string out(n,'\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}
fs::path path(std::string_view s) {return fs::path(wide(s));}
std::string name(const fs::path& p) {return utf8(p.native());}
std::string read(const fs::path& p,size_t limit) {
    auto size = fs::file_size(p);
    require(size <= limit, "File exceeds size limit");
    std::string bytes(static_cast<size_t>(size), '\0');
    std::ifstream stream(p,std::ios::binary);
    stream.read(bytes.data(),bytes.size());
    require(bool(stream), "Cannot read "+name(p));
    return bytes;
}
std::string token() {
    std::array<unsigned char,16> data{};
    require(BCryptGenRandom(nullptr,data.data(),ULONG(data.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0,"System RNG unavailable");
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for(auto b:data) {out+=digits[b>>4];out+=digits[b&15];}
    return out;
}
void writeBytes(HANDLE out,std::string_view bytes) {
    while(!bytes.empty()) {
        DWORD written=0,chunk=DWORD(std::min<size_t>(bytes.size(),1024*1024));
        require(WriteFile(out,bytes.data(),chunk,&written,nullptr)&&written>0,"Cannot write output");
        bytes.remove_prefix(written);
    }
}
void atomicWrite(const fs::path& p,const std::function<void(HANDLE)>& output) {
    auto parent = p.parent_path();
    if (!parent.empty()) fs::create_directories(parent);
    auto tmp = p; tmp += L".tmp-"+wide(token());
    try {
        {
            Handle file(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
            require(bool(file), "Cannot create "+name(tmp));
            output(file.h);
            require(FlushFileBuffers(file.h),"Cannot flush "+name(p));
        }
        require(MoveFileExW(tmp.c_str(),p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH),
                "Cannot replace "+name(p));
    } catch (...) {
        DeleteFileW(tmp.c_str());
        throw;
    }
}
void atomic(const fs::path& p,std::string_view bytes) {atomicWrite(p,[&](HANDLE h){writeBytes(h,bytes);});}
void save(const fs::path& p, const J& s) {atomic(p,s.dump(2)+"\n");}
static fs::path testHome;
void setHomeForTests(const fs::path& dir) {testHome=dir;}
fs::path home() {
    if (!testHome.empty()) return testHome;
    std::wstring s(32768,L'\0');
    for(auto key:{L"TBDA_HOME",L"LOCALAPPDATA"}) {
        DWORD len=GetEnvironmentVariableW(key,s.data(),DWORD(s.size()));
        if (len && len<s.size()) return key==std::wstring_view(L"TBDA_HOME") ? fs::path(s.substr(0,len)) : fs::path(s.substr(0,len))/L"TBDA";
    }
    return fs::temp_directory_path()/L"TBDA";
}
fs::path exe() {
    std::wstring s(32768,L'\0');
    DWORD n=GetModuleFileNameW(nullptr,s.data(),DWORD(s.size()));
    require(n>0 && n<s.size(),"Cannot locate executable");
    s.resize(n);return s;
}
std::string b64(std::string_view data) {
    if(data.empty())return {};
    DWORD size = 0;
    require(CryptBinaryToStringA(reinterpret_cast<const BYTE*>(data.data()),DWORD(data.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&size),"Cannot encode Base64");
    std::string out(size,'\0');
    require(CryptBinaryToStringA(reinterpret_cast<const BYTE*>(data.data()),DWORD(data.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,out.data(),&size),"Cannot encode Base64");
    out.resize(size);return out;
}
std::string unb64(std::string_view data) {
    if(data.empty())return {};
    DWORD size=0;
    require(CryptStringToBinaryA(data.data(),DWORD(data.size()),CRYPT_STRING_BASE64|CRYPT_STRING_STRICT,nullptr,&size,nullptr,nullptr),"Invalid Base64");
    std::string out(size,'\0');
    require(CryptStringToBinaryA(data.data(),DWORD(data.size()),CRYPT_STRING_BASE64|CRYPT_STRING_STRICT,reinterpret_cast<BYTE*>(out.data()),&size,nullptr,nullptr),"Invalid Base64");
    out.resize(size);return out;
}
std::string digest(std::string_view bytes) {
    std::array<unsigned char,32> hash{};
    require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
        reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),ULONG(bytes.size()),hash.data(),ULONG(hash.size()))==0,
        "SHA-256 unavailable");
    std::ostringstream out;
    for (auto c:hash) out<<std::hex<<std::setw(2)<<std::setfill('0')<<int(c);
    return out.str();
}
std::string timestamp() {
    SYSTEMTIME s{}; GetSystemTime(&s);
    char buf[40];std::snprintf(buf,sizeof buf,"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",s.wYear,s.wMonth,s.wDay,s.wHour,s.wMinute,s.wSecond,s.wMilliseconds);
    return buf;
}
bool flag(const J& o,const char* key,bool d) {
    if (!o.contains(key)) return d;
    require(o[key].is_boolean(),std::string("Expected boolean: ")+key);
    return o[key].get<bool>();
}
double num(const J& o,const char* k,double d,double low,double high) {
    if (!o.contains(k))return d;
    require(o[k].is_number(),std::string("Expected number: ")+k);
    double v=o[k].get<double>();
    require(std::isfinite(v)&&v>=low&&v<=high,std::string("Out of range: ")+k);
    return v;
}
int64_t integer(const J& o,const char* k,int64_t d,int64_t low,int64_t high) {
    if(!o.contains(k))return d;
    require(o[k].is_number_integer(),std::string("Expected integer: ")+k);
    auto v = num(o,k,double(d),double(low),double(high));
    return int64_t(v);
}
std::string str(const J& o,const char* k,std::string d,size_t max) {
    if(!o.contains(k))return d;
    require(o[k].is_string(),std::string("Expected text: ")+k);
    auto s=o[k].get<std::string>();
    require(s.size()<=max && s.find('\0')==std::string::npos,std::string("Invalid text length: ")+k);
    return s;
}
void fields(const J& o,std::initializer_list<const char*> allowed) {
    require(o.is_object(),"Expected object");
    for(auto& [k,v]:o.items()) require(std::find(allowed.begin(),allowed.end(),k)!=allowed.end(),"Unknown field: "+k);
}
J merge(J base,const J& patch) {
    require(base.is_object()&&patch.is_object(),"Expected object patch");
    for(auto& [key,value]:patch.items()) base[key]=value;
    return base;
}
}
