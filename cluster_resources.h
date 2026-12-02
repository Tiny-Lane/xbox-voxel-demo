#pragma once
// Thin RAII resource/upload helpers and fence-gated retirement for UMA and discrete heaps,
// plus direct D3D12 descriptor view writers.
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>
#include "cluster_data.h"

namespace demo_cluster {

struct RetiredEntry {
    uint64_t retireFence = 0;
#ifdef DEMO_XBOX
    // Declared before COM resources so reverse destruction releases ID3D12Resource before VirtualFree.
    XboxMemory mem;
    Obj<XGTextureAddressComputer> xg;
#endif
    Obj<ID3D12Resource> resource;
    Obj<ID3D12Resource> staging;
    void releaseNow() {
        resource = {};
        staging = {};
#ifdef DEMO_XBOX
        xg = {};
        mem.reset();
#endif
    }
};

struct RetiredResourceQueue {
    std::vector<RetiredEntry> entries;
    uint64_t createdCount = 0;
    uint64_t retiredCount = 0;

    void enqueue(RetiredEntry&& e) { entries.push_back(std::move(e)); }

    void drain(uint64_t completedFence) {
        size_t keep = 0;
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].retireFence <= completedFence) {
                entries[i].releaseNow();
                ++retiredCount;
            } else {
                if (keep != i) entries[keep] = std::move(entries[i]);
                ++keep;
            }
        }
        entries.resize(keep);
    }

    void drainAll() {
        for (auto& e : entries) { e.releaseNow(); ++retiredCount; }
        entries.clear();
    }
};

struct ManagedBuffer {
#ifdef DEMO_XBOX
    XboxMemory mem;
#endif
    Obj<ID3D12Resource> res;
    Obj<ID3D12Resource> staging;
    void* cpuPtr = nullptr;
    bool isUma = false;

    void create(ID3D12Device* dev, size_t bytes, bool uma, bool allowUav, bool needStaging,
                D3D12_RESOURCE_STATES initialState, const char* label) {
        res = {};
        staging = {};
        cpuPtr = nullptr;
#ifdef DEMO_XBOX
        mem.reset();
        isUma = uma;
        if (uma) {
            mem.allocate((bytes + 65535u) & ~size_t(65535u));
            cpuPtr = mem.p;
            auto bd = buffer(bytes, allowUav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
            check(dev->CreatePlacedResourceX(reinterpret_cast<UINT64>(cpuPtr), &bd, initialState, nullptr, OUT(res)), label);
            return;
        }
#else
        (void)uma;
        isUma = false;
#endif
        if (allowUav) {
            resource(dev, res, buffer(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), D3D12_HEAP_TYPE_DEFAULT, initialState, label);
            if (needStaging) resource(dev, staging, buffer(bytes), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "staging buf");
        } else {
            resource(dev, res, buffer(bytes), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, label);
        }
    }

    bool writeCpuRange(size_t offsetBytes, const void* data, size_t bytes, uint64_t& cpuUmaBufUpdates) {
        if (isUma) {
            std::memcpy(static_cast<uint8_t*>(cpuPtr) + offsetBytes, data, bytes);
            ++cpuUmaBufUpdates;
            return false;
        }
        ID3D12Resource* dst = staging.get() ? staging.get() : res.get();
        void* p = nullptr;
        check(dst->Map(0, nullptr, &p), "buffer map");
        std::memcpy(static_cast<uint8_t*>(p) + offsetBytes, data, bytes);
        dst->Unmap(0, nullptr);
        return staging.get() != nullptr;
    }

    RetiredEntry detachForRetire(uint64_t fenceVal) {
        RetiredEntry e{};
        e.retireFence = fenceVal;
        e.resource = std::move(res);
        e.staging = std::move(staging);
#ifdef DEMO_XBOX
        e.mem = std::move(mem);
#endif
        cpuPtr = nullptr;
        return e;
    }
};

struct ManagedTex2D {
#ifdef DEMO_XBOX
    XboxMemory mem;
    Obj<XGTextureAddressComputer> xg;
#endif
    Obj<ID3D12Resource> res;
    Obj<ID3D12Resource> staging;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[2]{};
    UINT width = 0, height = 0;
    UINT16 mips = 1;
    bool isUma = false, initializedGpu = false;

