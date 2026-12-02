#pragma once
// Shared CBV layouts, deterministic content generators, slot-assignment policies,
// and single-heap partition layout used identically by GPU descriptors and CPU oracle.
#include <algorithm>
#include <cstdint>
#include "workload.h"
#include "stress_passes.h"

namespace demo_cluster {

static constexpr UINT kDemoSrvCount = 8;
static constexpr UINT kDemoUavCount = 7;
static constexpr UINT kDemoCbvCount = 2;
static constexpr UINT kDemoGfxBase = 0;
static constexpr UINT kDemoUavBase = kDemoGfxBase + kDemoSrvCount;
static constexpr UINT kDemoCsBase = kDemoUavBase + kDemoUavCount;
static constexpr UINT kDemoCbvBase = kDemoCsBase + kDemoSrvCount;
static constexpr UINT kDemoBaseSlots = kDemoCbvBase + kDemoCbvCount;

static constexpr UINT kCompactTableSlots = 6;  // 1 CBV + 3 SRV + 2 UAV
static constexpr UINT kWideTableSlots = 24;    // 3 CBV + 17 SRV + 4 UAV
static constexpr UINT kAtlasTableSlots = 40;   // 4 CBV + 32 SRV + 4 UAV
static constexpr UINT kStagingScratchSlots = 40;
static constexpr UINT kCbvStride = 256;
static constexpr UINT kPageWords = 16384;      // 64 KiB page
static constexpr UINT kDynamicPages = 4;       // hot / warm / stream / cold
static constexpr UINT kTexSize = 64;
static constexpr UINT kTexMip1Size = 32;
static constexpr UINT kTemporalTexSize = 32;
static constexpr uint32_t kInitialFeedbackCarry = 0x13572468u;
static constexpr D3D12_RESOURCE_STATES kShaderReadState =
    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

struct FrameSceneCbv {
    float sunX, sunY, sunZ, sunScale;
    uint32_t frameTick, streamGen, feedbackCarry, frameSalt;
    uint32_t pad[56];
};
static_assert(sizeof(FrameSceneCbv) == kCbvStride);

struct ChunkMaterialCbv {
    uint32_t chunkId, detailFlags, chunkSalt, chunkPad;
    uint32_t pad[60];
};
static_assert(sizeof(ChunkMaterialCbv) == kCbvStride);

struct StaticWorldCbv {
    uint32_t worldMagic, blockCount, paletteStride, staticSalt;
    uint32_t pad[60];
};
static_assert(sizeof(StaticWorldCbv) == kCbvStride);

struct CompactCbv {
    uint32_t c0, c1, c2, c3, c4, c5, c6, c7;
    uint32_t pad[56];
};
static_assert(sizeof(CompactCbv) == kCbvStride);

struct ClusterParamsCbv {
    uint32_t clusterId, sampleOffset, nullMask, clusterSalt;
    uint32_t pad[60];
};
static_assert(sizeof(ClusterParamsCbv) == kCbvStride);

struct OptionalAtlasCbv {
    uint32_t atlasId, atlasScale, atlasMask, atlasSalt;
    uint32_t pad[60];
};
static_assert(sizeof(OptionalAtlasCbv) == kCbvStride);

struct PassRootConstants {
    uint32_t tick, index, journalOffset, flags;
};

static inline uint32_t makeFrameSalt(uint32_t tick, uint32_t carry) {
    return 0x51a70000u ^ (tick * 2654435761u) ^ carry;
}
static inline uint32_t makeChunkSalt(uint32_t chunkId, uint32_t epoch) {
    return 0x2c400000u ^ (chunkId * 131u) ^ (epoch * 53u);
}
static inline uint32_t paletteWord(uint32_t idx) {
    return 0x10203000u ^ (idx * 0x45d9f3bu);
}
static inline uint32_t staticLutTexel(uint32_t x, uint32_t y, uint32_t mip) {
    return 0x20000000u | (mip << 24) | (((y * 64u + x) * 197u + 17u) & 0x00ffffffu);
}
static inline uint32_t dynamicSceneWord(uint32_t page, uint32_t idx, uint32_t frame, uint32_t carry, uint32_t streamGen) {
    if (page == 0u) return mixHash32(0x30000000u ^ idx, frame ^ carry);
    if (page == 1u) return mixHash32(0x31000000u ^ idx, (frame / 4u) * 0x27d4eb2du);
    if (page == 2u) return mixHash32(0x32000000u ^ idx, streamGen * 0x165667b1u);
    return 0x33000000u ^ (idx * 0x85ebca6bu);
}
static inline uint32_t biomeTexel(uint32_t x, uint32_t y, uint32_t mip, uint32_t epoch) {
    return 0x40000000u | (mip << 24) | ((epoch & 0xffu) << 16) | ((x * 31u + y * 97u + epoch * 13u) & 0xffffu);
}
static inline uint32_t streamBufWord(uint32_t idx, uint32_t streamGen) {
    return 0x60000000u ^ (streamGen * 0x1b873593u) ^ (idx * 2654435761u);
}
static inline uint32_t streamTexel(uint32_t x, uint32_t y, uint32_t mip, uint32_t streamGen) {
    return 0x70000000u | (mip << 24) | ((streamGen & 0xffu) << 16) | ((x * 41u + y * 73u + streamGen * 29u) & 0xffffu);
}
static inline uint32_t ownerCpuInitA(uint32_t idx, uint32_t ownerEpoch, uint32_t carry) {
    return mixHash32(0x50000000u ^ idx, (ownerEpoch * 0x9e3779b9u) ^ carry);
}
static inline uint32_t ownerInitB(uint32_t idx) {
    return 0x51000000u ^ (idx * 0x2c1b3c6du);
}
static inline uint32_t temporalBufInit(uint32_t idx) {
    return 0x7a000000u ^ (idx * 0x5bd1e995u);
}
static inline uint32_t temporalTexInit(uint32_t x, uint32_t y) {
    return 0x7b000000u ^ ((y * 32u + x) * 0x27d4eb2du);
}

enum class BufSlotKind : uint8_t {
    Null = 0, StaticPalette, DynPage0, DynPage1, DynPage2, DynPage3,
    OwnerPage0, OwnerPage1, StreamChunk, TemporalPrev
};
enum class TexSlotKind : uint8_t {
    Null = 0, StaticLutMip0, StaticLutMip1, BiomeMip0, BiomeMip1,
    StreamMip0, StreamMip1, TemporalPrev
};

// Single authoritative slot-assignment policies shared by descriptor writers and CPU oracle.
static inline bool compactHasLiveTex(UINT cid, UINT staticCompact, UINT frame) {
    return (cid < staticCompact) ? ((cid % 2u) == 0u) : (cid == staticCompact || ((cid + frame) % 3u) != 0u);
}
static inline bool compactHasLiveUav(UINT cid, UINT staticCompact, UINT frame) {
    return (cid < staticCompact) ? ((cid % 3u) != 2u) : (cid == staticCompact || ((cid + frame) % 3u) != 1u);
}
static inline bool wideHasNullStaticCbv(UINT tier, UINT cid, UINT frame) {
    return (tier < 2u) ? ((cid % 5u) == 4u) : (((cid + frame) % 5u) == 4u);
}
static inline bool wideHasLiveScratchUav(UINT tier, UINT cid, UINT staticWide, UINT frame) {
    if (tier == 0u) return (cid % 2u) == 0u;
    if (tier == 1u) return cid == staticWide || ((cid % 2u) == 0u);
    return ((cid + frame) % 3u) != 2u;
}
static inline bool atlasHasNullOptCbv(UINT bid) { return (bid & 1u) != 0u; }
static inline bool atlasHasLiveOptUav(UINT bid) { return (bid & 1u) == 0u; }

static inline BufSlotKind wideOptBufKind(UINT tier, UINT cid, UINT frame, UINT slot) {
    const UINT key = (tier < 2u) ? (cid * 5u + slot * 3u) : (cid * 5u + slot * 3u + frame);
    switch (key % 8u) {
        case 0u: case 5u: return BufSlotKind::Null;
        case 1u: return BufSlotKind::StaticPalette;
        case 2u: return BufSlotKind::DynPage0;
        case 3u: return BufSlotKind::DynPage1;
        case 4u: return (tier >= 1u) ? BufSlotKind::StreamChunk : BufSlotKind::DynPage3;
        case 6u: return BufSlotKind::OwnerPage0;
        default: return (tier == 2u) ? BufSlotKind::TemporalPrev : BufSlotKind::DynPage2;
    }
}
static inline TexSlotKind wideOptTexKind(UINT tier, UINT cid, UINT frame, UINT slot) {
    const UINT key = (tier < 2u) ? (cid * 7u + slot * 5u) : (cid * 7u + slot * 5u + frame);
    switch (key % 7u) {
        case 0u: case 4u: return TexSlotKind::Null;
        case 1u: return TexSlotKind::StaticLutMip0;
        case 2u: return TexSlotKind::BiomeMip1;
        case 3u: return (tier >= 1u) ? TexSlotKind::StreamMip0 : TexSlotKind::StaticLutMip1;
        case 5u: return (tier >= 1u) ? TexSlotKind::StreamMip1 : TexSlotKind::BiomeMip0;
        default: return (tier == 2u) ? TexSlotKind::TemporalPrev : TexSlotKind::BiomeMip0;
    }
}
static inline BufSlotKind atlasBufKind(UINT tier, UINT bid, UINT frame, UINT slot) {
    const UINT key = (tier < 2u) ? (bid * 17u + slot * 7u + 1u) : (bid * 17u + slot * 7u + frame * 3u + 1u);
    switch (key % 11u) {
        case 0u: case 4u: case 8u: return BufSlotKind::Null;
        case 1u: return BufSlotKind::StaticPalette;
        case 2u: return BufSlotKind::DynPage0;
        case 3u: return BufSlotKind::DynPage1;
        case 5u: return BufSlotKind::DynPage2;
        case 6u: return BufSlotKind::DynPage3;
        case 7u: return BufSlotKind::OwnerPage0;
        case 9u: return BufSlotKind::OwnerPage1;
        default:
            if (tier == 2u) return ((slot & 1u) != 0u) ? BufSlotKind::TemporalPrev : BufSlotKind::StreamChunk;
            return (tier == 1u) ? BufSlotKind::StreamChunk : BufSlotKind::StaticPalette;
    }
}
static inline TexSlotKind atlasTexKind(UINT tier, UINT bid, UINT frame, UINT slot) {
    const UINT key = (tier < 2u) ? (bid * 13u + slot * 5u + 2u) : (bid * 13u + slot * 5u + frame * 5u + 2u);
    switch (key % 9u) {
        case 0u: case 3u: case 7u: return TexSlotKind::Null;
        case 1u: return TexSlotKind::StaticLutMip0;
        case 2u: return TexSlotKind::StaticLutMip1;
        case 4u: return TexSlotKind::BiomeMip0;
        case 5u: return TexSlotKind::BiomeMip1;
        case 6u: return (tier >= 1u) ? TexSlotKind::StreamMip0 : TexSlotKind::StaticLutMip0;
        default:
            if (tier == 2u) return ((slot & 1u) != 0u) ? TexSlotKind::TemporalPrev : TexSlotKind::StreamMip1;
            return (tier == 1u) ? TexSlotKind::StreamMip1 : TexSlotKind::BiomeMip1;
    }
}

// Single shader-visible heap split into base, immutable static, streaming, and 3-frame dynamic ring partitions.
struct ClusterHeapLayout {
    bool churn = false;
    UINT workload = 0, drawChunks = 0, staticChunks = 0, streamChunks = 0, dynChunks = 0;
    UINT compactCount = 0, staticCompact = 0, dynCompact = 0;
    UINT wideCount = 0, staticWide = 0, streamWide = 0, dynWide = 0;
    UINT atlasCount = 0, staticAtlas = 0, streamAtlas = 0, dynAtlas = 0;
    UINT ringFrames = 3;

