#include <windows.h>
#ifdef DEMO_XBOX
#include <d3d12_xs.h>
#include <xmem.h>
#include <xg_xs.h>
#include <XGameRuntime.h>
#else
#include <d3d12.h>
#include <dxgi1_4.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
#include <array>
#include <algorithm>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <thread>
#include <utility>
#include "vs.h"
#include "ps.h"
#include "cs.h"
#include "pshdr.h"
#include "vsresolve.h"
#include "psresolve.h"
#include "bvh.h"

template<class T> struct Obj {
    T* p=nullptr;
    ~Obj(){ if(p) p->Release(); }
    T* operator->() const {return p;}
    T* get() const {return p;}
    void** out(){return reinterpret_cast<void**>(&p);}
    Obj()=default;
    Obj(const Obj&)=delete;
    Obj& operator=(const Obj&)=delete;
    Obj(Obj&& other) noexcept:p(other.p){other.p=nullptr;}
    Obj& operator=(Obj&& other) noexcept{if(this!=&other){if(p)p->Release();p=other.p;other.p=nullptr;}return *this;}
};
#undef OUT
#define OUT(o) __uuidof(*((o).p)), (o).out()
static void check(HRESULT hr,const char* step) {
    if(FAILED(hr)){std::fprintf(stderr,"FAIL %s HRESULT=0x%08lX\n",step,static_cast<unsigned long>(hr));throw std::runtime_error(step);}
}
static constexpr UINT W=960,H=540;
struct Block {float x,y,z,mat;};
static std::vector<Block> world() {
    std::vector<Block> b;
    auto add=[&](int x,int y,int z,int m){b.push_back({float(x),float(y),float(z),float(m)});};
    for(int z=-12;z<12;++z) for(int x=-12;x<12;++x){
        const int h=static_cast<int>(2.0+1.5*std::sin(x*.33)+1.3*std::cos(z*.37));
        for(int y=-1;y<=h;++y) add(x,y,z,y==h?(h<1?5:0):(y<0?2:1));
        unsigned hash=static_cast<unsigned>(x+13)*73856093u ^ static_cast<unsigned>(z+13)*19349663u;
        if(h>1 && hash%43==0){
            for(int y=1;y<=3;++y) add(x,h+y,z,3);
            for(int dz=-1;dz<=1;++dz) for(int dx=-1;dx<=1;++dx)
                for(int dy=0;dy<2;++dy) add(x+dx,h+4+dy,z+dz,4);
        }
    }
    return b;
}
static D3D12_RESOURCE_DESC buffer(UINT64 n,D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE){
    D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=n;d.Height=1;d.DepthOrArraySize=1;d.MipLevels=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=flags;return d;
}
static D3D12_RESOURCE_DESC texture(UINT w,UINT h,DXGI_FORMAT fmt,D3D12_RESOURCE_FLAGS flags,UINT16 mips=1){
    D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;d.DepthOrArraySize=1;d.MipLevels=mips;d.Format=fmt;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;d.Flags=flags;return d;
}
static void resource(ID3D12Device* dev,Obj<ID3D12Resource>& o,D3D12_RESOURCE_DESC desc,D3D12_HEAP_TYPE type,D3D12_RESOURCE_STATES state,const char* label){
    D3D12_HEAP_PROPERTIES hp{};hp.Type=type;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    check(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,OUT(o)),label);
}
static void transition(ID3D12GraphicsCommandList* l,ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b,UINT sub=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES){
    D3D12_RESOURCE_BARRIER v{};v.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;v.Transition={r,sub,a,b};l->ResourceBarrier(1,&v);
}
static bool envFlagEnabled(const wchar_t* name){
    wchar_t value[4]{};
    return GetEnvironmentVariableW(name,value,4)==1 && value[0]==L'1';
}
struct DemoWindow {
    HWND hwnd=nullptr;
    const wchar_t* className=nullptr;
    void open(const wchar_t* title){
        className=L"XboxVoxelDemoWnd";
        WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=className;
        RegisterClassW(&wc);
        RECT rc{0,0,static_cast<LONG>(W),static_cast<LONG>(H)};
        AdjustWindowRect(&rc,WS_OVERLAPPEDWINDOW,FALSE);
        hwnd=CreateWindowExW(0,className,title,WS_OVERLAPPEDWINDOW|WS_VISIBLE,
            CW_USEDEFAULT,CW_USEDEFAULT,rc.right-rc.left,rc.bottom-rc.top,nullptr,nullptr,wc.hInstance,nullptr);
        if(!hwnd)throw std::runtime_error("CreateWindowExW");
        ShowWindow(hwnd,SW_SHOWNORMAL);
        pumpMessages();
    }
    void pumpMessages() const {
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    }
    ~DemoWindow(){
        if(hwnd)DestroyWindow(hwnd);
        if(className)UnregisterClassW(className,GetModuleHandleW(nullptr));
    }
};
#ifndef DEMO_XBOX
struct PcPresenter {
    Obj<IDXGIFactory4> factory;
    Obj<IDXGISwapChain3> swapChain;
    Obj<ID3D12Resource> buffers[2];
    void open(ID3D12CommandQueue* queue,HWND hwnd){
        check(CreateDXGIFactory1(OUT(factory)),"CreateDXGIFactory1");
        DXGI_SWAP_CHAIN_DESC1 sd{};sd.Width=W;sd.Height=H;sd.Format=DXGI_FORMAT_R8G8B8A8_UNORM;sd.SampleDesc.Count=1;
        sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sd.BufferCount=2;sd.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        Obj<IDXGISwapChain1> sc1;
        check(factory->CreateSwapChainForHwnd(queue,hwnd,&sd,nullptr,nullptr,&sc1.p),"CreateSwapChainForHwnd");
        check(sc1->QueryInterface(OUT(swapChain)),"QueryInterface IDXGISwapChain3");
        for(UINT i=0;i<2;++i)check(swapChain->GetBuffer(i,OUT(buffers[i])),"SwapChain GetBuffer");
    }
};
#endif
static void saveBmp(const char* path,const uint8_t* data,UINT pitch){
    FILE* f=nullptr;if(fopen_s(&f,path,"wb")||!f)throw std::runtime_error("open BMP");
    // Portable BMP headers, no GDI dependency on the Xbox target.
    std::array<uint8_t,54> header{};header[0]='B';header[1]='M';
    auto put32=[&](size_t off,uint32_t val){std::memcpy(header.data()+off,&val,4);};
    put32(2,54+W*H*4);put32(10,54);put32(14,40);put32(18,W);put32(22,static_cast<uint32_t>(-static_cast<int32_t>(H)));
    header[26]=1;header[28]=32;put32(34,W*H*4);
    fwrite(header.data(),1,header.size(),f);
    std::vector<uint8_t> line(W*4);
    for(UINT y=0;y<H;++y){for(UINT x=0;x<W;++x){auto* s=data+y*pitch+x*4;auto* d=line.data()+x*4;d[0]=s[2];d[1]=s[1];d[2]=s[0];d[3]=255;}fwrite(line.data(),1,line.size(),f);}
    fclose(f);
}
static double ms(std::chrono::steady_clock::time_point a){return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-a).count();}
#include "materials.h"
#include "memory_probe.h"
#include "hook_client.h"
#include "workload.h"
#include "stress_passes.h"
#include "performance_abi.h"
#ifdef DEMO_XBOX
// Native SDK entry points; exercises the same DLL and title-hook loading path
// as a Scarlett title, without requiring external game data.
struct TestUser {
    XUserHandle user=nullptr;
    bool initialized=false;
    void open(){
        check(XGameRuntimeInitialize(),"XGameRuntimeInitialize");initialized=true;
        XAsyncBlock async{};
        check(XUserAddAsync(XUserAddOptions::AddDefaultUserSilently,&async),"XUserAddAsync");
        check(XAsyncGetStatus(&async,true),"XUserAdd completion");
        check(XUserAddResult(&async,&user),"XUserAddResult");
        uint64_t id=0; XUserState state{}; char tag[XUserGamertagComponentClassicMaxBytes]{};
        check(XUserGetId(user,&id),"XUserGetId");
        check(XUserGetState(user,&state),"XUserGetState");
        check(XUserGetGamertag(user,XUserGamertagComponent::Classic,sizeof(tag),tag,nullptr),"XUserGetGamertag");
        if(!id || state!=XUserState::SignedIn || !tag[0])throw std::runtime_error("invalid local user");
        // Do not log account identifiers or gamertags.
        std::puts("XUSER_OK local signed-in user");
    }
    ~TestUser(){if(user)XUserCloseHandle(user);if(initialized)XGameRuntimeUninitialize();}
};
struct XboxMemory {
    void* p=nullptr;
    XboxMemory()=default;
    XboxMemory(const XboxMemory&)=delete;
    XboxMemory& operator=(const XboxMemory&)=delete;
    XboxMemory(XboxMemory&& other) noexcept : p(other.p){other.p=nullptr;}
    XboxMemory& operator=(XboxMemory&& other) noexcept {
        if(this!=&other){reset();p=other.p;other.p=nullptr;}
        return *this;
    }
    void reset() noexcept {if(p){VirtualFree(p,0,MEM_RELEASE);p=nullptr;}}
    void allocate(SIZE_T size){
        reset();
        p=XMemVirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT|MEM_64K_PAGES,
                           XMEM_GRAPHICS|XMEM_40BIT_ADDRESS,PAGE_READWRITE);
        if(!p)throw std::runtime_error("XMem allocation");
        std::memset(p,0,size);
    }
    ~XboxMemory(){reset();}
};
static bool probeApi(const wchar_t* name) {
    wchar_t value[48]{};
    GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_API_PROBE",value,48);
    return wcscmp(value,name)==0;
}
static bool useExplicitUmaTransition(){
    return envFlagEnabled(L"XBOX_VOXEL_DEMO_UMA_COMMON");
}
static void probeXboxMemory() {
    constexpr SIZE_T size=65536;
    void* p=XMemVirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT|MEM_64K_PAGES,
                             XMEM_GRAPHICS|XMEM_40BIT_ADDRESS,PAGE_READWRITE);
    if(!p) throw std::runtime_error("XMemVirtualAlloc");
    XMEM_BASIC_INFORMATION info{};
    const bool valid=XMemVirtualQuery(GetCurrentProcess(),p,&info) &&
        info.State==MEM_COMMIT && info.RegionSize>=size;
    std::memset(p,0x3c,size);
    const bool freed=VirtualFree(p,0,MEM_RELEASE)!=FALSE;
    if(!valid || !freed) throw std::runtime_error("XMem query/free");
    std::puts("XMEM_OK");
    XG_RESOURCE_DESC desc{};
    desc.Dimension=XG_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width=128;desc.Height=64;desc.DepthOrArraySize=1;desc.MipLevels=4;
    desc.Format=XG_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;
    desc.Layout=XG_TEXTURE_LAYOUT_SWIZZLE_MODE_64KB_S;
    XGTextureAddressComputer* computer=nullptr;
    check(XGCreateTextureComputer(&desc,&computer),"XG texture computer");
    XG_RESOURCE_LAYOUT layout{};
    const HRESULT hr=computer->GetResourceLayout(&layout);
    computer->Release();
    check(hr,"XG resource layout");
    if(layout.MipLevels!=4 || !layout.SizeBytes || !layout.BaseAlignmentBytes)
        throw std::runtime_error("XG invalid layout");
    std::printf("XG_OK bytes=%llu alignment=%llu mips=%u\n",
        static_cast<unsigned long long>(layout.SizeBytes),
        static_cast<unsigned long long>(layout.BaseAlignmentBytes),layout.MipLevels);
}
#endif
#include "cluster_workload.h"