    void create(ID3D12Device* dev, UINT w, UINT h, UINT16 mipCount, bool uma, bool tiled,
                bool allowUav, bool needStaging, D3D12_RESOURCE_STATES initialState, const char* label) {
        res = {};
        staging = {};
        width = w; height = h; mips = mipCount; initializedGpu = false;
        const auto flags = allowUav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
#ifdef DEMO_XBOX
        xg = {};
        mem.reset();
        isUma = uma;
        if (uma) {
            XG_RESOURCE_DESC xd{};
            xd.Dimension = XG_RESOURCE_DIMENSION_TEXTURE2D;
            xd.Width = w; xd.Height = h; xd.DepthOrArraySize = 1; xd.MipLevels = mipCount;
            xd.Format = XG_FORMAT_R32_UINT; xd.SampleDesc.Count = 1;
            xd.Layout = tiled ? XG_TEXTURE_LAYOUT_SWIZZLE_MODE_64KB_S : XG_TEXTURE_LAYOUT_SWIZZLE_MODE_LINEAR;
            check(XGCreateTextureComputer(&xd, &xg.p), "tex XG");
            XG_RESOURCE_LAYOUT xl{};
            check(xg->GetResourceLayout(&xl), "tex XG layout");
            mem.allocate(static_cast<SIZE_T>(xl.SizeBytes));
            auto td = texture(w, h, DXGI_FORMAT_R32_UINT, flags, mipCount);
            td.Layout = tiled ? D3D12XBOX_TEXTURE_LAYOUT_SWIZZLE_MODE_64KB_S : D3D12XBOX_TEXTURE_LAYOUT_SWIZZLE_MODE_LINEAR;
            check(dev->CreatePlacedResourceX(reinterpret_cast<UINT64>(mem.p), &td, initialState, nullptr, OUT(res)), label);
            initializedGpu = true;
            return;
        }
#else
        (void)uma; (void)tiled; isUma = false;
#endif
        auto td = texture(w, h, DXGI_FORMAT_R32_UINT, flags, mipCount);
        resource(dev, res, td, D3D12_HEAP_TYPE_DEFAULT, needStaging ? D3D12_RESOURCE_STATE_COPY_DEST : initialState, label);
        if (needStaging) {
            UINT64 totalBytes = 0;
            dev->GetCopyableFootprints(&td, 0, mipCount, 0, fp, nullptr, nullptr, &totalBytes);
            resource(dev, staging, buffer(totalBytes), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "staging tex");
        }
    }

    bool writeCpuMips(const uint32_t* mip0, const uint32_t* mip1, uint64_t& cpuUmaTexUpdates) {
#ifdef DEMO_XBOX
        if (isUma) {
            check(xg->CopyIntoSubresource(mem.p, 0, 0, mip0, width * 4u, width * height * 4u), "XG copy mip0");
            if (mips > 1 && mip1) {
                const UINT w1 = width / 2u, h1 = height / 2u;
                check(xg->CopyIntoSubresource(mem.p, 0, 1, mip1, w1 * 4u, w1 * h1 * 4u), "XG copy mip1");
            }
            ++cpuUmaTexUpdates;
            return false;
        }
#else
        (void)cpuUmaTexUpdates;
#endif
        void* p = nullptr;
        check(staging->Map(0, nullptr, &p), "tex staging map");
        auto* dst = static_cast<uint8_t*>(p);
        for (UINT y = 0; y < height; ++y)
            std::memcpy(dst + fp[0].Offset + SIZE_T(y) * fp[0].Footprint.RowPitch, mip0 + SIZE_T(y) * width, width * 4u);
        if (mips > 1 && mip1) {
            const UINT w1 = width / 2u, h1 = height / 2u;
            for (UINT y = 0; y < h1; ++y)
                std::memcpy(dst + fp[1].Offset + SIZE_T(y) * fp[1].Footprint.RowPitch, mip1 + SIZE_T(y) * w1, w1 * 4u);
        }
        staging->Unmap(0, nullptr);
        return true;
    }