    UINT staticChunkBase = 0, staticCompactBase = 0, staticWideBase = 0, staticAtlasBase = 0;
    UINT streamChunkBase = 0, streamWideBase = 0, streamAtlasBase = 0;
    UINT ringStart = 0, ringSliceSlots = 0;
    UINT ringCoreCsOff = 0, ringDynChunkOff = 0, ringDynCompactOff = 0;
    UINT ringOwnershipOff = 0, ringFeedbackOff = 0, ringDynWideOff = 0, ringDynAtlasOff = 0;
    UINT totalSlots = kDemoBaseSlots;

    void configure(const WorkloadMode& mode, UINT dispatches) {
        churn = mode.churn;
        workload = dispatches;
        drawChunks = mode.drawChunkCount();
        ringFrames = mode.descriptorRingFrames();
        if (!churn) { totalSlots = kDemoBaseSlots; return; }

        staticChunks = mode.staticDrawChunkCount();
        streamChunks = mode.streamingDrawChunkCount();
        dynChunks = drawChunks - staticChunks - streamChunks;
        compactCount = mode.compactClusterCount();
        staticCompact = mode.staticCompactCount();
        dynCompact = compactCount - staticCompact;
        wideCount = mode.wideClusterCount();
        staticWide = mode.staticWideCount();
        streamWide = mode.streamingWideCount();
        dynWide = wideCount - staticWide - streamWide;
        atlasCount = mode.atlasBatchCount();
        staticAtlas = mode.staticAtlasCount();
        streamAtlas = mode.streamingAtlasCount();
        dynAtlas = atlasCount - staticAtlas - streamAtlas;

        constexpr UINT kPair = kDemoSrvCount + kDemoCbvCount;
        UINT cur = kDemoBaseSlots;
        staticChunkBase = cur;   cur += staticChunks * kPair;
        staticCompactBase = cur; cur += staticCompact * kCompactTableSlots;
        staticWideBase = cur;    cur += staticWide * kWideTableSlots;
        staticAtlasBase = cur;   cur += staticAtlas * kAtlasTableSlots;
        streamChunkBase = cur;   cur += streamChunks * kPair;
        streamWideBase = cur;    cur += streamWide * kWideTableSlots;
        streamAtlasBase = cur;   cur += streamAtlas * kAtlasTableSlots;
        ringStart = cur;

        UINT rel = 0;
        ringCoreCsOff = rel;     rel += workload * kPair;
        ringDynChunkOff = rel;   rel += dynChunks * kPair;
        ringDynCompactOff = rel; rel += dynCompact * kCompactTableSlots;
        ringOwnershipOff = rel;  rel += kCompactTableSlots;
        ringFeedbackOff = rel;   rel += kCompactTableSlots;
        ringDynWideOff = rel;    rel += dynWide * kWideTableSlots;
        ringDynAtlasOff = rel;   rel += dynAtlas * kAtlasTableSlots;
        ringSliceSlots = rel;
        totalSlots = ringStart + ringFrames * ringSliceSlots;
    }

