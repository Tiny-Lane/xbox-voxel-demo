// Original diagnostic plugin; uses the public BoxPCXS hook ABI, no title patches.
#include "common/title_hooks_abi.h"
#include <cstdio>

namespace {
void __cdecl InstallXMem(HMODULE title,const BoxPcXsXMemHostApiV1* host) {
    if (!title || !host || host->structSize < sizeof(*host)) return;
    if (host->traceLine) host->traceLine("[XboxVoxelDemo] XMem hook installed");
    wchar_t path[32768]{};
    DWORD n=GetEnvironmentVariableW(L"XBOX_VOXEL_DEMO_HOOK_LOG",path,32768);
    if (!n || n>=32768) return;
    FILE* f=nullptr;
    if (_wfopen_s(&f,path,L"wb")==0 && f) {
        std::fprintf(f,"XBOX_VOXEL_DEMO_HOOK_OK abi=1 title=%p host_size=%u\n",static_cast<void*>(title),host->structSize);
        std::fclose(f);
    }
}
const BoxPcXsTitleHooksV1 hooks{
    kBoxPcXsTitleHooksAbiVersion, sizeof(BoxPcXsTitleHooksV1), "XboxVoxelDemo",
    nullptr, &InstallXMem, nullptr, nullptr, nullptr
};
}
extern "C" __declspec(dllexport) const BoxPcXsTitleHooksV1* __cdecl
BoxPcXsGetTitleHooksV1(uint32_t version) {
    return version==kBoxPcXsTitleHooksAbiVersion ? &hooks : nullptr;
}
