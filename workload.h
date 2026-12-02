#pragma once
// Game-side workload configuration only. No process runner or telemetry consumer.
struct WorkloadMode {
    wchar_t name[32]{L'u',L'm',L'a',L'-',L't',L'i',L'l',L'e',L'd',0};
    char label[32]{"uma-tiled"};
    bool umaBuffer=false,umaTexture=false,umaColor=false,tiled=false;
    bool churn=false,asyncCompute=false;
    bool is(const wchar_t* n)const{return wcscmp(name,n)==0;}
    void read(){
        wchar_t input[32]{};
        DWORD n=GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_MODE",input,32);
        if(n>=32)throw std::runtime_error("mode too long");
        if(n)wcscpy_s(name,input);
        size_t written=0;
        if(wcstombs_s(&written,label,sizeof(label),name,_TRUNCATE))throw std::runtime_error("mode encoding");
        churn=is(L"descriptor-churn")||is(L"uma-descriptor-churn");
        asyncCompute=is(L"async-compute")||is(L"uma-async-compute");
        umaColor=is(L"uma-tex-linear")||is(L"uma-tex-tiled");
        umaTexture=umaColor||is(L"uma-linear")||is(L"uma-tiled")||is(L"uma-descriptor-churn")||is(L"uma-async-compute");
        umaBuffer=is(L"uma-buffer")||(umaTexture&&!umaColor);
        tiled=umaTexture&&!is(L"uma-linear")&&!is(L"uma-tex-linear");
        if(!is(L"standard")&&!umaBuffer&&!umaTexture&&!churn&&!asyncCompute)throw std::runtime_error("unknown mode");
    }
};
static constexpr UINT kRayCheckBytes=16384;
static uint32_t tagValue(UINT index){return 0xc0010000u^(index*37u);}