    UINT ringBase(UINT frame) const { return ringStart + (frame % ringFrames) * ringSliceSlots; }
    UINT coreCsSrvSlot(UINT frame, UINT j) const { return ringBase(frame) + ringCoreCsOff + j * (kDemoSrvCount + kDemoCbvCount); }
    UINT coreCsCbvSlot(UINT frame, UINT j) const { return coreCsSrvSlot(frame, j) + kDemoSrvCount; }
    UINT chunkTier(UINT c) const { return (c < staticChunks) ? 0u : (c < staticChunks + streamChunks ? 1u : 2u); }
    UINT chunkSrvSlot(UINT frame, UINT c) const {
        constexpr UINT kPair = kDemoSrvCount + kDemoCbvCount;
        if (c < staticChunks) return staticChunkBase + c * kPair;
        if (c < staticChunks + streamChunks) return streamChunkBase + (c - staticChunks) * kPair;
        return ringBase(frame) + ringDynChunkOff + (c - staticChunks - streamChunks) * kPair;
    }
    UINT chunkCbvSlot(UINT frame, UINT c) const { return chunkSrvSlot(frame, c) + kDemoSrvCount; }
    UINT compactSlot(UINT frame, UINT cid) const {
        return (cid < staticCompact) ? (staticCompactBase + cid * kCompactTableSlots)
                                     : (ringBase(frame) + ringDynCompactOff + (cid - staticCompact) * kCompactTableSlots);
    }
    UINT ownershipStepSlot(UINT frame) const { return ringBase(frame) + ringOwnershipOff; }
    UINT feedbackReduceSlot(UINT frame) const { return ringBase(frame) + ringFeedbackOff; }
    UINT wideTier(UINT cid) const { return (cid < staticWide) ? 0u : (cid < staticWide + streamWide ? 1u : 2u); }
    UINT wideSlot(UINT frame, UINT cid) const {
        if (cid < staticWide) return staticWideBase + cid * kWideTableSlots;
        if (cid < staticWide + streamWide) return streamWideBase + (cid - staticWide) * kWideTableSlots;
        return ringBase(frame) + ringDynWideOff + (cid - staticWide - streamWide) * kWideTableSlots;
    }
    UINT atlasTier(UINT bid) const { return (bid < staticAtlas) ? 0u : (bid < staticAtlas + streamAtlas ? 1u : 2u); }
    UINT atlasSlot(UINT frame, UINT bid) const {
        if (bid < staticAtlas) return staticAtlasBase + bid * kAtlasTableSlots;
        if (bid < staticAtlas + streamAtlas) return streamAtlasBase + (bid - staticAtlas) * kAtlasTableSlots;
        return ringBase(frame) + ringDynAtlasOff + (bid - staticAtlas - streamAtlas) * kAtlasTableSlots;
    }

