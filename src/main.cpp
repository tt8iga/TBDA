#include "transport.hpp"
#include "vst.hpp"
#include <shellapi.h>
#include <iostream>
#include <fcntl.h>
#include <io.h>
namespace {
void standardStreams() {
    if(GetFileType(GetStdHandle(STD_OUTPUT_HANDLE))==FILE_TYPE_UNKNOWN)AttachConsole(ATTACH_PARENT_PROCESS);
    auto redirect=[](DWORD which,int fd,int mode) {
        auto h=GetStdHandle(which);HANDLE copy=nullptr;
        if(h&&h!=INVALID_HANDLE_VALUE&&DuplicateHandle(GetCurrentProcess(),h,GetCurrentProcess(),&copy,0,FALSE,DUPLICATE_SAME_ACCESS)) {
            auto stream=_open_osfhandle(reinterpret_cast<intptr_t>(copy),mode|_O_BINARY);
            if(stream<0){CloseHandle(copy);return;}
            if(stream!=fd){_dup2(stream,fd);_close(stream);}
        }
    };
    redirect(STD_INPUT_HANDLE,0,_O_RDONLY);redirect(STD_OUTPUT_HANDLE,1,_O_WRONLY);redirect(STD_ERROR_HANDLE,2,_O_WRONLY);
    std::cin.clear();std::cout.clear();std::cerr.clear();
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    int count=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&count);
    std::vector<std::wstring> a;
    if(argv){for(int i=1;i<count;++i)a.emplace_back(argv[i]);LocalFree(argv);}
    bool hidden=!a.empty()&&a[0].starts_with(L"--")&&a[0]!=L"--ui-capture";
    try {
        if(!a.empty()) {
            if(a[0]==L"--plugin-worker"&&a.size()==4)return te::pluginWorker(a[1],a[2],a[3]);
            if(a[0]==L"--engine")return te::serve();
            if(a[0]==L"--mcp"){standardStreams();return te::mcp();}
            if(a[0]==L"--cli"){standardStreams();return te::cli({a.begin()+1,a.end()});}
        }
        return te::desktop(a);
    } catch (const std::exception& e) {
        if(hidden){standardStreams();std::cerr<<e.what()<<'\n';}
        else {try{MessageBoxW(nullptr,te::wide(e.what()).c_str(),L"TBDA",MB_OK|MB_ICONERROR);}catch(...){}}
        return 1;
    }
}