static int run(unsigned frames,unsigned workload) {
    WorkloadMode mode;mode.read();
    const bool presentMode=envFlagEnabled(L"XBOX_VOXEL_DEMO_PRESENT");
#ifdef DEMO_XBOX
    DemoHookSession hooks;
    DemoStreamingPool streamPool;
    probeXboxMemory();
    hooks.begin(W,H);
    const bool streamEnabled=envFlagEnabled(L"XBOX_VOXEL_DEMO_STREAMING");
    if(streamEnabled && !mode.umaBuffer)throw std::runtime_error("streaming requires UMA buffer mode");
    if(streamEnabled)streamPool.open(hooks);
    TestUser testUser;testUser.open();
#endif
    auto start=std::chrono::steady_clock::now();
    Obj<ID3D12Device> dev;
#ifndef DEMO_XBOX
    const bool d3dDebug=envFlagEnabled(L"XBOX_VOXEL_DEMO_D3D_DEBUG");
    Obj<ID3D12Debug> debugController;
    Obj<ID3D12InfoQueue> infoQueue;
    if(d3dDebug){
        check(D3D12GetDebugInterface(OUT(debugController)),"D3D12GetDebugInterface");
        debugController->EnableDebugLayer();
    }
#endif
#ifdef DEMO_XBOX
    D3D12XBOX_CREATE_DEVICE_PARAMETERS dp{};dp.Version=D3D12_SDK_VERSION;dp.GraphicsCommandQueueRingSizeBytes=D3D12XBOX_DEFAULT_SIZE_BYTES;dp.GraphicsScratchMemorySizeBytes=D3D12XBOX_DEFAULT_SIZE_BYTES;dp.ComputeScratchMemorySizeBytes=D3D12XBOX_DEFAULT_SIZE_BYTES;dp.DisableDXR=TRUE;
    // Request the GDKX Device11 interface, the Scarlett ABI selected by the
    // compatibility layer. First test the documented SDK default sentinel.
    HRESULT dh=D3D12XboxCreateDevice(nullptr,&dp,__uuidof(ID3D12Device11),dev.out());
    std::printf("XBOX_DEFAULT_DEVICE hr=0x%08lX version=0x%08X\n",static_cast<unsigned long>(dh),dp.Version);std::fflush(stdout);
    if(probeApi(L"default-device"))check(dh,"SDK default device sizes");
    if(FAILED(dh)){
        dp.GraphicsCommandQueueRingSizeBytes=4u*1024u*1024u;
        dp.GraphicsScratchMemorySizeBytes=16u*1024u*1024u;
        dp.ComputeScratchMemorySizeBytes=16u*1024u*1024u;
        check(D3D12XboxCreateDevice(nullptr,&dp,__uuidof(ID3D12Device11),dev.out()),"Xbox device explicit sizes");
    }
#else
    check(D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_11_0,OUT(dev)),"PC device");
    if(d3dDebug && SUCCEEDED(dev->QueryInterface(OUT(infoQueue)))){
        infoQueue->SetMuteDebugOutput(FALSE);
    }
#endif
    probeMemoryAllocation(dev.get());
#ifdef DEMO_XBOX
    if(envFlagEnabled(L"XBOX_VOXEL_DEMO_DISPLAY")){
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12XBOX_RESOURCE_DESC dd{};
        dd.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;dd.Width=W;dd.Height=H;dd.DepthOrArraySize=1;dd.MipLevels=1;
        dd.Format=DXGI_FORMAT_R8G8B8A8_UNORM;dd.SampleDesc.Count=1;dd.Layout=D3D12XBOX_TEXTURE_LAYOUT_SWIZZLE_MODE_64KB_D;dd.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        Obj<ID3D12Resource> display;
        const HRESULT hr=dev->CreateCommittedResourceX(&hp,D3D12_HEAP_FLAG_ALLOW_DISPLAY,&dd,D3D12_RESOURCE_STATE_COMMON,nullptr,OUT(display));
        std::printf("DISPLAY_PROBE hr=%08lX\n",static_cast<unsigned long>(hr));check(hr,"display resource");
    }
#endif
    // Keep the foreground window alive until after the command queue/swapchain tear down.
    DemoWindow demoWindow;
    if(presentMode){
#ifdef DEMO_XBOX
        demoWindow.open(L"Xbox Voxel Demo (Xbox)");
#else
        demoWindow.open(L"Xbox Voxel Demo (PC)");
#endif
    }
    Obj<ID3D12CommandQueue> q;D3D12_COMMAND_QUEUE_DESC qd{};qd.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;check(dev->CreateCommandQueue(&qd,OUT(q)),"queue");
    UINT64 gpuTimestampFreq=0;
    Obj<ID3D12QueryHeap> tsHeap;
    Obj<ID3D12Resource> tsReadback;
    if(SUCCEEDED(q->GetTimestampFrequency(&gpuTimestampFreq)) && gpuTimestampFreq>0){
        D3D12_QUERY_HEAP_DESC qhd{};qhd.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP;qhd.Count=frames*2;
        if(SUCCEEDED(dev->CreateQueryHeap(&qhd,OUT(tsHeap)))){
            resource(dev.get(),tsReadback,buffer(UINT64(frames)*2*sizeof(UINT64)),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,"timestamp readback");
        }
    }
#ifndef DEMO_XBOX
    PcPresenter pcPresenter;
    if(presentMode)pcPresenter.open(q.get(),demoWindow.hwnd);
#endif
    Obj<ID3D12CommandAllocator> alloc;check(dev->CreateCommandAllocator(qd.Type,OUT(alloc)),"allocator");
    Obj<ID3D12GraphicsCommandList> l;
#ifdef DEMO_XBOX
    D3D12XBOX_COMMAND_LIST_DESC ld{};ld.Type=qd.Type;
    ld.Flags=D3D12XBOX_COMMAND_LIST_FLAG_DISABLE_AUTOMATIC_KICKOFFS|D3D12XBOX_COMMAND_LIST_FLAG_ENABLE_IB_CHAINING;
    if(probeApi(L"standard-list"))
        check(dev->CreateCommandList(0,qd.Type,alloc.get(),nullptr,OUT(l)),"standard Xbox command list");
    else check(dev->CreateCommandListX(&ld,alloc.get(),nullptr,OUT(l)),"Scarlett command list");
#else
    check(dev->CreateCommandList(0,qd.Type,alloc.get(),nullptr,OUT(l)),"command list");
