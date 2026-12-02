#pragma once
static uint8_t memoryByte(size_t i){return static_cast<uint8_t>((i*37u+(i>>12)*19u+(i>>16)*53u+13u)&255u);}
#ifdef DEMO_XBOX
static XMEM_WORKING_SET_STATISTICS memoryStats(){
    XMEM_WORKING_SET_STATISTICS s{};
    if(!XMemGetWorkingSetStatistics(XMEM_WORKING_SET_TITLE,&s))throw std::runtime_error("XMem statistics");
    return s;
}
#endif
static void probeMemoryAllocation(ID3D12Device* dev){
    // Deliberately straddle 4 KiB, 64 KiB and 2 MiB boundaries.
    for(SIZE_T size:{SIZE_T(4097),SIZE_T(65535),SIZE_T(65537),SIZE_T(2097153)}){
        auto desc=buffer(size);
        auto info=dev->GetResourceAllocationInfo(0,1,&desc);
        auto start=std::chrono::steady_clock::now();
        void* p=nullptr;SIZE_T region=0;long long used=0,released=0;
#ifdef DEMO_XBOX
        const auto before=memoryStats();
        p=XMemVirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT|MEM_64K_PAGES,XMEM_GRAPHICS|XMEM_40BIT_ADDRESS,PAGE_READWRITE);
        if(!p)throw std::runtime_error("allocation probe");
        XMEM_BASIC_INFORMATION mbi{};if(!XMemVirtualQuery(GetCurrentProcess(),p,&mbi)){VirtualFree(p,0,MEM_RELEASE);throw std::runtime_error("allocation query");}
        region=mbi.RegionSize;
#else
        p=VirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
        if(!p)throw std::runtime_error("allocation probe");
        MEMORY_BASIC_INFORMATION mbi{};if(!VirtualQuery(p,&mbi,sizeof(mbi))){VirtualFree(p,0,MEM_RELEASE);throw std::runtime_error("allocation query");}
        region=mbi.RegionSize;
#endif
        double allocMs=ms(start);
        auto* bytes=static_cast<uint8_t*>(p);for(size_t i=0;i<size;++i)bytes[i]=memoryByte(i);
        size_t bad=0;for(size_t i=0;i<size;++i)bad+=bytes[i]!=memoryByte(i);
#ifdef DEMO_XBOX
        const auto live=memoryStats();used=static_cast<long long>(live.GameUsed)-static_cast<long long>(before.GameUsed);
#endif
        if(!VirtualFree(p,0,MEM_RELEASE))throw std::runtime_error("allocation free");
#ifdef DEMO_XBOX
        released=static_cast<long long>(memoryStats().GameUsed)-static_cast<long long>(before.GameUsed);
#endif
        std::printf("MEM_ALLOC requested=%zu virtual_region=%zu d3d_alloc=%llu alignment=%llu xmem_delta=%lld xmem_after_free_delta=%lld ms=%.3f errors=%zu\n",size,region,static_cast<unsigned long long>(info.SizeInBytes),static_cast<unsigned long long>(info.Alignment),used,released,allocMs,bad);
        if(bad)throw std::runtime_error("allocation data");
    }
#ifdef DEMO_XBOX
    // The same physical pages mapped at two CPU-visible addresses.
    constexpr ULONG_PTR n=2;ULONG_PTR count=n,pfns[n]{};
    const auto before=memoryStats();
    if(!XMemAllocatePhysicalPages(XMEM_GPU_OPTBW_PREF,&count,pfns)||count!=n)throw std::runtime_error("alias physical allocation");
    struct Pages {ULONG_PTR* p;~Pages(){XMemFreePhysicalPages(2,p);}} pages{pfns};
    struct View {void* p=nullptr;~View(){if(p){XMemMapPhysicalPages(p,2,nullptr);VirtualFree(p,0,MEM_RELEASE);}}} a,b;
    a.p=XMemVirtualAlloc(nullptr,n*65536,MEM_RESERVE|MEM_64K_PAGES,XMEM_CPU|XMEM_MAPPABLE,PAGE_READWRITE);
    b.p=XMemVirtualAlloc(nullptr,n*65536,MEM_RESERVE|MEM_64K_PAGES,XMEM_CPU|XMEM_MAPPABLE,PAGE_READWRITE);
    if(!a.p||!b.p||XMemMapPhysicalPages(a.p,n,pfns)!=a.p||XMemMapPhysicalPages(b.p,n,pfns)!=b.p)throw std::runtime_error("alias mapping");
    auto* x=static_cast<uint8_t*>(a.p);auto* y=static_cast<uint8_t*>(b.p);
    for(size_t i=0;i<n*65536;++i)x[i]=memoryByte(i);
    size_t bad=0;for(size_t i=0;i<n*65536;++i)bad+=y[i]!=memoryByte(i);
    for(size_t i=65520;i<65552;++i)y[i]^=0xff;
    for(size_t i=65520;i<65552;++i)bad+=x[i]!=static_cast<uint8_t>(memoryByte(i)^0xff);
    const auto live=memoryStats();
    std::printf("MEM_ALIAS bytes=%zu views=2 physical_pages=%u xmem_delta=%lld cross_page_errors=%zu\n",size_t(n)*65536,live.GameAllocatedPhysicalPageCount-before.GameAllocatedPhysicalPageCount,static_cast<long long>(live.GameUsed)-static_cast<long long>(before.GameUsed),bad);
    if(bad)throw std::runtime_error("alias data");
#endif
}