    CompactCbv makeCompactCbv(UINT cid, UINT frame, UINT streamGen, uint32_t carry, uint32_t salt) const {
        CompactCbv cb{};
        const bool isStatic = cid < staticCompact;
        const bool liveTex = compactHasLiveTex(cid, staticCompact, frame);
        const bool liveUav = compactHasLiveUav(cid, staticCompact, frame);
        cb.c0 = cid;
        cb.c1 = isStatic ? 0u : 1u;
        cb.c2 = (liveTex ? 0u : 1u) | (liveUav ? 0u : 2u);
        cb.c3 = isStatic ? (0x11000000u ^ (cid * 97u)) : (0x22000000u ^ (cid * 131u) ^ (frame * 17u));
        cb.c4 = isStatic ? 0u : frame;
        cb.c5 = isStatic ? 0u : streamGen;
        cb.c6 = isStatic ? 0u : carry;
        cb.c7 = isStatic ? (0x12340000u ^ cid) : salt;
        return cb;
    }

    ClusterParamsCbv makeWideCbv(UINT cid, UINT frame, UINT streamGen) const {
        const UINT tier = wideTier(cid);
        ClusterParamsCbv cb{};
        cb.clusterId = cid;
        cb.sampleOffset = (tier == 0u) ? (cid * 113u) : (tier == 1u ? (cid * 113u + streamGen * 37u) : (cid * 113u + frame * 29u));
        for (UINT b = 0; b < 4u; ++b) if (wideOptBufKind(tier, cid, frame, b) == BufSlotKind::Null) cb.nullMask |= (1u << b);
        for (UINT t = 0; t < 3u; ++t) if (wideOptTexKind(tier, cid, frame, t) == TexSlotKind::Null) cb.nullMask |= (1u << (4u + t));
        cb.clusterSalt = (tier == 0u) ? (0x31000000u ^ (cid * 71u))
                       : (tier == 1u ? (0x32000000u ^ (cid * 71u) ^ (streamGen * 19u)) : (0x33000000u ^ (cid * 71u) ^ (frame * 23u)));
        return cb;
    }

