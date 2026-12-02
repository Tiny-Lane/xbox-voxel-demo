#pragma once
// Cooperative title/diagnostic hook ABI. Kept independent of the GDK headers
// so the same game source builds with and without the PC host.
struct DemoHookConfig {
    uint32_t size;
    uint32_t width,height;
    void* (__cdecl* allocateDisplay)(size_t);
};
using DemoHookBeginFn=int (__cdecl*)(const DemoHookConfig*);
using DemoHookFinishFn=void (__cdecl*)();
using DemoHookStreamingFn=int (__cdecl*)(uint64_t,uint64_t,uint64_t,const uint64_t*);
#ifdef DEMO_XBOX
#include <bit>
struct DemoHookSession {
    HMODULE mod=nullptr;
    DemoHookFinishFn finish=nullptr;
    DemoHookStreamingFn publish=nullptr;
    static void* __cdecl allocateDisplay(size_t bytes){
        if(!bytes || bytes%65536)return nullptr;
        return XMemVirtualAlloc(nullptr,bytes,MEM_RESERVE|MEM_COMMIT|MEM_64K_PAGES,
                                XMEM_GRAPHICS|XMEM_40BIT_ADDRESS,PAGE_READWRITE);
    }
    void begin(uint32_t w,uint32_t h){
        wchar_t path[1024]{};
        DWORD n=GetEnvironmentVariableW(L"PC_COMPAT_TITLE_HOOKS_DLL",path,1024);
        if(!n)return; // Real console / no host hook.
        if(n>=1024)throw std::runtime_error("hook path");
        mod=LoadLibraryW(path);
        if(!mod)throw std::runtime_error("title hook DLL");
        auto begin=std::bit_cast<DemoHookBeginFn>(GetProcAddress(mod,"DemoHookBegin"));
        finish=std::bit_cast<DemoHookFinishFn>(GetProcAddress(mod,"DemoHookFinish"));
        publish=std::bit_cast<DemoHookStreamingFn>(GetProcAddress(mod,"DemoHookPublishStreaming"));
        DemoHookConfig cfg{sizeof(cfg),w,h,&allocateDisplay};
        if(!begin||!finish||!publish||!begin(&cfg))throw std::runtime_error("title hook begin");
    }
    ~DemoHookSession(){if(finish)finish();if(mod)FreeLibrary(mod);}
};
// A real pair of CPU/GPU alias reservations. Only two pages are populated.
// Lifetime must outlast every resource using the pool and the hook snapshot.
struct DemoStreamingPool {
    static constexpr size_t bytes=64ull*1024*1024;
    static constexpr ULONG_PTR mappedPages=2;
    ULONG_PTR pfns[mappedPages]{};
    bool havePages=false,mappedA=false,mappedB=false;
    void* a=nullptr;void* b=nullptr;
    std::array<uint64_t,bytes/65536> table{};
    void open(DemoHookSession& hook){
        ULONG_PTR n=mappedPages;
        if(!XMemAllocatePhysicalPages(XMEM_GPU_OPTBW_PREF,&n,pfns)||n!=mappedPages)
            throw std::runtime_error("stream pages");
        havePages=true;
        a=XMemVirtualAlloc(nullptr,bytes,MEM_RESERVE|MEM_64K_PAGES,XMEM_CPU|XMEM_MAPPABLE,PAGE_READWRITE);
        b=XMemVirtualAlloc(nullptr,bytes,MEM_RESERVE|MEM_64K_PAGES,XMEM_GRAPHICS|XMEM_MAPPABLE,PAGE_READWRITE|PAGE_GRAPHICS_READWRITE);
        if(!a||!b)throw std::runtime_error("stream reservations");
        mappedA=XMemMapPhysicalPages(a,n,pfns)==a;
        mappedB=XMemMapPhysicalPages(b,n,pfns)==b;
        if(!mappedA||!mappedB)throw std::runtime_error("stream mapping");
        for(size_t i=0;i<n;++i)table[i]=(3ull<<62)|((uint64_t(pfns[i])>>4 & 0x1fffffull)<<20);
        if(!hook.publish||!hook.publish(reinterpret_cast<uint64_t>(a),reinterpret_cast<uint64_t>(b),bytes,table.data()))
            throw std::runtime_error("stream globals");
        std::memset(a,0,n*65536);
        std::puts("STREAM_POOL_OK reserved_bytes=67108864 mapped_pages=2");
    }
    ~DemoStreamingPool(){
        if(mappedB)XMemMapPhysicalPages(b,mappedPages,nullptr);
        if(mappedA)XMemMapPhysicalPages(a,mappedPages,nullptr);
        if(b)VirtualFree(b,0,MEM_RELEASE);
        if(a)VirtualFree(a,0,MEM_RELEASE);
        if(havePages)XMemFreePhysicalPages(mappedPages,pfns);
    }
};
#endif
