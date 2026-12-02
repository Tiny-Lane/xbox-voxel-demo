// Original cooperative diagnostic plugin. No GTA RVAs or binary patches.
#include "common/title_hooks_abi.h"
#include "page_audit_ring.h"
#include "amd_fidelityfx_xbox/ffx_xbox_control.h"
#include <array>
#include <bit>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include "hook_client.h"

namespace {
SRWLOCK logLock=SRWLOCK_INIT;
DemoHookConfig config{};
uint64_t tablePointer=0,cpuBase=0,gpuBase=0,regionBytes=0;
std::array<uint64_t,1024> streamTable{};
std::atomic<uint32_t> streamQueries{0},displayCalls{0};
bool cpuSeen=false,xmemSeen=false;
void log(const char* format,...) noexcept {
    wchar_t path[1024]{};
    DWORD n=GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_HOOK_LOG",path,1024);
    if(!n||n>=1024)return;
    AcquireSRWLockExclusive(&logLock);
    FILE* f=nullptr;
    if(_wfopen_s(&f,path,L"ab")==0 && f){
        LARGE_INTEGER qpc{},freq{};QueryPerformanceCounter(&qpc);QueryPerformanceFrequency(&freq);
        std::fprintf(f,"qpc=%lld freq=%lld ",qpc.QuadPart,freq.QuadPart);
        va_list args;va_start(args,format);std::vfprintf(f,format,args);va_end(args);
        std::fputc('\n',f);std::fclose(f);
    }
    ReleaseSRWLockExclusive(&logLock);
}
void __cdecl InstallCpu(HMODULE title,uint8_t isa,uint8_t mode,int force,int clzero,int mwaitx,int sse4a,
                        const BoxPcXsCpuIsaHostApiV1* host){
    if(!title||!host||host->structSize<sizeof(*host))return;
    cpuSeen=true;
    // Portable source has no validated AMD-only patch sites. Never patch an
    // arbitrary instruction or report an installation that did not happen.
    log("CPU_ISA callback=1 best=%u mode=%u force=%d need_clzero=%d need_mwaitx=%d need_sse4a=%d patches=0",
        unsigned(isa),unsigned(mode),force,clzero,mwaitx,sse4a);
}
void __cdecl InstallXMem(HMODULE title,const BoxPcXsXMemHostApiV1* host){
    if(!title||!host||host->structSize<sizeof(*host))return;
    xmemSeen=true;
    if(host->traceLine)host->traceLine("[XboxVoxelDemo] XMem audit attached");
    log("XBOX_VOXEL_DEMO_HOOK_OK abi=1 host_size=%u",host->structSize);
}
int __cdecl FfxInstall(const BoxPcXsFfxHostApiV1* host){
    if(!host||host->structSize<sizeof(*host))return 0;
    BoxPcXsFfxConfigViewV1 c{};c.structSize=sizeof(c);
    if(host->getConfig)host->getConfig(&c);
    if(config.width&&config.height&&host->recordBootBounds)
        host->recordBootBounds(config.width,config.height,config.width,config.height);
    log("FFX_REGISTER mode=%u quality=%u hook_game=%u selection_patch=0 rt_pool_patch=0",c.mode,c.quality,c.hookGame);
    return 1; // Callback registration, not an FSR dispatch or game patch.
}
void __cdecl FfxUninstall(){log("FFX_UNREGISTER");}
int __cdecl NotInstalled(){return 0;}
int __cdecl FfxQuery(BoxPcXsFfxResGlobalsV1* out){
    if(!out||out->structSize<sizeof(*out)||!config.width||!config.height)return 0;
    *out={sizeof(*out),1,config.width,config.height,config.width,config.height,config.width,config.height};
    log("FFX_RESOLUTION width=%u height=%u",config.width,config.height);
    return 1;
}
int __cdecl FfxWrite(uint32_t w,uint32_t h){
    // Fixed-size render resources; never claim a resize that did not occur.
    const bool same=w==config.width&&h==config.height&&w&&h;
    log("FFX_RESIZE requested=%ux%u accepted=%u",w,h,same?1u:0u);
    return same?1:0;
}
const BoxPcXsFfxTitleHooksV1 ffx{sizeof(ffx),&FfxInstall,&FfxUninstall,&NotInstalled,&NotInstalled,&FfxQuery,&FfxWrite};
int __cdecl QueryStreaming(const uint64_t** table,const uint64_t** cpu,const uint64_t** gpu,const uint64_t** bytes){
    if(!table||!cpu||!gpu||!bytes)return 0;
    // Stable global addresses even when no pool is configured. Bounds stay
    // zero until the title publishes real mapped reservations.
    *table=&tablePointer;*cpu=&cpuBase;*gpu=&gpuBase;*bytes=&regionBytes;
    if(streamQueries.fetch_add(1,std::memory_order_relaxed)==0)
        log("STREAM_QUERY callback=1 published=%u",regionBytes?1u:0u);
    return 1;
}
HRESULT __cdecl ReserveDisplay(SIZE_T bytes,void** out){
    if(!out)return E_POINTER;
    *out=nullptr;displayCalls.fetch_add(1,std::memory_order_relaxed);
    if(!config.allocateDisplay)return E_NOTIMPL;
    if(!bytes||bytes%65536)return E_INVALIDARG;
    *out=config.allocateDisplay(bytes);
    const HRESULT hr=*out?S_OK:E_OUTOFMEMORY;
    log("DISPLAY_RESERVE bytes=%zu hr=%08lX",bytes,static_cast<unsigned long>(hr));
    return hr;
}
const BoxPcXsTitleHooksV1 hooks{kBoxPcXsTitleHooksAbiVersion,sizeof(hooks),"XboxVoxelDemo",
    &InstallCpu,&InstallXMem,&ffx,&QueryStreaming,&ReserveDisplay};

template<class Ring> const Ring* ring(const wchar_t* module,const char* symbol,uint32_t magic,uint32_t capacity){
    HMODULE m=GetModuleHandleW(module);if(!m)return nullptr;
    const auto* r=reinterpret_cast<const Ring*>(GetProcAddress(m,symbol));
    if(!r||r->magic!=magic||r->version!=pc_compat::kPageAuditVersion||r->capacity!=capacity)return nullptr;
    return r;
}
FILE* openArtifact(const wchar_t* suffix){
    wchar_t path[1024]{};DWORD n=GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_HOOK_LOG",path,1024);
    if(!n||n>=1024||n+wcslen(suffix)>=1024)return nullptr;
    wcscat_s(path,suffix);FILE* f=nullptr;
    return _wfopen_s(&f,path,L"wb")==0?f:nullptr;
}
void DumpAudits(){
    // At title shutdown all demo GPU/storage operations have completed.
    // Capture actual published records only, and report overwritten slots.
    if(const auto* r=ring<pc_compat::XMemAuditRing>(L"xmem.dll","g_xmemPageAuditRing",pc_compat::kXMemAuditMagic,pc_compat::kXMemAuditCapacity)){
        uint64_t end=r->writeSeq.load(std::memory_order_acquire),start=end>r->capacity?end-r->capacity:0,valid=0;
        FILE* f=openArtifact(L".xmem.csv");
        if(f)std::fputs("seq,op,va,pfn,extra,tid,aux1,aux2\n",f);
        for(uint64_t i=start;i<end;++i){
            const auto& e=r->entries[i&(r->capacity-1)];if(e.seq!=i+1)continue;++valid;
            if(f)std::fprintf(f,"%llu,%u,%llu,%llu,%llu,%u,%u,%u\n",e.seq,e.op,e.va,e.pfn,e.extra,e.tid,e.aux1,e.aux2);
        }
        if(f)std::fclose(f);
        log("XMEM_AUDIT written=%llu captured=%llu overwritten=%llu invalid=%llu",end,valid,start,end-start-valid);
    }else log("XMEM_AUDIT unavailable=1");
    if(const auto* r=ring<pc_compat::XcrdapiAuditRing>(L"XCRDAPI.dll","g_xcrdapiAuditRing",pc_compat::kXcrdapiAuditMagic,pc_compat::kXcrdapiAuditCapacity)){
        uint64_t end=r->writeSeq.load(std::memory_order_acquire),start=end>r->capacity?end-r->capacity:0,valid=0;
        FILE* f=openArtifact(L".storage.csv");
        if(f)std::fputs("seq,flags,src_bytes,dst_bytes,hr,tid\n",f);
        for(uint64_t i=start;i<end;++i){
            const auto& e=r->entries[i&(r->capacity-1)];if(e.seq!=i+1)continue;++valid;
            if(f)std::fprintf(f,"%llu,%u,%u,%u,%u,%u\n",e.seq,e.flags,e.srcSize,e.dstSize,e.hr,e.tid);
        }
        if(f)std::fclose(f);
        log("STORAGE_AUDIT written=%llu captured=%llu overwritten=%llu invalid=%llu",end,valid,start,end-start-valid);
    }else log("STORAGE_AUDIT unavailable=1");
}
}
extern "C" __declspec(dllexport) const BoxPcXsTitleHooksV1* __cdecl BoxPcXsGetTitleHooksV1(uint32_t version){
    return version==kBoxPcXsTitleHooksAbiVersion?&hooks:nullptr;
}
extern "C" __declspec(dllexport) int __cdecl DemoHookBegin(const DemoHookConfig* cfg){
    if(!cfg||cfg->size!=sizeof(*cfg)||!cfg->width||!cfg->height||!cfg->allocateDisplay)return 0;
    config=*cfg;log("TITLE_BEGIN width=%u height=%u",cfg->width,cfg->height);
    // Query the actual runtime control endpoint, not our own callback directly.
    HMODULE m=LoadLibraryW(L"amd_fidelityfx_loader_xbox.dll");
    if(!m){log("FFX_CONTROL unavailable=1 error=%lu",GetLastError());return 0;}
    using namespace pc_compat::ffx_xbox;
    auto query=std::bit_cast<PfnPcCompatFfxQueryResolutionScale>(GetProcAddress(m,"PcCompatFfxQueryResolutionScale"));
    PcCompatFfxResolutionState state{};state.structSize=sizeof(state);
    const bool ok=query&&query(&state)&&state.globalsValid&&state.renderWidth==cfg->width&&state.renderHeight==cfg->height;
    log("FFX_CONTROL valid=%u render=%ux%u display=%ux%u",ok?1u:0u,state.renderWidth,state.renderHeight,state.displayWidth,state.displayHeight);
    // Keep the module loaded until process exit, as registered hooks are live.
    return ok?1:0;
}
extern "C" __declspec(dllexport) int __cdecl DemoHookPublishStreaming(uint64_t a,uint64_t b,uint64_t bytes,const uint64_t* entries){
    if(!a||!b||a==b||!entries||bytes!=streamTable.size()*65536ull||(a|b)&65535ull||regionBytes)return 0;
    std::memcpy(streamTable.data(),entries,sizeof(streamTable));
    tablePointer=reinterpret_cast<uint64_t>(streamTable.data());cpuBase=a;gpuBase=b;regionBytes=bytes;
    log("STREAM_PUBLISH bytes=%llu pages=%zu",bytes,streamTable.size());return 1;
}
extern "C" __declspec(dllexport) void __cdecl DemoHookFinish(){
    DumpAudits();
    log("TITLE_END cpu=%u xmem=%u stream_queries=%u display_calls=%u",cpuSeen?1u:0u,xmemSeen?1u:0u,streamQueries.load(),displayCalls.load());
}