    ClusterParamsCbv makeAtlasCbv(UINT bid, UINT frame, UINT streamGen) const {
        const UINT tier = atlasTier(bid);
        ClusterParamsCbv cb{};
        cb.clusterId = bid;
        cb.sampleOffset = (tier == 0u) ? (bid * 149u) : (tier == 1u ? (bid * 149u + streamGen * 43u) : (bid * 149u + frame * 31u));
        for (UINT b = 0; b < 16u; ++b) if (atlasBufKind(tier, bid, frame, b) == BufSlotKind::Null) cb.nullMask |= (1u << b);
        for (UINT t = 0; t < 16u; ++t) if (atlasTexKind(tier, bid, frame, t) == TexSlotKind::Null) cb.nullMask |= (1u << (16u + t));
        cb.clusterSalt = (tier == 0u) ? (0x41000000u ^ (bid * 83u))
                       : (tier == 1u ? (0x42000000u ^ (bid * 83u) ^ (streamGen * 29u)) : (0x43000000u ^ (bid * 83u) ^ (frame * 37u)));
        return cb;
    }

    OptionalAtlasCbv makeOptAtlasCbv(UINT bid, UINT frame, UINT streamGen) const {
        const UINT tier = atlasTier(bid);
        OptionalAtlasCbv ob{};
        ob.atlasId = 0x80000000u | bid;
        ob.atlasScale = (tier == 0u) ? 7u : (tier == 1u ? (11u + streamGen) : (17u + frame));
        ob.atlasMask = (bid * 0x101u) ^ (tier << 16);
        ob.atlasSalt = (tier == 0u) ? (0x61000000u ^ (bid * 59u))
                     : (tier == 1u ? (0x62000000u ^ (bid * 59u) ^ (streamGen * 41u)) : (0x63000000u ^ (bid * 59u) ^ (frame * 47u)));
        return ob;
    }
};

} // namespace demo_cluster

