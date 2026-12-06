#include "storage.hpp"
#include "project.hpp"
#include <compressapi.h>
#include <cstring>

namespace te {
namespace {
constexpr std::string_view Magic("TBDA\r\n\x1a\n",8);
constexpr size_t Limit=96*1024*1024;
constexpr size_t Header=8+4+8+64;
void little(std::string& dest,uint64_t x,size_t size) {
    for(size_t i=0;i<size;++i)dest+=char((x>>(8*i))&255);
}
uint64_t little(std::string_view src) {
    uint64_t x=0;
    for(size_t i=0;i<src.size();++i)x|=uint64_t(static_cast<unsigned char>(src[i]))<<(8*i);
    return x;
}
struct Codec {
    COMPRESSOR_HANDLE h=nullptr;
    bool decoding;
    explicit Codec(bool decode):decoding(decode) {
        BOOL ok=decode?CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF,nullptr,&h):
            CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF,nullptr,&h);
        require(ok,"Cannot initialize Windows XPRESS Huffman");
    }
    ~Codec(){if(decoding)CloseDecompressor(h);else CloseCompressor(h);}
};
}
std::string packDocument(const J& doc) {
    auto plain=doc.dump(2)+"\n";
    require(plain.size()<=Limit,"Project JSON exceeds the 96 MiB limit");
    Codec codec(false);
    SIZE_T needed=0;
    auto ok=Compress(codec.h,plain.data(),plain.size(),nullptr,0,&needed);
    require(!ok&&GetLastError()==ERROR_INSUFFICIENT_BUFFER&&needed>0&&needed<=2*Limit,"Cannot size the compressed project");
    std::string out(Magic);
    little(out,1,4);little(out,plain.size(),8);out+=digest(plain);out.resize(Header+needed);
    require(Compress(codec.h,plain.data(),plain.size(),out.data()+Header,needed,&needed),"Cannot compress project");
    out.resize(Header+needed);
    return out;
}
J unpackDocument(std::string_view bytes) {
    if(!bytes.starts_with(Magic))return J::parse(bytes);
    require(bytes.size()>Header&&little(bytes.substr(8,4))==1,"Unsupported TBDA container version");
    size_t len=size_t(little(bytes.substr(12,8)));
    require(len>0&&len<=Limit,"Invalid TBDA document size");
    Codec codec(true);
    std::string plain(len,'\0');
    SIZE_T n=0;
    require(Decompress(codec.h,const_cast<char*>(bytes.data()+Header),bytes.size()-Header,plain.data(),len,&n)&&n==len,
        "Cannot decompress TBDA document");
    require(digest(plain)==bytes.substr(20,64),"TBDA document checksum mismatch");
    return J::parse(plain);
}
J openProject(const fs::path& p) {
    auto project=unpackDocument(read(p,128*1024*1024));
    if(project.value("format","")=="tessera.session"&&project.value("version",0)==1) {
        project["format"]="tbda.session";project["version"]=2;
    }
    return validated(std::move(project));
}
fs::path projectDestination(fs::path p) {
    auto ext=p.extension().wstring();
    for(wchar_t& c:ext)c=wchar_t(std::towlower(c));
    if(ext!=L".tbda") {
        if(ext==L".tessera")p.replace_extension(L".tbda");
        else p+=L".tbda";
    }
    return p;
}
}