    void recordUpload(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES finalState) {
        if (isUma || !staging.get()) return;
        if (initializedGpu) transition(cmd, res.get(), finalState, D3D12_RESOURCE_STATE_COPY_DEST);
        for (UINT16 m = 0; m < mips; ++m) {
            D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
            src.pResource = staging.get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp[m];
            dst.pResource = res.get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = m;
            cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        }
        transition(cmd, res.get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
        initializedGpu = true;
    }

    RetiredEntry detachForRetire(uint64_t fenceVal) {
        RetiredEntry e{};
        e.retireFence = fenceVal;
        e.resource = std::move(res);
        e.staging = std::move(staging);
#ifdef DEMO_XBOX
        e.xg = std::move(xg);
        e.mem = std::move(mem);
#endif
        initializedGpu = false;
        return e;
    }
};

// Direct D3D12 descriptor helpers (no intermediate descriptor caches or wrappers).
static inline void writeNullCbv(ID3D12Device* dev, D3D12_CPU_DESCRIPTOR_HANDLE dst, uint64_t& nullCount) {
    dev->CreateConstantBufferView(nullptr, dst); ++nullCount;
}
static inline void writeCbv(ID3D12Device* dev, ID3D12Resource* buf, UINT64 offsetBytes, D3D12_CPU_DESCRIPTOR_HANDLE dst) {
    D3D12_CONSTANT_BUFFER_VIEW_DESC d{buf->GetGPUVirtualAddress() + offsetBytes, kCbvStride};
    dev->CreateConstantBufferView(&d, dst);
}
static inline void writeUintBufSrv(ID3D12Device* dev, ID3D12Resource* buf, UINT64 firstElem, UINT numElems,
                                   D3D12_CPU_DESCRIPTOR_HANDLE dst) {
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Format = DXGI_FORMAT_UNKNOWN; d.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Buffer.FirstElement = firstElem; d.Buffer.NumElements = numElems; d.Buffer.StructureByteStride = 4;
    dev->CreateShaderResourceView(buf, &d, dst);
}
static inline void writeNullUintBufSrv(ID3D12Device* dev, D3D12_CPU_DESCRIPTOR_HANDLE dst, uint64_t& nullCount) {
    writeUintBufSrv(dev, nullptr, 0, 1, dst); ++nullCount;
}
static inline void writeUintTexSrv(ID3D12Device* dev, ID3D12Resource* tex, UINT mostDetailedMip, UINT mipLevels,
                                   D3D12_CPU_DESCRIPTOR_HANDLE dst) {
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Format = DXGI_FORMAT_R32_UINT; d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Texture2D.MostDetailedMip = mostDetailedMip; d.Texture2D.MipLevels = mipLevels;
    dev->CreateShaderResourceView(tex, &d, dst);
}
static inline void writeNullUintTexSrv(ID3D12Device* dev, D3D12_CPU_DESCRIPTOR_HANDLE dst, uint64_t& nullCount) {
    writeUintTexSrv(dev, nullptr, 0, 1, dst); ++nullCount;
}
static inline void writeRawBufUav(ID3D12Device* dev, ID3D12Resource* buf, UINT numWords, D3D12_CPU_DESCRIPTOR_HANDLE dst) {
    D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
    d.Format = DXGI_FORMAT_R32_TYPELESS; d.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    d.Buffer.NumElements = numWords; d.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
    dev->CreateUnorderedAccessView(buf, nullptr, &d, dst);
}
static inline void writeNullRawBufUav(ID3D12Device* dev, D3D12_CPU_DESCRIPTOR_HANDLE dst, uint64_t& nullCount) {
    writeRawBufUav(dev, nullptr, 1, dst); ++nullCount;
}
static inline void writeUintTexUav(ID3D12Device* dev, ID3D12Resource* tex, UINT mipSlice, D3D12_CPU_DESCRIPTOR_HANDLE dst) {
    D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
    d.Format = DXGI_FORMAT_R32_UINT; d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    d.Texture2D.MipSlice = mipSlice;
    dev->CreateUnorderedAccessView(tex, nullptr, &d, dst);
}

} // namespace demo_cluster

