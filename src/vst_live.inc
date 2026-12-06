struct LiveBlock {
    int64_t sample=0;
    uint32_t count=0;
    uint32_t jump=0;
    LONG result=0;
    std::array<Frame,PlaybackBlock> signal{};
};
struct LiveLink {
    Handle mapping,request,reply;
    LiveBlock* block=nullptr;
    LiveLink(const std::wstring& key,bool create):
        mapping(create?CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(LiveBlock),(key+L".data").c_str()):
            OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,(key+L".data").c_str())),
        request(create?CreateEventW(nullptr,FALSE,FALSE,(key+L".block").c_str()):
            OpenEventW(SYNCHRONIZE,FALSE,(key+L".block").c_str())),
        reply(create?CreateEventW(nullptr,FALSE,FALSE,(key+L".done").c_str()):
            OpenEventW(EVENT_MODIFY_STATE,FALSE,(key+L".done").c_str())) {
        require(mapping&&request&&reply,"Cannot open VST3 realtime shared memory");
        block=static_cast<LiveBlock*>(MapViewOfFile(mapping.h,FILE_MAP_ALL_ACCESS,0,0,sizeof(LiveBlock)));
        require(block,"Cannot map VST3 realtime buffer");
        if(create)new (block) LiveBlock{};
    }
    ~LiveLink(){if(block)UnmapViewOfFile(block);}
};
