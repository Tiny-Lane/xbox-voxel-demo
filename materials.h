#pragma once
#include <fstream>
#include <iterator>
#ifdef DEMO_XBOX
#include <dstorage_xs.h>
#endif

static std::vector<uint8_t> readMaterialFile(const char* path){
    std::ifstream file(path,std::ios::binary);
    if(!file)throw std::runtime_error(path);
    return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}
static std::vector<uint8_t> loadMaterials(){
    std::vector<uint8_t> albedo;
#ifdef DEMO_XBOX
    Obj<IDStorageFactoryX2> factory;check(DStorageGetFactory(OUT(factory)),"DStorageGetFactory");
    DSTORAGE_QUEUE_DESC1 desc{};desc.SourceType=DSTORAGE_REQUEST_SOURCE_MEMORY;
    desc.Capacity=DSTORAGE_MIN_QUEUE_CAPACITY;desc.Priority=DSTORAGE_PRIORITY_REALTIME;
    Obj<IDStorageQueueX2> queue;check(factory->CreateQueue1(&desc,OUT(queue)),"DStorage CreateQueue1");
    Obj<IDStorageStatusArrayX> status;check(factory->CreateStatusArray(6,"Material status",OUT(status)),"DStorage status");
    HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!event)throw std::runtime_error("DStorage event");
#endif
    unsigned slot=0;
    for(unsigned mode:{1u,3u,4u,5u,6u,7u}){
        char path[64];std::snprintf(path,sizeof(path),"materials/bc%u.ref",mode);
        auto ref=readMaterialFile(path);
#ifdef DEMO_XBOX
        std::snprintf(path,sizeof(path),"materials/bc%u.pack",mode);
        auto packed=readMaterialFile(path);std::vector<uint8_t> decoded(ref.size(),0xa5);
        DSTORAGE_REQUEST request{};request.Options.SourceType=DSTORAGE_REQUEST_SOURCE_MEMORY;
        request.Options.BcpackMode=static_cast<DSTORAGE_BCPACK_MODE>(mode);
        request.Source=packed.data();request.SourceSize=static_cast<UINT32>(packed.size());
        request.Destination=decoded.data();request.DestinationSize=static_cast<UINT32>(decoded.size());
        const auto start=std::chrono::steady_clock::now();
        queue->EnqueueRequest(&request);queue->EnqueueStatus(status.get(),slot);queue->EnqueueSetEvent(event);queue->Submit();
        if(WaitForSingleObject(event,10000)!=WAIT_OBJECT_0)throw std::runtime_error("DStorage timeout");
        HRESULT hr=status->GetHResult(slot);size_t mismatches=0;
        for(size_t i=0;i<ref.size();++i)mismatches+=ref[i]!=decoded[i];
        std::printf("BCPACK mode=%u bytes=%zu packed=%zu ms=%.3f hr=%08lX mismatches=%zu\n",mode,ref.size(),packed.size(),ms(start),static_cast<unsigned long>(hr),mismatches);
        if(FAILED(hr)||mismatches)throw std::runtime_error("BCPack mismatch");
        if(mode==1)albedo=std::move(decoded);
#else
        std::printf("BCPACK_REFERENCE mode=%u bytes=%zu\n",mode,ref.size());
        if(mode==1)albedo=std::move(ref);
#endif
        ++slot;
    }
#ifdef DEMO_XBOX
    CloseHandle(event);
#endif
    return albedo;
}
