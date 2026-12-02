#pragma once
#include <algorithm>
// Game-side workload configuration only. No process runner or telemetry consumer.
struct WorkloadMode {
    wchar_t name[32]{L'u',L'm',L'a',L'-',L't',L'i',L'l',L'e',L'd',0};
    char label[32]{"uma-tiled"};
    bool umaBuffer=false,umaTexture=false,umaColor=false,tiled=false;
    bool churn=false,asyncCompute=false;
    bool indirectBatch=false,hdrAlias=false,multiList=false;
    bool is(const wchar_t* n)const{return wcscmp(name,n)==0;}
    void read(){
        wchar_t input[32]{};
        DWORD n=GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_MODE",input,32);
        if(n>=32)throw std::runtime_error("mode too long");
        if(n)wcscpy_s(name,input);
        size_t written=0;
        if(wcstombs_s(&written,label,sizeof(label),name,_TRUNCATE))throw std::runtime_error("mode encoding");
        const bool heavy=is(L"heavy-stress")||is(L"uma-heavy-stress");
        indirectBatch=is(L"indirect-batch")||is(L"uma-indirect-batch")||heavy;
        hdrAlias=is(L"hdr-alias")||is(L"uma-hdr-alias")||heavy;
        multiList=heavy;
        churn=is(L"descriptor-churn")||is(L"uma-descriptor-churn")||heavy;
        asyncCompute=is(L"async-compute")||is(L"uma-async-compute")||heavy;
        umaColor=is(L"uma-tex-linear")||is(L"uma-tex-tiled");
        umaTexture=umaColor||is(L"uma-linear")||is(L"uma-tiled")||is(L"uma-descriptor-churn")||is(L"uma-async-compute")||is(L"uma-hdr-alias")||is(L"uma-heavy-stress");
        umaBuffer=is(L"uma-buffer")||is(L"uma-indirect-batch")||is(L"uma-hdr-alias")||is(L"uma-heavy-stress")||(umaTexture&&!umaColor);
        tiled=umaTexture&&!is(L"uma-linear")&&!is(L"uma-tex-linear");
        const bool known=is(L"standard")||is(L"uma-buffer")||is(L"uma-tex-linear")||is(L"uma-tex-tiled")||
            is(L"uma-linear")||is(L"uma-tiled")||is(L"descriptor-churn")||is(L"uma-descriptor-churn")||
            is(L"async-compute")||is(L"uma-async-compute")||indirectBatch||hdrAlias||heavy;
        if(!known)throw std::runtime_error("unknown mode");
    }
    UINT indirectCount(UINT workload)const{return indirectBatch?std::clamp(workload*8u,32u,128u):0u;}
    UINT workerCount(UINT workload)const{return multiList?std::clamp(workload,4u,8u):0u;}
    UINT drawChunkCount()const{return multiList?320u:64u;}
    // Realistic multi-table cluster, streaming lifecycle, and ownership cadence shared by PC and Xbox.
    UINT staticDrawChunkCount()const{return churn?(multiList?80u:16u):0u;}
    UINT streamingDrawChunkCount()const{return churn?(multiList?64u:16u):0u;}
    UINT compactClusterCount()const{return churn?(multiList?32u:16u):0u;}
    UINT staticCompactCount()const{return churn?8u:0u;}
    UINT wideClusterCount()const{return churn?(multiList?24u:12u):0u;}
    UINT staticWideCount()const{return churn?4u:0u;}
    UINT streamingWideCount()const{return churn?(multiList?4u:2u):0u;}
    UINT atlasBatchCount()const{return churn?(multiList?16u:8u):0u;}
    UINT staticAtlasCount()const{return churn?(multiList?4u:2u):0u;}
    UINT streamingAtlasCount()const{return churn?(multiList?4u:2u):0u;}
    UINT streamEpochFrames()const{return 8u;}
    UINT ownershipEpochFrames()const{return 6u;}
    UINT biomeUpdateFrames()const{return 4u;}
    UINT descriptorRingFrames()const{return 3u;}
};
static constexpr UINT kRayCheckBytes=16384;
static uint32_t tagValue(UINT index){return 0xc0010000u^(index*37u);}