#endif
    check(l->Close(),"initial close");
    Obj<ID3D12CommandQueue> computeQueue;
    Obj<ID3D12CommandAllocator> computeAllocator;
    Obj<ID3D12GraphicsCommandList> computeList;
    Obj<ID3D12Fence> computeFence;
    if(mode.asyncCompute){
        D3D12_COMMAND_QUEUE_DESC cq{};cq.Type=D3D12_COMMAND_LIST_TYPE_COMPUTE;
        check(dev->CreateCommandQueue(&cq,OUT(computeQueue)),"compute queue");
        check(dev->CreateCommandAllocator(cq.Type,OUT(computeAllocator)),"compute allocator");
#ifdef DEMO_XBOX
        D3D12XBOX_COMMAND_LIST_DESC cld{};cld.Type=cq.Type;cld.Flags=D3D12XBOX_COMMAND_LIST_FLAG_DISABLE_AUTOMATIC_KICKOFFS|D3D12XBOX_COMMAND_LIST_FLAG_ENABLE_IB_CHAINING;
        check(dev->CreateCommandListX(&cld,computeAllocator.get(),nullptr,OUT(computeList)),"compute list");
#else
        check(dev->CreateCommandList(0,cq.Type,computeAllocator.get(),nullptr,OUT(computeList)),"compute list");
#endif
        check(computeList->Close(),"initial compute close");
        check(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,OUT(computeFence)),"compute fence");
    }
    Obj<ID3D12Fence> fence;check(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,OUT(fence)),"fence");
    HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!event)throw std::runtime_error("event");
    auto blocks=world();const UINT count=static_cast<UINT>(blocks.size());
    const auto nodes=buildBvh(blocks);
    auto materialBytes=loadMaterials();
    if(materialBytes.size()!=32768)throw std::runtime_error("BC1 material size");
    std::printf("BVH nodes=%zu bytes=%zu material_bytes=%zu\n",nodes.size(),nodes.size()*sizeof(BvhNode),materialBytes.size());
    const UINT tagCount=mode.churn?workload*2:workload;
    const UINT indirectCount=mode.indirectCount(workload);
    const UINT workerCount=mode.workerCount(workload);
    const UINT drawChunks=mode.drawChunkCount();
    const StressReadbackLayout checkLayout(workload,indirectCount,workerCount,frames,mode.hdrAlias);
    const UINT rayBytes=static_cast<UINT>(checkLayout.byteCount);
    const UINT argsBytes=mode.indirectBatch?indirectCount*32u:256u;
    #ifdef DEMO_XBOX
    XboxMemory umaBlocks,umaPattern,umaColor;
    void* blockCpu=nullptr;
    const bool useUmaBlocks=mode.umaBuffer;
    const bool useUmaTexture=mode.umaTexture;
    const bool tiled=mode.tiled;
    const bool useUmaColorRt=mode.umaColor && !probeApi(L"committed-rt");
    #else
    const bool useUmaBlocks=false;
    const bool useUmaTexture=false;
    const bool useUmaColorRt=false;
    const bool tiled=false;
    #endif
    demo_cluster::ClusterWorkload clusterWorkload;
    clusterWorkload.init(dev.get(),mode,frames,workload,count,useUmaBlocks,useUmaTexture,tiled);
    Obj<ID3D12Heap> colorHeap,depthHeap;
    Obj<ID3D12Resource> color,depth,pat,blockBuffer,args,readback,patternReadback,argsReadback;
    Obj<ID3D12Resource> nodeBuffer,rayBuffer,rayReadback,rayInit,material,materialUpload,tags;
    Obj<ID3D12Resource> aliasTexture,aliasReadback,hdrColor,auxiliaryColor,hdrReadback,auxiliaryReadback;
    resource(dev.get(),tags,buffer(UINT64(tagCount)*4),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,"descriptor tags");
    void* tagMap=nullptr;check(tags->Map(0,nullptr,&tagMap),"tag map");
    for(UINT i=0;i<tagCount;++i)static_cast<uint32_t*>(tagMap)[i]=tagValue(i);
    tags->Unmap(0,nullptr);
    resource(dev.get(),nodeBuffer,buffer(nodes.size()*sizeof(BvhNode)),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,"BVH");
    void* nodeMap=nullptr;check(nodeBuffer->Map(0,nullptr,&nodeMap),"BVH map");std::memcpy(nodeMap,nodes.data(),nodes.size()*sizeof(BvhNode));nodeBuffer->Unmap(0,nullptr);
    resource(dev.get(),rayBuffer,buffer(rayBytes,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST,"ray check");
    resource(dev.get(),rayInit,buffer(rayBytes),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,"ray check init");
    void* initMap=nullptr;check(rayInit->Map(0,nullptr,&initMap),"ray init map");std::memset(initMap,0,rayBytes);rayInit->Unmap(0,nullptr);
    resource(dev.get(),rayReadback,buffer(rayBytes),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,"ray readback");
    const auto matDesc=texture(256,256,DXGI_FORMAT_BC1_UNORM,D3D12_RESOURCE_FLAG_NONE);
    resource(dev.get(),material,matDesc,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST,"BC1 material");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT matFp{};UINT64 matSize=0;
    dev->GetCopyableFootprints(&matDesc,0,1,0,&matFp,nullptr,nullptr,&matSize);
    resource(dev.get(),materialUpload,buffer(matSize),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,"BC1 upload");
    void* matMap=nullptr;check(materialUpload->Map(0,nullptr,&matMap),"BC1 map");
    for(UINT y=0;y<64;++y)std::memcpy(static_cast<uint8_t*>(matMap)+matFp.Offset+y*matFp.Footprint.RowPitch,materialBytes.data()+y*512,512);
    materialUpload->Unmap(0,nullptr);
    auto attachment=[&](Obj<ID3D12Resource>& r,Obj<ID3D12Heap>& heap,D3D12_RESOURCE_DESC desc,D3D12_RESOURCE_STATES state,const char* name){
        const auto info=dev->GetResourceAllocationInfo(0,1,&desc);
        if(!info.SizeInBytes || info.SizeInBytes==UINT64_MAX)throw std::runtime_error("attachment allocation info");
        D3D12_HEAP_DESC hd2{};hd2.SizeInBytes=info.SizeInBytes;hd2.Alignment=info.Alignment;
        hd2.Properties.Type=D3D12_HEAP_TYPE_DEFAULT;hd2.Properties.CreationNodeMask=hd2.Properties.VisibleNodeMask=1;hd2.Flags=D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES;
        check(dev->CreateHeap(&hd2,OUT(heap)),"attachment heap");
        check(dev->CreatePlacedResource(heap.get(),0,&desc,state,nullptr,OUT(r)),name);
    };
#ifdef DEMO_XBOX
    if(probeApi(L"committed-rt")){
        resource(dev.get(),color,texture(W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_RENDER_TARGET,"color committed");
        resource(dev.get(),depth,texture(W,H,DXGI_FORMAT_D32_FLOAT,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_DEPTH_WRITE,"depth committed");
    }else if(useUmaColorRt){
        // Pure UMA texture mode: back the 960x540 color RT itself with XMem + XG + CreatePlacedResourceX.
        XG_RESOURCE_DESC xcd{};xcd.Dimension=XG_RESOURCE_DIMENSION_TEXTURE2D;xcd.Width=W;xcd.Height=H;xcd.DepthOrArraySize=1;xcd.MipLevels=1;xcd.Format=XG_FORMAT_R8G8B8A8_UNORM;xcd.SampleDesc.Count=1;
        xcd.Layout=tiled?XG_TEXTURE_LAYOUT_SWIZZLE_MODE_64KB_S:XG_TEXTURE_LAYOUT_SWIZZLE_MODE_LINEAR;
        XGTextureAddressComputer* xcc=nullptr;check(XGCreateTextureComputer(&xcd,&xcc),"color XG");
        XG_RESOURCE_LAYOUT xcl{};HRESULT xch=xcc->GetResourceLayout(&xcl);xcc->Release();check(xch,"color layout");
        umaColor.allocate(static_cast<SIZE_T>(xcl.SizeBytes));
        auto ctd=texture(W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,1);
        ctd.Layout=tiled?D3D12XBOX_TEXTURE_LAYOUT_SWIZZLE_MODE_64KB_S:D3D12XBOX_TEXTURE_LAYOUT_SWIZZLE_MODE_LINEAR;
        check(dev->CreatePlacedResourceX(reinterpret_cast<UINT64>(umaColor.p),&ctd,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,OUT(color)),"UMA color RT");
        attachment(depth,depthHeap,texture(W,H,DXGI_FORMAT_D32_FLOAT,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL),D3D12_RESOURCE_STATE_DEPTH_WRITE,"depth placed");
    }else
#endif
    {
        attachment(color,colorHeap,texture(W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),D3D12_RESOURCE_STATE_RENDER_TARGET,"color placed");
        attachment(depth,depthHeap,texture(W,H,DXGI_FORMAT_D32_FLOAT,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL),D3D12_RESOURCE_STATE_DEPTH_WRITE,"depth placed");
    }
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT aliasFootprints[2]{};
    UINT aliasRows[2]{};UINT64 aliasRowBytes[2]{};UINT64 aliasReadbackBytes=0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT hdrSampleFootprint{};
    if(mode.hdrAlias){
        resource(dev.get(),aliasTexture,texture(kAliasMip0Width,kAliasMip0Width,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,2),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,"typed alias texture");
        resource(dev.get(),hdrColor,texture(W,H,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_RENDER_TARGET,"HDR color target");
        resource(dev.get(),auxiliaryColor,texture(W,H,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_RENDER_TARGET,"HDR auxiliary target");
        const auto aliasDesc=aliasTexture->GetDesc();
        dev->GetCopyableFootprints(&aliasDesc,0,2,0,aliasFootprints,aliasRows,aliasRowBytes,&aliasReadbackBytes);
        resource(dev.get(),aliasReadback,buffer(aliasReadbackBytes),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,"alias readback");
        hdrSampleFootprint.Footprint.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        hdrSampleFootprint.Footprint.Width=4;hdrSampleFootprint.Footprint.Height=4;hdrSampleFootprint.Footprint.Depth=1;hdrSampleFootprint.Footprint.RowPitch=256;
        resource(dev.get(),hdrReadback,buffer(1024),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,"HDR sample readback");
        resource(dev.get(),auxiliaryReadback,buffer(1024),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,"auxiliary sample readback");
    }
    void* mapped=nullptr;
#ifdef DEMO_XBOX
    // CPU-visible title memory bound by its GPU VA, like a console UMA allocation.
    // Keep the same logical content and shader interface as the PC version.
    if(useUmaBlocks){
    if(streamEnabled){
        if(blocks.size()*sizeof(Block)>DemoStreamingPool::mappedPages*65536)throw std::runtime_error("stream block size");
        blockCpu=streamPool.a;
    }else{
        umaBlocks.allocate((blocks.size()*sizeof(Block)+65535)&~size_t(65535));blockCpu=umaBlocks.p;
    }
    std::memcpy(blockCpu,blocks.data(),blocks.size()*sizeof(Block));
    auto bd=buffer(blocks.size()*sizeof(Block));
    check(dev->CreatePlacedResourceX(reinterpret_cast<UINT64>(streamEnabled?streamPool.b:blockCpu),&bd,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,OUT(blockBuffer)),"UMA blocks");
    }else{
        resource(dev.get(),blockBuffer,buffer(blocks.size()*sizeof(Block)),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,"blocks");
        check(blockBuffer->Map(0,nullptr,&mapped),"blocks map");std::memcpy(mapped,blocks.data(),blocks.size()*sizeof(Block));blockBuffer->Unmap(0,nullptr);
    }
    if(useUmaTexture){
    XG_RESOURCE_DESC xd{};xd.Dimension=XG_RESOURCE_DIMENSION_TEXTURE2D;xd.Width=64;xd.Height=64;xd.DepthOrArraySize=1;xd.MipLevels=2;xd.Format=XG_FORMAT_R32_UINT;xd.SampleDesc.Count=1;xd.Layout=tiled?XG_TEXTURE_LAYOUT_SWIZZLE_MODE_64KB_S:XG_TEXTURE_LAYOUT_SWIZZLE_MODE_LINEAR;
    XGTextureAddressComputer* xc=nullptr;check(XGCreateTextureComputer(&xd,&xc),"pattern XG");
    XG_RESOURCE_LAYOUT xl{};HRESULT xh=xc->GetResourceLayout(&xl);xc->Release();check(xh,"pattern layout");
    umaPattern.allocate(static_cast<SIZE_T>(xl.SizeBytes));
    auto td=texture(64,64,DXGI_FORMAT_R32_UINT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,2);
    td.Layout=tiled?D3D12XBOX_TEXTURE_LAYOUT_SWIZZLE_MODE_64KB_S:D3D12XBOX_TEXTURE_LAYOUT_SWIZZLE_MODE_LINEAR;
    check(dev->CreatePlacedResourceX(reinterpret_cast<UINT64>(umaPattern.p),&td,(mode.asyncCompute||useExplicitUmaTransition())?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,OUT(pat)),"UMA pattern");
    std::printf("UMA_TEXTURE_OK tiled=%u bytes=%llu\n",tiled?1u:0u,static_cast<unsigned long long>(xl.SizeBytes));
    }else resource(dev.get(),pat,texture(64,64,DXGI_FORMAT_R32_UINT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,2),D3D12_HEAP_TYPE_DEFAULT,mode.asyncCompute?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_UNORDERED_ACCESS,"pattern mip");
    std::printf("RESOURCE_MODE uma_buffer=%u uma_texture=%u uma_color_rt=%u tiled=%u present=%u\n",useUmaBlocks?1u:0u,useUmaTexture?1u:0u,useUmaColorRt?1u:0u,(useUmaTexture&&tiled)?1u:0u,presentMode?1u:0u);
#else
    resource(dev.get(),pat,texture(64,64,DXGI_FORMAT_R32_UINT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,2),D3D12_HEAP_TYPE_DEFAULT,mode.asyncCompute?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_UNORDERED_ACCESS,"pattern mip");
    resource(dev.get(),blockBuffer,buffer(blocks.size()*sizeof(Block)),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,"blocks");
    check(blockBuffer->Map(0,nullptr,&mapped),"blocks map");std::memcpy(mapped,blocks.data(),blocks.size()*sizeof(Block));blockBuffer->Unmap(0,nullptr);
    std::printf("RESOURCE_MODE uma_buffer=0 uma_texture=0 uma_color_rt=0 tiled=0 present=%u\n",presentMode?1u:0u);
#endif
    resource(dev.get(),args,buffer(argsBytes,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),D3D12_HEAP_TYPE_DEFAULT,mode.asyncCompute?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_UNORDERED_ACCESS,"indirect args");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{},pfp{};UINT64 total=0,ptotal=0;auto cd=color->GetDesc();auto pd=pat->GetDesc();
    dev->GetCopyableFootprints(&cd,0,1,0,&fp,nullptr,nullptr,&total);dev->GetCopyableFootprints(&pd,1,1,0,&pfp,nullptr,nullptr,&ptotal);
    resource(dev.get(),readback,buffer(total),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,"color readback");
    resource(dev.get(),patternReadback,buffer(ptotal),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,"pattern readback");
    if(mode.indirectBatch)resource(dev.get(),argsReadback,buffer(argsBytes),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST,"indirect args readback");
    constexpr UINT srvCount=demo_cluster::kDemoSrvCount;
    constexpr UINT uavCount=demo_cluster::kDemoUavCount;
    constexpr UINT cbvCount=demo_cluster::kDemoCbvCount;
    constexpr UINT gfxBase=demo_cluster::kDemoGfxBase;
    constexpr UINT uavBase=demo_cluster::kDemoUavBase;
    constexpr UINT csBase=demo_cluster::kDemoCsBase;
    constexpr UINT cbvBase=demo_cluster::kDemoCbvBase;
    constexpr UINT baseSlots=demo_cluster::kDemoBaseSlots;
    const UINT heapSlots=(std::max)(baseSlots,clusterWorkload.layout.totalSlots);
    Obj<ID3D12DescriptorHeap> rtv,dsv,views,staging;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.NumDescriptors=mode.hdrAlias?3:1;hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;check(dev->CreateDescriptorHeap(&hd,OUT(rtv)),"rtv heap");
    hd.NumDescriptors=1;hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;check(dev->CreateDescriptorHeap(&hd,OUT(dsv)),"dsv heap");
    hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=heapSlots;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;check(dev->CreateDescriptorHeap(&hd,OUT(views)),"view heap");
    // Always stage base descriptors in a non-shader-visible heap so CopyDescriptorsSimple never reads a shader-visible heap.
    hd.NumDescriptors=baseSlots+(mode.churn?demo_cluster::kStagingScratchSlots:0u);hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_NONE;check(dev->CreateDescriptorHeap(&hd,OUT(staging)),"CPU staging heap");
    auto rt=rtv->GetCPUDescriptorHandleForHeapStart();auto ds=dsv->GetCPUDescriptorHandleForHeapStart();
    const UINT rtvInc=dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto hdrRt=D3D12_CPU_DESCRIPTOR_HANDLE{rt.ptr+rtvInc};
    const auto auxiliaryRt=D3D12_CPU_DESCRIPTOR_HANDLE{rt.ptr+UINT64(rtvInc)*2};
    dev->CreateRenderTargetView(color.get(),nullptr,rt);dev->CreateDepthStencilView(depth.get(),nullptr,ds);
    if(mode.hdrAlias){dev->CreateRenderTargetView(hdrColor.get(),nullptr,hdrRt);dev->CreateRenderTargetView(auxiliaryColor.get(),nullptr,auxiliaryRt);}
    UINT inc=dev->GetDescriptorHandleIncrementSize(hd.Type);auto cpu=views->GetCPUDescriptorHandleForHeapStart();auto gpu=views->GetGPUDescriptorHandleForHeapStart();
    auto cpuAt=[&](UINT i){return D3D12_CPU_DESCRIPTOR_HANDLE{cpu.ptr+SIZE_T(i)*inc};};
    auto gpuAt=[&](UINT i){return D3D12_GPU_DESCRIPTOR_HANDLE{gpu.ptr+UINT64(i)*inc};};
    auto stageCpu=staging->GetCPUDescriptorHandleForHeapStart();
    auto sourceAt=[&](UINT i){return D3D12_CPU_DESCRIPTOR_HANDLE{stageCpu.ptr+SIZE_T(i)*inc};};
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=DXGI_FORMAT_R32_UINT;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Texture2D.MostDetailedMip=1;srv.Texture2D.MipLevels=1;dev->CreateShaderResourceView(pat.get(),&srv,sourceAt(gfxBase));
    srv={};srv.Format=DXGI_FORMAT_UNKNOWN;srv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Buffer.NumElements=count;srv.Buffer.StructureByteStride=sizeof(Block);dev->CreateShaderResourceView(blockBuffer.get(),&srv,sourceAt(gfxBase+1));
    srv={};srv.Format=DXGI_FORMAT_UNKNOWN;srv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Buffer.NumElements=static_cast<UINT>(nodes.size());srv.Buffer.StructureByteStride=sizeof(BvhNode);dev->CreateShaderResourceView(nodeBuffer.get(),&srv,sourceAt(gfxBase+2));
    srv={};srv.Format=DXGI_FORMAT_BC1_UNORM;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Texture2D.MipLevels=1;dev->CreateShaderResourceView(material.get(),&srv,sourceAt(gfxBase+3));
    D3D12_SHADER_RESOURCE_VIEW_DESC tagView{};tagView.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;tagView.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;tagView.Buffer.NumElements=1;tagView.Buffer.StructureByteStride=4;
    dev->CreateShaderResourceView(tags.get(),&tagView,sourceAt(gfxBase+4));
    srv={};srv.Format=DXGI_FORMAT_R32_FLOAT;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Texture2D.MipLevels=aliasTexture.get()?2u:1u;dev->CreateShaderResourceView(aliasTexture.get(),&srv,sourceAt(gfxBase+5));
    srv={};srv.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Texture2D.MipLevels=1;dev->CreateShaderResourceView(hdrColor.get(),&srv,sourceAt(gfxBase+6));
    // t7 (streamDetailTex) defaults to a valid NULL SRV in base tables.
    srv={};srv.Format=DXGI_FORMAT_R32_UINT;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Texture2D.MipLevels=1;dev->CreateShaderResourceView(nullptr,&srv,sourceAt(gfxBase+7));
    // Compute keeps t0 null because the same register is an output UAV.
    srv={};srv.Format=DXGI_FORMAT_R32_UINT;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Texture2D.MipLevels=1;dev->CreateShaderResourceView(nullptr,&srv,sourceAt(csBase));
    dev->CopyDescriptorsSimple(srvCount-1,sourceAt(csBase+1),sourceAt(gfxBase+1),D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};uav.Format=DXGI_FORMAT_R32_UINT;uav.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;uav.Texture2D.MipSlice=1;dev->CreateUnorderedAccessView(pat.get(),nullptr,&uav,sourceAt(uavBase));
    uav={};uav.Format=DXGI_FORMAT_R32_TYPELESS;uav.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;uav.Buffer.NumElements=argsBytes/4;uav.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW;dev->CreateUnorderedAccessView(args.get(),nullptr,&uav,sourceAt(uavBase+1));
    uav.Buffer.NumElements=rayBytes/4;dev->CreateUnorderedAccessView(rayBuffer.get(),nullptr,&uav,sourceAt(uavBase+2));
    uav={};uav.Format=DXGI_FORMAT_R32_UINT;uav.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;uav.Texture2D.MipSlice=0;dev->CreateUnorderedAccessView(aliasTexture.get(),nullptr,&uav,sourceAt(uavBase+3));
    uav.Texture2D.MipSlice=aliasTexture.get()?1u:0u;dev->CreateUnorderedAccessView(aliasTexture.get(),nullptr,&uav,sourceAt(uavBase+4));
    uav={};uav.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;uav.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;dev->CreateUnorderedAccessView(hdrColor.get(),nullptr,&uav,sourceAt(uavBase+5));
    dev->CreateUnorderedAccessView(auxiliaryColor.get(),nullptr,&uav,sourceAt(uavBase+6));
    clusterWorkload.populateStaticDescriptors(dev.get(),blockBuffer.get(),cpu,stageCpu,inc);
    dev->CopyDescriptorsSimple(baseSlots,cpuAt(0),sourceAt(0),D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    // Must match DEMO_RS in scene.hlsl: b0 (6 constants), SRV t0..t7, UAV u0..u6, CBV b1..b2.
    D3D12_DESCRIPTOR_RANGE ranges[3]{};
    ranges[0]={D3D12_DESCRIPTOR_RANGE_TYPE_SRV,srvCount,0,0,0};
    ranges[1]={D3D12_DESCRIPTOR_RANGE_TYPE_UAV,uavCount,0,0,0};
    ranges[2]={D3D12_DESCRIPTOR_RANGE_TYPE_CBV,cbvCount,1,0,0};
    D3D12_ROOT_PARAMETER roots[4]{};
    roots[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;roots[0].Constants={0,0,6};roots[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
    for(UINT i=0;i<3;++i){roots[i+1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;roots[i+1].DescriptorTable={1,&ranges[i]};roots[i+1].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;}
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC rs{};rs.Version=D3D_ROOT_SIGNATURE_VERSION_1_0;rs.Desc_1_0={4,roots,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    Obj<ID3DBlob> blob,err;check(D3D12SerializeVersionedRootSignature(&rs,&blob.p,&err.p),"serialize root");Obj<ID3D12RootSignature> root;check(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),OUT(root)),"root");
    D3D12_COMPUTE_PIPELINE_STATE_DESC cp{};cp.pRootSignature=root.get();cp.CS={g_cs,sizeof(g_cs)};Obj<ID3D12PipelineState> compute;
    auto psoStart=std::chrono::steady_clock::now();check(dev->CreateComputePipelineState(&cp,OUT(compute)),"compute PSO");double computePsoMs=ms(psoStart);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC gp{};gp.pRootSignature=root.get();gp.VS={g_vs,sizeof(g_vs)};gp.PS={g_ps,sizeof(g_ps)};gp.SampleMask=UINT_MAX;
    gp.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;gp.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;gp.RasterizerState.DepthClipEnable=TRUE;
    auto& blend=gp.BlendState.RenderTarget[0];blend.SrcBlend=D3D12_BLEND_ONE;blend.DestBlend=D3D12_BLEND_ZERO;blend.BlendOp=D3D12_BLEND_OP_ADD;blend.SrcBlendAlpha=D3D12_BLEND_ONE;blend.DestBlendAlpha=D3D12_BLEND_ZERO;blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;blend.LogicOp=D3D12_LOGIC_OP_NOOP;blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
    gp.DepthStencilState.DepthEnable=TRUE;gp.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;gp.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS;gp.DepthStencilState.StencilReadMask=gp.DepthStencilState.StencilWriteMask=0xff;gp.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};gp.DepthStencilState.BackFace=gp.DepthStencilState.FrontFace;
    gp.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;gp.NumRenderTargets=1;gp.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;gp.DSVFormat=DXGI_FORMAT_D32_FLOAT;gp.SampleDesc.Count=1;
    Obj<ID3D12PipelineState> graphics,hdrGraphics,resolveGraphics;psoStart=std::chrono::steady_clock::now();
#ifdef DEMO_XBOX
    #pragma warning(push)
    #pragma warning(disable:4324)
#endif
    auto createGraphics=[&](D3D12_GRAPHICS_PIPELINE_STATE_DESC desc,Obj<ID3D12PipelineState>& output,const char* label){
#ifdef DEMO_XBOX
    // Use the official Device2 stream API (rather than the desktop-only
    // CreateGraphicsPipelineState passthrough in the compatibility layer).
    struct Stream {
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE rtag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE;ID3D12RootSignature* root;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE vtag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS;D3D12_SHADER_BYTECODE vs;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ptag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS;D3D12_SHADER_BYTECODE ps;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE btag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND;D3D12_BLEND_DESC blend;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE stag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK;UINT mask;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE rstag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER;D3D12_RASTERIZER_DESC raster;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE dtag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL;D3D12_DEPTH_STENCIL_DESC depth;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ttag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY;D3D12_PRIMITIVE_TOPOLOGY_TYPE topology;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE ftag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS;D3D12_RT_FORMAT_ARRAY formats;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE dftag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT;DXGI_FORMAT dsv;
        alignas(void*) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE sdtag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC;DXGI_SAMPLE_DESC sample;
    } stream{};
    stream.root=desc.pRootSignature;stream.vs=desc.VS;stream.ps=desc.PS;stream.blend=desc.BlendState;stream.mask=desc.SampleMask;
    stream.raster=desc.RasterizerState;stream.depth=desc.DepthStencilState;stream.topology=desc.PrimitiveTopologyType;
    stream.formats.NumRenderTargets=desc.NumRenderTargets;std::memcpy(stream.formats.RTFormats,desc.RTVFormats,sizeof(desc.RTVFormats));stream.dsv=desc.DSVFormat;stream.sample=desc.SampleDesc;
    D3D12_PIPELINE_STATE_STREAM_DESC streamDesc{sizeof(stream),&stream};
    check(static_cast<ID3D12Device2*>(dev.get())->CreatePipelineState(&streamDesc,OUT(output)),label);
#else
    check(dev->CreateGraphicsPipelineState(&desc,OUT(output)),label);
#endif
    };
#ifdef DEMO_XBOX
    #pragma warning(pop)
#endif
    createGraphics(gp,graphics,"graphics PSO");
    if(mode.hdrAlias){
        auto hdrGp=gp;hdrGp.PS={g_pshdr,sizeof(g_pshdr)};hdrGp.NumRenderTargets=2;
        hdrGp.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT;hdrGp.RTVFormats[1]=DXGI_FORMAT_R16G16B16A16_FLOAT;
        createGraphics(hdrGp,hdrGraphics,"HDR MRT PSO");
        auto resolveGp=gp;resolveGp.VS={g_vsresolve,sizeof(g_vsresolve)};resolveGp.PS={g_psresolve,sizeof(g_psresolve)};
        resolveGp.DepthStencilState.DepthEnable=FALSE;resolveGp.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
        resolveGp.DSVFormat=DXGI_FORMAT_UNKNOWN;resolveGp.NumRenderTargets=1;resolveGp.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;
        createGraphics(resolveGp,resolveGraphics,"HDR resolve PSO");
    }
    double graphicsPsoMs=ms(psoStart);
    D3D12_INDIRECT_ARGUMENT_DESC ia{};ia.Type=D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;D3D12_COMMAND_SIGNATURE_DESC sig{};sig.ByteStride=16;sig.NumArgumentDescs=1;sig.pArgumentDescs=&ia;
    Obj<ID3D12CommandSignature> signature;check(dev->CreateCommandSignature(&sig,nullptr,OUT(signature)),"indirect signature");
    Obj<ID3D12CommandSignature> computeSignature;
    if(mode.indirectBatch){
        D3D12_INDIRECT_ARGUMENT_DESC computeArgs[2]{};
        computeArgs[0].Type=D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;computeArgs[0].Constant.RootParameterIndex=0;computeArgs[0].Constant.DestOffsetIn32BitValues=4;computeArgs[0].Constant.Num32BitValuesToSet=1;
        computeArgs[1].Type=D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        D3D12_COMMAND_SIGNATURE_DESC computeSig{};computeSig.ByteStride=32;computeSig.NumArgumentDescs=2;computeSig.pArgumentDescs=computeArgs;
        check(dev->CreateCommandSignature(&computeSig,root.get(),OUT(computeSignature)),"indirect dispatch signature");
    }
    std::vector<Obj<ID3D12CommandAllocator>> workerAllocators;workerAllocators.reserve(workerCount);
    std::vector<Obj<ID3D12GraphicsCommandList>> workerLists;workerLists.reserve(workerCount);
    for(UINT worker=0;worker<workerCount;++worker){
        workerAllocators.emplace_back();check(dev->CreateCommandAllocator(qd.Type,OUT(workerAllocators.back())),"worker allocator");
        workerLists.emplace_back();
#ifdef DEMO_XBOX
        D3D12XBOX_COMMAND_LIST_DESC workerDesc{};workerDesc.Type=qd.Type;
        workerDesc.Flags=D3D12XBOX_COMMAND_LIST_FLAG_DISABLE_AUTOMATIC_KICKOFFS|D3D12XBOX_COMMAND_LIST_FLAG_ENABLE_IB_CHAINING;
        check(dev->CreateCommandListX(&workerDesc,workerAllocators.back().get(),nullptr,OUT(workerLists.back())),"worker command list");
#else
        check(dev->CreateCommandList(0,qd.Type,workerAllocators.back().get(),nullptr,OUT(workerLists.back())),"worker command list");
#endif
        check(workerLists.back()->Close(),"worker initial close");
    }
    std::printf("READY blocks=%u resolution=%ux%u setup_ms=%.3f cs_pso_ms=%.3f gfx_pso_ms=%.3f\n",count,W,H,ms(start),computePsoMs,graphicsPsoMs);std::fflush(stdout);
    struct FrameTiming { double record,submit,total; };
    std::vector<FrameTiming> frameTimings; frameTimings.reserve(frames);
    std::vector<double> samples; samples.reserve(frames);
    double recordTotal=0,submitTotal=0,presentTotal=0,updateTotal=0,computeTotal=0,graphicsTotal=0;
    double descriptorUpdateTotal=0,queueSubmitTotal=0,fenceWaitTotal=0,indirectRecordTotal=0;
    double clusterRecordTotal=0,feedbackReadbackTotal=0;
    UINT presentCount=0;uint64_t descriptorCopies=0,drawCalls=0,queueHandoffs=0;
    uint64_t indirectCommands=0,commandLists=0,aliasPasses=0;
    double queueHandoffTotal=0;
    std::vector<uint8_t> measuredFrames(frames,0);
    auto updateDescriptors=[&](UINT tick){
        clusterWorkload.updateFrameResources(dev.get(),tick);
        if(mode.churn)clusterWorkload.updateFrameDescriptors(dev.get(),blockBuffer.get(),tags.get(),cpu,stageCpu,inc,tick,descriptorCopies);
    };
    auto updateBlocks=[&](UINT tick){
        for(UINT k=0;k<64;++k)blocks[k].mat=float((k+tick)%6);
        #ifdef DEMO_XBOX
        if(useUmaBlocks){std::memcpy(blockCpu,blocks.data(),64*sizeof(Block));return;}
        #endif
        void* p=nullptr;check(blockBuffer->Map(0,nullptr,&p),"dynamic blocks map");std::memcpy(p,blocks.data(),64*sizeof(Block));blockBuffer->Unmap(0,nullptr);
    };
    struct Params{float angle;UINT tick,objects,mode,dispatchIndex,commandIndex;};
    wchar_t reflectFlag[4]{};const bool reflections=!(GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_REFLECTIONS",reflectFlag,4)==1 && reflectFlag[0]==L'0');
    wchar_t captureOpt[16]{};UINT captureEvery=0;
    if(GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_CAPTURE_EVERY",captureOpt,16))captureEvery=static_cast<UINT>(_wtoi(captureOpt));
    for(UINT i=0;i<frames;++i){
        const bool checkpoint=captureEvery && (i+1)%captureEvery==0 && i+1<frames;
        auto frameStart=std::chrono::steady_clock::now();
        updateBlocks(i);const auto descriptorStart=std::chrono::steady_clock::now();updateDescriptors(i);const double descriptorUpdateTime=ms(descriptorStart);const double updateTime=ms(frameStart);
        const bool hasPrepList=clusterWorkload.recordPrepCommands(tsHeap.get(),i*2);
        check(alloc->Reset(),"allocator reset");check(l->Reset(alloc.get(),nullptr),"list reset");
        if(!hasPrepList && workerCount==0 && tsHeap.get())l->EndQuery(tsHeap.get(),D3D12_QUERY_TYPE_TIMESTAMP,i*2);
        ID3D12DescriptorHeap* heaps[]={views.get()};l->SetDescriptorHeaps(1,heaps);
        std::vector<std::exception_ptr> workerFailures(workerCount);
        std::vector<std::thread> recorders;recorders.reserve(workerCount);
        // Each recorder owns one allocator and writes a disjoint GPU marker.
        for(UINT worker=0;worker<workerCount;++worker){
            recorders.emplace_back([&,worker]{
                try{
#ifdef DEMO_XBOX
                    if(useUmaBlocks){
                        const UINT first=worker*64/workerCount;
                        const UINT end=(worker+1)*64/workerCount;
                        std::memcpy(static_cast<Block*>(blockCpu)+first,blocks.data()+first,(end-first)*sizeof(Block));
                    }
#endif
                    check(workerAllocators[worker]->Reset(),"worker allocator reset");
                    auto* workerList=workerLists[worker].get();
                    check(workerList->Reset(workerAllocators[worker].get(),nullptr),"worker list reset");
                    if(!hasPrepList && worker==0 && tsHeap.get())workerList->EndQuery(tsHeap.get(),D3D12_QUERY_TYPE_TIMESTAMP,i*2);
                    workerList->SetDescriptorHeaps(1,heaps);
                    if(mode.churn){
                        clusterWorkload.recordClusterSubset(workerList,gpu,inc,i,worker,workerCount);
                    }
                    workerList->SetComputeRootSignature(root.get());workerList->SetPipelineState(compute.get());
                    const UINT workerTable=mode.churn?clusterWorkload.layout.coreCsSrvSlot(i,(worker*4u)%workload):csBase;
                    workerList->SetComputeRootDescriptorTable(1,gpuAt(workerTable));
                    workerList->SetComputeRootDescriptorTable(2,gpuAt(uavBase));
                    workerList->SetComputeRootDescriptorTable(3,gpuAt(cbvBase));
                    Params workerParams{0.68f+float(i)*.004f,i,count,static_cast<UINT>(nodes.size()),kWorkerProducerFlag|worker,checkLayout.at(checkLayout.workerWord,i)};
                    workerList->SetComputeRoot32BitConstants(0,6,&workerParams,0);workerList->Dispatch(1,1,1);
                    check(workerList->Close(),"worker list close");
                }catch(...){workerFailures[worker]=std::current_exception();}
            });
        }
        if(workerCount){
            D3D12_RESOURCE_BARRIER workerBarrier{};workerBarrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;workerBarrier.UAV.pResource=rayBuffer.get();l->ResourceBarrier(1,&workerBarrier);
            if(mode.churn){D3D12_RESOURCE_BARRIER clusterBarrier{};clusterBarrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;clusterBarrier.UAV.pResource=clusterWorkload.clusterJournal.get();l->ResourceBarrier(1,&clusterBarrier);}
        }
#ifdef DEMO_XBOX
        if(presentMode && i>0)transition(l.get(),color.get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_RENDER_TARGET);
#endif
        if(i==0){
            D3D12_TEXTURE_COPY_LOCATION src{},dst{};src.pResource=materialUpload.get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;src.PlacedFootprint=matFp;dst.pResource=material.get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            l->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            transition(l.get(),material.get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        double clusterRecordTime=0.0;
        if(mode.churn){
            const auto clusterStart=std::chrono::steady_clock::now();
            clusterWorkload.recordMainPostCluster(l.get(),gpu,inc,i,workerCount);
            clusterRecordTime=ms(clusterStart);
        }
        Params params{0.68f+float(i)*.004f,i,count,static_cast<UINT>(nodes.size())|(reflections?0x80000000u:0u),0,0};
        const auto computeStart=std::chrono::steady_clock::now();
        ID3D12GraphicsCommandList* computeCommands=l.get();
        if(mode.asyncCompute){
            check(computeAllocator->Reset(),"compute allocator reset");
            check(computeList->Reset(computeAllocator.get(),nullptr),"compute list reset");
            computeCommands=computeList.get();computeCommands->SetDescriptorHeaps(1,heaps);
            transition(computeCommands,pat.get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,1);
            transition(computeCommands,args.get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
#ifdef DEMO_XBOX
        else if(i==0 && useUmaTexture && useExplicitUmaTransition())transition(computeCommands,pat.get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,1);
#endif
        if(i==0){
            computeCommands->CopyBufferRegion(rayBuffer.get(),0,rayInit.get(),0,rayBytes);
            transition(computeCommands,rayBuffer.get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        computeCommands->SetComputeRootSignature(root.get());computeCommands->SetPipelineState(compute.get());computeCommands->SetComputeRootDescriptorTable(2,gpuAt(uavBase));
        if(!mode.churn)computeCommands->SetComputeRootDescriptorTable(1,gpuAt(csBase));
        computeCommands->SetComputeRootDescriptorTable(3,gpuAt(cbvBase));
        for(UINT j=0;j<workload;++j){
            params.dispatchIndex=j;params.commandIndex=checkLayout.at(checkLayout.descriptorWord,i);computeCommands->SetComputeRoot32BitConstants(0,6,&params,0);
            if(mode.churn){
                computeCommands->SetComputeRootDescriptorTable(1,gpuAt(clusterWorkload.layout.coreCsSrvSlot(i,j)));
                computeCommands->SetComputeRootDescriptorTable(3,gpuAt(clusterWorkload.layout.coreCsCbvSlot(i,j)));
            }
            computeCommands->Dispatch(4,4,1);D3D12_RESOURCE_BARRIER ub{};ub.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;computeCommands->ResourceBarrier(1,&ub);
        }
        if(mode.asyncCompute){
            transition(computeCommands,pat.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON,1);
            transition(computeCommands,args.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
            check(computeCommands->Close(),"compute close");
            transition(l.get(),pat.get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,1);
            transition(l.get(),args.get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        }else{
            transition(l.get(),pat.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,1);
            transition(l.get(),args.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        }
        if(mode.hdrAlias){
            l->SetComputeRootSignature(root.get());l->SetPipelineState(compute.get());l->SetComputeRootDescriptorTable(3,gpuAt(cbvBase));
            l->SetComputeRootDescriptorTable(1,gpuAt(csBase));l->SetComputeRootDescriptorTable(2,gpuAt(uavBase));
            Params aliasParams=params;aliasParams.dispatchIndex=kAliasWriterFlag;
            l->SetComputeRoot32BitConstants(0,6,&aliasParams,0);l->Dispatch(4,4,1);
            D3D12_RESOURCE_BARRIER aliasBarrier{};aliasBarrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;aliasBarrier.UAV.pResource=aliasTexture.get();l->ResourceBarrier(1,&aliasBarrier);
            transition(l.get(),aliasTexture.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,0);
            transition(l.get(),aliasTexture.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,1);
            aliasParams.dispatchIndex=kAliasSampleFlag;aliasParams.commandIndex=checkLayout.aliasSampleWord;
            l->SetComputeRoot32BitConstants(0,6,&aliasParams,0);l->Dispatch(4,4,1);
            D3D12_RESOURCE_BARRIER sampleBarrier{};sampleBarrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;sampleBarrier.UAV.pResource=rayBuffer.get();l->ResourceBarrier(1,&sampleBarrier);
            const auto aliasNext=(i+1==frames)?D3D12_RESOURCE_STATE_COPY_SOURCE:D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            transition(l.get(),aliasTexture.get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,aliasNext,0);
            transition(l.get(),aliasTexture.get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,aliasNext,1);
            aliasPasses+=2;
        }
        const double computeTime=ms(computeStart);const auto graphicsStart=std::chrono::steady_clock::now();
        const float sky[]={.47f,.67f,.84f,1};
        if(mode.hdrAlias){const float hdrClear[]={0.886792f,2.030303f,5.25f,1};l->ClearRenderTargetView(hdrRt,hdrClear,0,nullptr);l->ClearRenderTargetView(auxiliaryRt,hdrClear,0,nullptr);}
        else l->ClearRenderTargetView(rt,sky,0,nullptr);
        l->ClearDepthStencilView(ds,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);
        D3D12_VIEWPORT vp{0,0,float(W),float(H),0,1};D3D12_RECT rect{0,0,LONG(W),LONG(H)};
        l->RSSetViewports(1,&vp);l->RSSetScissorRects(1,&rect);
        if(mode.hdrAlias){D3D12_CPU_DESCRIPTOR_HANDLE targets[]={hdrRt,auxiliaryRt};l->OMSetRenderTargets(2,targets,FALSE,&ds);}
        else l->OMSetRenderTargets(1,&rt,FALSE,&ds);
        params.dispatchIndex=0;
        l->SetGraphicsRootSignature(root.get());l->SetPipelineState(mode.hdrAlias?hdrGraphics.get():graphics.get());l->SetGraphicsRoot32BitConstants(0,6,&params,0);l->SetGraphicsRootDescriptorTable(1,gpuAt(gfxBase));l->SetGraphicsRootDescriptorTable(3,mode.churn?gpuAt(clusterWorkload.layout.coreCsCbvSlot(i,0)):gpuAt(cbvBase));l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if(mode.churn){
            for(UINT j=0;j<drawChunks;++j){
                UINT first=count*j/drawChunks,end=count*(j+1)/drawChunks;
                const UINT chunk=j%clusterWorkload.layout.drawChunks;
                l->SetGraphicsRootDescriptorTable(1,gpuAt(clusterWorkload.layout.chunkSrvSlot(i,chunk)));
                l->SetGraphicsRootDescriptorTable(3,gpuAt(clusterWorkload.layout.chunkCbvSlot(i,chunk)));
                l->SetGraphicsRoot32BitConstant(0,first,4);
                l->DrawInstanced(36,end-first,0,0);++drawCalls;
            }
        }else{l->ExecuteIndirect(signature.get(),1,args.get(),0,nullptr,0);++drawCalls;}
        const auto indirectStart=std::chrono::steady_clock::now();
        if(mode.indirectBatch){
            transition(l.get(),args.get(),D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            l->SetComputeRootSignature(root.get());l->SetPipelineState(compute.get());l->SetComputeRootDescriptorTable(2,gpuAt(uavBase));l->SetComputeRootDescriptorTable(3,gpuAt(cbvBase));
            const UINT commandsPerBatch=4;
            for(UINT first=0;first<indirectCount;first+=commandsPerBatch){
                const UINT commandCount=std::min(commandsPerBatch,indirectCount-first);
                for(UINT command=first;command<first+commandCount;++command){
                    Params producer=params;producer.dispatchIndex=kIndirectProducerFlag|command;producer.commandIndex=checkLayout.at(checkLayout.indirectProducerWord,i);
                    l->SetComputeRoot32BitConstants(0,6,&producer,0);
                    const UINT table=mode.churn?clusterWorkload.layout.coreCsSrvSlot(i,command%workload):csBase;
                    l->SetComputeRootDescriptorTable(1,gpuAt(table));l->Dispatch(1,1,1);
                    D3D12_RESOURCE_BARRIER producerBarrier{};producerBarrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;producerBarrier.UAV.pResource=args.get();l->ResourceBarrier(1,&producerBarrier);
                }
                transition(l.get(),args.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
                Params execute=params;execute.mode|=kIndirectExecuteMode;execute.commandIndex=checkLayout.at(checkLayout.indirectExecuteWord,i);
                l->SetComputeRoot32BitConstants(0,6,&execute,0);l->SetComputeRootDescriptorTable(1,gpuAt(mode.churn?clusterWorkload.layout.coreCsSrvSlot(i,0):csBase));
                l->ExecuteIndirect(computeSignature.get(),commandCount,args.get(),UINT64(first)*32,nullptr,0);
                D3D12_RESOURCE_BARRIER executeBarrier{};executeBarrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;executeBarrier.UAV.pResource=rayBuffer.get();l->ResourceBarrier(1,&executeBarrier);
                transition(l.get(),args.get(),D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            indirectCommands+=indirectCount;
            if(mode.asyncCompute)transition(l.get(),args.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
        }else{
            transition(l.get(),args.get(),D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT,mode.asyncCompute?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        const double indirectRecordTime=mode.indirectBatch?ms(indirectStart):0.0;
        if(mode.hdrAlias){
            transition(l.get(),hdrColor.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            transition(l.get(),auxiliaryColor.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            l->SetComputeRootSignature(root.get());l->SetPipelineState(compute.get());l->SetComputeRootDescriptorTable(1,gpuAt(csBase));l->SetComputeRootDescriptorTable(2,gpuAt(uavBase));l->SetComputeRootDescriptorTable(3,gpuAt(cbvBase));
            Params marker=params;marker.dispatchIndex=kHdrMarkerFlag;marker.commandIndex=0;
            l->SetComputeRoot32BitConstants(0,6,&marker,0);l->Dispatch(1,1,1);
            D3D12_RESOURCE_BARRIER hdrBarriers[2]{};hdrBarriers[0].Type=hdrBarriers[1].Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;hdrBarriers[0].UAV.pResource=hdrColor.get();hdrBarriers[1].UAV.pResource=auxiliaryColor.get();l->ResourceBarrier(2,hdrBarriers);
            transition(l.get(),hdrColor.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            transition(l.get(),auxiliaryColor.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            l->SetGraphicsRootSignature(root.get());l->SetPipelineState(resolveGraphics.get());l->SetGraphicsRoot32BitConstants(0,6,&params,0);
            l->ClearRenderTargetView(rt,sky,0,nullptr);
            l->SetGraphicsRootDescriptorTable(1,gpuAt(gfxBase));l->SetGraphicsRootDescriptorTable(3,gpuAt(cbvBase));l->OMSetRenderTargets(1,&rt,FALSE,nullptr);l->DrawInstanced(3,1,0,0);++drawCalls;++aliasPasses;
            if(i+1<frames){
                transition(l.get(),hdrColor.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
                transition(l.get(),auxiliaryColor.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            }
        }
        const double graphicsTime=ms(graphicsStart);
        if(checkpoint){
            transition(l.get(),color.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION a{},b{};a.pResource=color.get();a.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;b.pResource=readback.get();b.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;b.PlacedFootprint=fp;
            l->CopyTextureRegion(&b,0,0,0,&a,nullptr);
            transition(l.get(),color.get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
#ifndef DEMO_XBOX
        if(presentMode){
            const UINT bbIdx=pcPresenter.swapChain->GetCurrentBackBufferIndex();
            ID3D12Resource* bb=pcPresenter.buffers[bbIdx].get();
            transition(l.get(),color.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
            transition(l.get(),bb,D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_DEST);
            l->CopyResource(bb,color.get());
            transition(l.get(),bb,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PRESENT);
            transition(l.get(),color.get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
#endif
        if(i+1==frames){
            transition(l.get(),color.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
            transition(l.get(),pat.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE,1);
            auto copy=[&](ID3D12Resource* src,UINT sub,ID3D12Resource* dst,D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot){D3D12_TEXTURE_COPY_LOCATION a{},b{};a.pResource=src;a.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;a.SubresourceIndex=sub;b.pResource=dst;b.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;b.PlacedFootprint=foot;l->CopyTextureRegion(&b,0,0,0,&a,nullptr);};
            copy(color.get(),0,readback.get(),fp);copy(pat.get(),1,patternReadback.get(),pfp);
            transition(l.get(),rayBuffer.get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
            l->CopyBufferRegion(rayReadback.get(),0,rayBuffer.get(),0,rayBytes);
            if(mode.indirectBatch){
                const auto argsState=mode.asyncCompute?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                transition(l.get(),args.get(),argsState,D3D12_RESOURCE_STATE_COPY_SOURCE);
                l->CopyBufferRegion(argsReadback.get(),0,args.get(),0,argsBytes);
            }
            if(mode.hdrAlias){
                transition(l.get(),hdrColor.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE);
                transition(l.get(),auxiliaryColor.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE);
                D3D12_TEXTURE_COPY_LOCATION hdrSrc{},hdrDst{},auxSrc{},auxDst{};
                hdrSrc.pResource=hdrColor.get();hdrSrc.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                hdrDst.pResource=hdrReadback.get();hdrDst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;hdrDst.PlacedFootprint=hdrSampleFootprint;
                auxSrc.pResource=auxiliaryColor.get();auxSrc.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                auxDst.pResource=auxiliaryReadback.get();auxDst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;auxDst.PlacedFootprint=hdrSampleFootprint;
                D3D12_BOX sampleBox{0,0,0,4,4,1};
                l->CopyTextureRegion(&hdrDst,0,0,0,&hdrSrc,&sampleBox);l->CopyTextureRegion(&auxDst,0,0,0,&auxSrc,&sampleBox);
                for(UINT mip=0;mip<2;++mip){
                    D3D12_TEXTURE_COPY_LOCATION aliasSrc{},aliasDst{};aliasSrc.pResource=aliasTexture.get();aliasSrc.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;aliasSrc.SubresourceIndex=mip;
                    aliasDst.pResource=aliasReadback.get();aliasDst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;aliasDst.PlacedFootprint=aliasFootprints[mip];
                    l->CopyTextureRegion(&aliasDst,0,0,0,&aliasSrc,nullptr);
                }
            }
#ifdef DEMO_XBOX
            if(presentMode)transition(l.get(),color.get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
#endif
        }else{
            transition(l.get(),pat.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,mode.asyncCompute?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_UNORDERED_ACCESS,1);
#ifdef DEMO_XBOX
            if(presentMode)transition(l.get(),color.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COMMON);
#endif
        }
        if(tsHeap.get()){
            l->EndQuery(tsHeap.get(),D3D12_QUERY_TYPE_TIMESTAMP,i*2+1);
            l->ResolveQueryData(tsHeap.get(),D3D12_QUERY_TYPE_TIMESTAMP,i*2,2,tsReadback.get(),UINT64(i)*2*sizeof(UINT64));
        }
        check(l->Close(),"close");
        for(auto& recorder:recorders)recorder.join();
        for(const auto& failure:workerFailures)if(failure)std::rethrow_exception(failure);
        double record=ms(frameStart);auto submitStart=std::chrono::steady_clock::now();
        double handoffMs=0;
        if(mode.asyncCompute){
            auto handoffStart=std::chrono::steady_clock::now();
            ID3D12CommandList* computeLists[]={computeList.get()};computeQueue->ExecuteCommandLists(1,computeLists);
            ++commandLists;
            check(computeQueue->Signal(computeFence.get(),i+1),"compute signal");
            check(q->Wait(computeFence.get(),i+1),"direct wait on compute");
            handoffMs=ms(handoffStart);++queueHandoffs;
        }
        std::vector<ID3D12CommandList*> lists;lists.reserve(workerCount+2);
        if(hasPrepList)lists.push_back(clusterWorkload.prepList.get());
        for(auto& workerList:workerLists)lists.push_back(workerList.get());
        lists.push_back(l.get());q->ExecuteCommandLists(static_cast<UINT>(lists.size()),lists.data());
        commandLists+=lists.size();
        const double queueSubmitTime=ms(submitStart);
        double presentMs=0.0;
        if(presentMode){
            auto presStart=std::chrono::steady_clock::now();
#ifdef DEMO_XBOX
            D3D12XBOX_PRESENT_PLANE_PARAMETERS plane{};
            ID3D12Resource* planeRes=color.get();
            plane.ResourceCount=1;plane.ppResources=&planeRes;
            plane.ColorSpace=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
            check(q->PresentX(1,&plane,nullptr),"PresentX");
            demoWindow.pumpMessages();
#else
            check(pcPresenter.swapChain->Present(0,0),"SwapChain Present");
            demoWindow.pumpMessages();
#endif
            presentMs=ms(presStart);
            ++presentCount;
        }
        check(q->Signal(fence.get(),i+1),"signal");check(fence->SetEventOnCompletion(i+1,event),"set event");
        const auto fenceWaitStart=std::chrono::steady_clock::now();
        if(WaitForSingleObject(event,30000)!=WAIT_OBJECT_0)throw std::runtime_error("GPU timeout");
        const double fenceWaitTime=ms(fenceWaitStart);
        // Pure frame execution timing ends at fence completion; synchronous feedback readback is timed separately.
        const double submit=ms(submitStart),elapsed=ms(frameStart);
        const auto feedbackReadbackStart=std::chrono::steady_clock::now();
        if(mode.churn)clusterWorkload.captureFrameFeedbackAfterFence(i,fence->GetCompletedValue());
        const double feedbackReadbackTime=mode.churn?ms(feedbackReadbackStart):0.0;
        if(i>=5 && i+1<frames && !checkpoint){measuredFrames[i]=1;samples.push_back(elapsed);recordTotal+=record;submitTotal+=submit;presentTotal+=presentMs;updateTotal+=updateTime;computeTotal+=computeTime;graphicsTotal+=graphicsTime;queueHandoffTotal+=handoffMs;descriptorUpdateTotal+=descriptorUpdateTime;queueSubmitTotal+=queueSubmitTime;fenceWaitTotal+=fenceWaitTime;indirectRecordTotal+=indirectRecordTime;clusterRecordTotal+=clusterRecordTime;feedbackReadbackTotal+=feedbackReadbackTime;}
        frameTimings.push_back({record,submit,elapsed});
        if(checkpoint){
            check(readback->Map(0,nullptr,&mapped),"checkpoint map");
            char file[48];std::snprintf(file,sizeof(file),"frame-%05u.bmp",i+1);
            saveBmp(file,static_cast<const uint8_t*>(mapped)+fp.Offset,fp.Footprint.RowPitch);
            readback->Unmap(0,nullptr);
            std::printf("CAPTURE frame=%u file=%s timing_excluded=1\n",i+1,file);
        }
        if((i&63u)==0 || checkpoint)std::fflush(stdout);
    }
    const auto original=world();
    if(mode.churn)clusterWorkload.finalizeValidation(original);
    CloseHandle(event);
    for(UINT i=0;i<frames;++i){const auto& t=frameTimings[i];std::printf("FRAME %u record_ms=%.3f submit_wait_ms=%.3f total_ms=%.3f\n",i,t.record,t.submit,t.total);}
    double gpuExecTotal=0.0;UINT gpuExecCount=0;
    if(tsReadback.get() && gpuTimestampFreq>0){
        check(tsReadback->Map(0,nullptr,&mapped),"timestamp map");
        const auto* ts=static_cast<const UINT64*>(mapped);
        for(UINT i=0;i<frames;++i){
            if(measuredFrames[i] && ts[i*2+1]>=ts[i*2]){
                gpuExecTotal+=double(ts[i*2+1]-ts[i*2])*1000.0/double(gpuTimestampFreq);
                ++gpuExecCount;
            }
        }
        tsReadback->Unmap(0,nullptr);
    }
    const double gpuExecAvg=gpuExecCount?gpuExecTotal/gpuExecCount:0.0;
    check(rayReadback->Map(0,nullptr,&mapped),"ray map");
    UINT rayBad=0,dynamicBad=0,reflectionBad=0;
    const auto* checks=static_cast<const UINT*>(mapped);
    UINT previousMatches=0,initialMatches=0;
    for(UINT y=0;y<32;++y)for(UINT x=0;x<32;++x){
        UINT idx=x+y*32,expected=0;float top=-1000;
        const float rx=float(x)-15.85f,rz=float(y)-15.85f;
        for(UINT k=0;k<count;++k){const auto& b=blocks[k];if(std::abs(rx-b.x)<.5f && std::abs(rz-b.z)<.5f && b.y>top){top=b.y;expected=k+1;}}
        if(checks[4*idx]!=expected)++rayBad;
        UINT bits;std::memcpy(&bits,&blocks[idx%count].mat,sizeof(bits));if(checks[4*idx+1]!=bits)++dynamicBad;
        if(idx<64){float actual;std::memcpy(&actual,&checks[4*idx+1],4);previousMatches+=actual==float((idx+frames-2)%6);initialMatches+=actual==original[idx].mat;}
        // Brute-force reference independent of BVH construction and escape indices.
        const float origin[3]={rx,.625f,rz},inv[3]={4.0f,1.0f/.6f,1.0f/.45f};
        float nearest=1000.0f;UINT reflected=0;
        for(UINT k=0;k<count;++k){
            const float center[3]={blocks[k].x,blocks[k].y,blocks[k].z};
            float enter=-1000.0f,leave=1000.0f;
            for(int a=0;a<3;++a){
                float a0=(center[a]-.5f-origin[a])*inv[a],a1=(center[a]+.5f-origin[a])*inv[a];
                enter=std::max(enter,std::min(a0,a1));leave=std::min(leave,std::max(a0,a1));
            }
            if(leave>=enter && enter>.001f && (enter<nearest || (enter==nearest && k+1<reflected))){nearest=enter;reflected=k+1;}
        }
        if(checks[4*idx+2]!=reflected)++reflectionBad;
    }
    UINT descriptorBad=0;
    UINT indirectBad=0,aliasBad=0;
    for(UINT frame=0;frame<frames;++frame){
        const UINT stamp=frame<<12;
        for(UINT j=0;j<workload;++j){
            const UINT chunkSalt=mode.churn?demo_cluster::makeChunkSalt(j,frame):demo_cluster::makeChunkSalt(0u,0u);
            const UINT cbvTag=(demo_cluster::makeFrameSalt(frame,clusterWorkload.frameCarries[frame])&0xfffu)^
                              ((chunkSalt&0xffu)<<4);
            const UINT actual=checks[checkLayout.at(checkLayout.descriptorWord,frame)+j];
            const UINT expected=tagValue(mode.churn?(frame%2)*workload+j:0)^stamp^cbvTag;
            if(actual!=expected && descriptorBad==0u)std::printf("DESCRIPTOR_FIRST frame=%u slot=%u expected=%08x actual=%08x carry=%08x cbv=%08x\n",frame,j,expected,actual,clusterWorkload.frameCarries[frame],cbvTag);
            descriptorBad+=actual!=expected;
        }
        for(UINT command=0;command<indirectCount;++command){
            indirectBad+=checks[checkLayout.at(checkLayout.indirectProducerWord,frame)+command]!=(kIndirectProducerMagic^command^stamp);
            indirectBad+=checks[checkLayout.at(checkLayout.indirectExecuteWord,frame)+command]!=(kIndirectExecuteMagic^command^stamp);
        }
        for(UINT worker=0;worker<workerCount;++worker)indirectBad+=checks[checkLayout.at(checkLayout.workerWord,frame)+worker]!=(kWorkerMagic^worker^stamp);
    }
    if(mode.hdrAlias){
        for(UINT y=0;y<kAliasMip0Width;++y)for(UINT x=0;x<kAliasMip0Width;++x){
            const UINT index=x+y*kAliasMip0Width;
            aliasBad+=checks[checkLayout.aliasSampleWord+index]!=aliasMip0Value(x,y,frames-1);
        }
        for(UINT y=0;y<kAliasMip1Width;++y)for(UINT x=0;x<kAliasMip1Width;++x){
            const UINT index=x+y*kAliasMip1Width;
            aliasBad+=checks[checkLayout.aliasSampleWord+kAliasMip0Width*kAliasMip0Width+index]!=aliasMip1Value(x,y,frames-1);
        }
    }
    rayReadback->Unmap(0,nullptr);
    if(mode.indirectBatch){
        check(argsReadback->Map(0,nullptr,&mapped),"indirect args map");
        const auto* commandData=static_cast<const UINT*>(mapped);
        for(UINT command=0;command<indirectCount;++command){
            const UINT base=command*8;
            indirectBad+=commandData[base]!=command||commandData[base+1]!=1||commandData[base+2]!=1||commandData[base+3]!=1;
        }
        argsReadback->Unmap(0,nullptr);
    }
    if(mode.hdrAlias){
        check(aliasReadback->Map(0,nullptr,&mapped),"alias texture map");
        const auto* aliasData=static_cast<const uint8_t*>(mapped);
        for(UINT y=0;y<kAliasMip0Width;++y)for(UINT x=0;x<kAliasMip0Width;++x){
            UINT value=0;std::memcpy(&value,aliasData+aliasFootprints[0].Offset+y*aliasFootprints[0].Footprint.RowPitch+x*4,4);
            aliasBad+=value!=aliasMip0Value(x,y,frames-1);
        }
        for(UINT y=0;y<kAliasMip1Width;++y)for(UINT x=0;x<kAliasMip1Width;++x){
            UINT value=0;std::memcpy(&value,aliasData+aliasFootprints[1].Offset+y*aliasFootprints[1].Footprint.RowPitch+x*4,4);
            aliasBad+=value!=aliasMip1Value(x,y,frames-1);
        }
        aliasReadback->Unmap(0,nullptr);
        check(hdrReadback->Map(0,nullptr,&mapped),"HDR sample map");
        const auto* hdrData=static_cast<const uint8_t*>(mapped);
        check(auxiliaryReadback->Map(0,nullptr,&mapped),"auxiliary sample map");
        const auto* auxData=static_cast<const uint8_t*>(mapped);
        for(UINT y=0;y<4;++y)for(UINT x=0;x<4;++x){
            uint16_t hdr[4]{},aux[4]{};
            std::memcpy(hdr,hdrData+y*256+x*8,sizeof(hdr));std::memcpy(aux,auxData+y*256+x*8,sizeof(aux));
            const uint16_t hdrRed[4]={0x3000,0x3200,0x3400,0x3500};
            aliasBad+=hdr[0]!=hdrRed[x]||hdr[1]!=uint16_t(0x3400+y*0x100)||hdr[2]!=0x3800||hdr[3]!=0x3c00;
            aliasBad+=aux[0]!=uint16_t(0x3800+x*0x80)||aux[1]!=uint16_t(0x3a00+y*0x80)||aux[2]!=0x3400||aux[3]!=0x3c00;
        }
        auxiliaryReadback->Unmap(0,nullptr);hdrReadback->Unmap(0,nullptr);
    }
    std::printf("DESCRIPTOR_CHECK errors=%u dispatch_tags=%u copied_slots=%llu draws=%llu heap_slots=%u\n",descriptorBad,workload,static_cast<unsigned long long>(descriptorCopies),static_cast<unsigned long long>(drawCalls),heapSlots);
    std::printf("INDIRECT_CHECK errors=%u commands=%llu workers=%u\n",indirectBad,static_cast<unsigned long long>(indirectCommands),workerCount);
    std::printf("ALIAS_CHECK errors=%u passes=%llu\n",aliasBad,static_cast<unsigned long long>(aliasPasses));
    std::printf("BVH_CHECK ray_errors=%u reflection_errors=%u dynamic_errors=%u total=1024 previous_tick_matches=%u initial_material_matches=%u (first64)\n",rayBad,reflectionBad,dynamicBad,previousMatches,initialMatches);
    check(patternReadback->Map(0,nullptr,&mapped),"pattern map");UINT bad=0,zeros=0;
    for(UINT y=0;y<32;++y) for(UINT x=0;x<32;++x){UINT val=0;std::memcpy(&val,static_cast<uint8_t*>(mapped)+pfp.Offset+y*pfp.Footprint.RowPitch+x*4,4);if(val!=((x+17*y+13*(frames-1))&255))++bad;if(val==0)++zeros;}
    std::printf("PATTERN_CHECK errors=%u zeros=%u\n",bad,zeros);
    patternReadback->Unmap(0,nullptr);check(readback->Map(0,nullptr,&mapped),"color map");const auto* pixels=static_cast<uint8_t*>(mapped)+fp.Offset;uint64_t hash=14695981039346656037ull;UINT changed=0;
    for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x){const auto* p=pixels+y*fp.Footprint.RowPitch+x*4;for(UINT c=0;c<4;++c){hash^=p[c];hash*=1099511628211ull;}if(p[0]!=120||p[1]!=171||p[2]!=214)++changed;}
    saveBmp("frame.bmp",pixels,fp.Footprint.RowPitch);readback->Unmap(0,nullptr);
    std::sort(samples.begin(),samples.end());const double n=static_cast<double>(samples.size());
    const double medianMs=samples.empty()?0:samples[samples.size()/2];
    const double p95Ms=samples.empty()?0:samples[static_cast<size_t>((n-1)*.95)];
    const double recordAvg=n?recordTotal/n:0;
    const double submitAvg=n?submitTotal/n:0;
    const double presentAvg=n?presentTotal/n:0;
    const double updateAvg=n?updateTotal/n:0;
    const double computeAvg=n?computeTotal/n:0;
    const double graphicsAvg=n?graphicsTotal/n:0;
    UINT d3dDebugErrors=0;
#ifndef DEMO_XBOX
    if(infoQueue.get()){
        const UINT64 msgCount=infoQueue->GetNumStoredMessages();
        for(UINT64 mi=0;mi<msgCount;++mi){
            SIZE_T len=0;
            if(SUCCEEDED(infoQueue->GetMessage(mi,nullptr,&len)) && len>0){
                std::vector<uint8_t> buf(len);
                auto* msg=reinterpret_cast<D3D12_MESSAGE*>(buf.data());
                if(SUCCEEDED(infoQueue->GetMessage(mi,msg,&len)) &&
                   (msg->Severity==D3D12_MESSAGE_SEVERITY_CORRUPTION || msg->Severity==D3D12_MESSAGE_SEVERITY_ERROR)){
                    ++d3dDebugErrors;
                    std::fprintf(stderr,"D3D12_DEBUG[%d]: %s\n",static_cast<int>(msg->ID),msg->pDescription?msg->pDescription:"");
                }
            }
        }
        std::printf("D3D12_DEBUG_CHECK errors=%u total_messages=%llu\n",d3dDebugErrors,static_cast<unsigned long long>(msgCount));
    }
#endif
    const bool passed=!(bad||rayBad||reflectionBad||dynamicBad||descriptorBad||indirectBad||aliasBad||d3dDebugErrors||
        clusterWorkload.clusterErrors||clusterWorkload.ownershipErrors||clusterWorkload.lifecycleErrors||
        changed<1000||(presentMode&&presentCount!=frames)||(mode.asyncCompute&&queueHandoffs!=frames));
    std::printf("PRESENT_CHECK presents=%u uma_color_rt=%u\n",presentCount,useUmaColorRt?1u:0u);
    std::printf("QUEUE_CHECK async=%u handoffs=%llu handoff_avg_ms=%.3f\n",mode.asyncCompute?1u:0u,static_cast<unsigned long long>(queueHandoffs),n?queueHandoffTotal/n:0);
    std::printf("RESULT frames=%u measured=%zu median_ms=%.3f p95_ms=%.3f record_avg_ms=%.3f submit_avg_ms=%.3f pattern_bad=%u non_sky=%u hash=%016llx\n",frames,samples.size(),medianMs,p95Ms,recordAvg,submitAvg,bad,changed,static_cast<unsigned long long>(hash));
    std::printf("PHASE update_avg_ms=%.3f compute_avg_ms=%.3f graphics_avg_ms=%.3f present_avg_ms=%.3f gpu_exec_avg_ms=%.3f\n",updateAvg,computeAvg,graphicsAvg,presentAvg,gpuExecAvg);
    std::printf("STRESS command_lists=%llu indirect_commands=%llu alias_passes=%llu worker_threads=%u\n",static_cast<unsigned long long>(commandLists),static_cast<unsigned long long>(indirectCommands),static_cast<unsigned long long>(aliasPasses),workerCount);
    std::printf("CLUSTER_CHECK errors=%u ownership_errors=%u lifecycle_errors=%u dispatches=%llu feedback_roundtrips=%llu stream_generations=%llu resources=%llu/%llu\n",
        clusterWorkload.clusterErrors,clusterWorkload.ownershipErrors,clusterWorkload.lifecycleErrors,
        static_cast<unsigned long long>(clusterWorkload.clusterDispatches),
        static_cast<unsigned long long>(clusterWorkload.feedbackRoundtrips),
        static_cast<unsigned long long>(clusterWorkload.streamingGenerations),
        static_cast<unsigned long long>(clusterWorkload.retired.createdCount),
        static_cast<unsigned long long>(clusterWorkload.retired.retiredCount));
    writeDemoResult({
        mode.label,
#ifdef DEMO_XBOX
        "xbox",
#else
        "pc",
#endif
        presentMode,passed,frames,samples.size(),workload,presentCount,
        useUmaBlocks,useUmaTexture,useUmaColorRt,useUmaTexture&&tiled,
        rayBad,reflectionBad,dynamicBad,bad,descriptorBad,changed,
        mode.churn,heapSlots,descriptorCopies,drawCalls,mode.asyncCompute,queueHandoffs,
        medianMs,p95Ms,recordAvg,submitAvg,presentAvg,updateAvg,computeAvg,graphicsAvg,n?queueHandoffTotal/n:0,
        hash,
        indirectBad,aliasBad,indirectCommands,commandLists,aliasPasses,workerCount,
        samples.empty()?0:samples[static_cast<size_t>((n-1)*.99)],
        n?descriptorUpdateTotal/n:0,n?queueSubmitTotal/n:0,n?fenceWaitTotal/n:0,n?indirectRecordTotal/n:0,
        clusterWorkload.clusterErrors,clusterWorkload.ownershipErrors,clusterWorkload.lifecycleErrors,
        clusterWorkload.clusterDispatches,clusterWorkload.nullDescriptorsBound,
        clusterWorkload.staticTableBinds,clusterWorkload.streamingTableBinds,clusterWorkload.dynamicTableBinds,
        clusterWorkload.layout.churn?6u:3u,clusterWorkload.ownershipHandoffs,clusterWorkload.feedbackRoundtrips,
        clusterWorkload.streamingGenerations,clusterWorkload.retired.createdCount,clusterWorkload.retired.retiredCount,
        clusterWorkload.cpuUmaTexUpdates,clusterWorkload.cpuUmaBufUpdates,
        n?clusterRecordTotal/n:0,n?feedbackReadbackTotal/n:0,
        gpuExecAvg
    });
    // The mapped title CRT may not flush stdout during host teardown.
    std::fflush(stdout);
    return passed?0:1;
}
int main(int argc,char** argv){std::printf("RUN_ID pid=%lu\n",GetCurrentProcessId());std::fflush(stdout);try{unsigned frames=60,work=4;wchar_t opt[16]{};if(GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_FRAMES",opt,16))frames=static_cast<unsigned>(_wtoi(opt));if(GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_DISPATCHES",opt,16))work=static_cast<unsigned>(_wtoi(opt));/* A hosted EXE can see the host's CRT argv. Only consume numeric demo args. */if(argc>1 && argv[1][0]>='0' && argv[1][0]<='9'){frames=static_cast<unsigned>(std::atoi(argv[1]));if(argc>2)work=static_cast<unsigned>(std::atoi(argv[2]));}if(frames<8||frames>4096||work<1||work>1000)return 2;return run(frames,work);}catch(const std::exception& e){std::fprintf(stderr,"ERROR %s\n",e.what());return 2;}}
