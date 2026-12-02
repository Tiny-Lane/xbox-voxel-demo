#pragma once
// Multi-table descriptor, UMA lifecycle, and CPU/GPU ownership workload coordinator.
// Delegates ABI/policy definitions to cluster_data.h, resources to cluster_resources.h,
// and exact CPU reference verification to cluster_oracle.h.
#include "cscompact.h"
#include "cswide.h"
#include "csatlas.h"
#include "cluster_data.h"
#include "cluster_resources.h"
#include "cluster_oracle.h"

namespace demo_cluster {

struct ClusterWorkload {
    ClusterHeapLayout layout;
    ClusterOracleState oracle;
    bool enabled = false, useUmaBuf = false, useUmaTex = false, tiledTex = false;
    UINT framesTotal = 0, blockCount = 0;
    UINT streamEpochFrames = 8, ownershipEpochFrames = 6, biomeUpdateFrames = 4;

    // Core CBVs active in all modes (including standard)
    ManagedBuffer frameCbvFixed, frameCbvRing, staticChunkCbvBuf;

    // Mixed-table compute pipelines (6, 24, and 40 descriptor slots)
    Obj<ID3D12RootSignature> compactRs, wideRs, atlasRs;
    Obj<ID3D12PipelineState> compactPso, widePso, atlasPso;
    Obj<ID3D12CommandAllocator> prepAlloc;
    Obj<ID3D12GraphicsCommandList> prepList;

    // Scene, ownership, ping-pong, streaming, and readback resources
    ManagedBuffer staticWorldCbvBuf, staticClusterCbvBuf, streamClusterCbvBuf, dynamicClusterCbvRing;
    ManagedBuffer staticOptAtlasCbvBuf, dynamicOptAtlasCbvRing, dynamicChunkCbvRing;
    ManagedBuffer staticPaletteBuf, dynamicSceneBuf, ownershipBuf, temporalBuf[2];
    ManagedBuffer staticWideOutBuf, staticScratchUav, atlasAuxBuf, atlasOptBuf;
    ManagedTex2D staticLutTex, dynamicBiomeTex, temporalTex[2], staticWideOutTex;

    ManagedBuffer streamChunkBuf, transientScratchUav;
    ManagedTex2D streamDetailTex;
    UINT activeStreamGen = UINT_MAX;
    RetiredResourceQueue retired;

    UINT frameJournalWords = 0;
    size_t journalBytes = 0;
    Obj<ID3D12Resource> clusterJournal, clusterJournalInit, clusterJournalReadback;
    Obj<ID3D12Resource> feedbackBuf, feedbackInit, feedbackReadback, ownershipReadback;

    bool needInitPrep = false, needBiomeCopy = false, needStreamTexCopy = false;
    bool needOwnerPage0Copy = false, needOwnerFullCopy = false;

    uint32_t currentCarry = kInitialFeedbackCarry;
    std::vector<uint32_t> frameCarries;
    std::vector<std::array<uint32_t, kFeedbackWords>> capturedFeedback;
    struct OwnershipSnapshot {
        UINT frame = 0;
        std::array<uint32_t, kOwnershipActiveSlots * 4u> words{};
    };
    std::vector<OwnershipSnapshot> capturedOwnership;
    std::vector<uint32_t> tmpPage, tmpMip0, tmpMip1;

    template<class Fn> void fillPage(Fn&& fn) {
        for (UINT i = 0; i < kPageWords; ++i) tmpPage[i] = fn(i);
    }
    template<class Fn> void fillMips(Fn&& fn) {
        for (UINT y = 0; y < kTexSize; ++y)
            for (UINT x = 0; x < kTexSize; ++x) tmpMip0[size_t(y) * kTexSize + x] = fn(x, y, 0u);
        for (UINT y = 0; y < kTexMip1Size; ++y)
            for (UINT x = 0; x < kTexMip1Size; ++x) tmpMip1[size_t(y) * kTexMip1Size + x] = fn(x, y, 1u);
    }

    UINT clusterErrors = 0, ownershipErrors = 0, lifecycleErrors = 0;
    uint64_t clusterDispatches = 0, nullDescriptorsBound = 0;
    uint64_t staticTableBinds = 0, streamingTableBinds = 0, dynamicTableBinds = 0;
    uint64_t ownershipHandoffs = 0, feedbackRoundtrips = 0, streamingGenerations = 0;
    uint64_t cpuUmaTexUpdates = 0, cpuUmaBufUpdates = 0;

    static void createMixedPipeline(ID3D12Device* dev, UINT cbvN, UINT srvN, UINT uavN,
                                    const void* code, size_t size,
                                    Obj<ID3D12RootSignature>& outRs, Obj<ID3D12PipelineState>& outPso, const char* label) {
        D3D12_DESCRIPTOR_RANGE ranges[3]{};
        ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, cbvN, 1, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
        ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, srvN, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
        ranges[2] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, uavN, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants = {0, 0, 4};
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable = {3, ranges};
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_VERSIONED_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_0;
        rsDesc.Desc_1_0 = {2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        Obj<ID3DBlob> blob, err;
        check(D3D12SerializeVersionedRootSignature(&rsDesc, &blob.p, &err.p), label);
        check(dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), OUT(outRs)), label);
        D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature = outRs.get();
        psoDesc.CS = {code, size};
        check(dev->CreateComputePipelineState(&psoDesc, OUT(outPso)), label);
    }

    void init(ID3D12Device* dev, const WorkloadMode& mode, UINT frames, UINT dispatches, UINT blocksCount,
              bool umaBuf, bool umaTex, bool tiled) {
        enabled = mode.churn;
        useUmaBuf = umaBuf; useUmaTex = umaTex; tiledTex = tiled;
        framesTotal = frames; blockCount = blocksCount;
        streamEpochFrames = mode.streamEpochFrames();
        ownershipEpochFrames = mode.ownershipEpochFrames();
        biomeUpdateFrames = mode.biomeUpdateFrames();
        layout.configure(mode, dispatches);
        currentCarry = kInitialFeedbackCarry;
        frameCarries.assign(frames, currentCarry);

        frameCbvFixed.create(dev, kCbvStride, useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "frame CBV fixed");
        FrameSceneCbv initFcb{-0.45f, 0.85f, -0.25f, 1.0f, 0u, 0u, currentCarry, makeFrameSalt(0u, currentCarry), {}};
        frameCbvFixed.writeCpuRange(0, &initFcb, sizeof(initFcb), cpuUmaBufUpdates);
        staticChunkCbvBuf.create(dev, size_t(std::max(1u, layout.staticChunks + layout.streamChunks + 1u)) * kCbvStride,
                                 useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "static chunk CBVs");
        ChunkMaterialCbv defChunk{0u, 0u, makeChunkSalt(0u, 0u), 0u, {}};
        staticChunkCbvBuf.writeCpuRange(0, &defChunk, sizeof(defChunk), cpuUmaBufUpdates);
        if (!enabled) return;

        frameCbvRing.create(dev, size_t(layout.ringFrames) * kCbvStride, useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "frame CBV ring");
        check(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, OUT(prepAlloc)), "prep alloc");
#ifdef DEMO_XBOX
        D3D12XBOX_COMMAND_LIST_DESC pld{};
        pld.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        pld.Flags = D3D12XBOX_COMMAND_LIST_FLAG_DISABLE_AUTOMATIC_KICKOFFS | D3D12XBOX_COMMAND_LIST_FLAG_ENABLE_IB_CHAINING;
        check(dev->CreateCommandListX(&pld, prepAlloc.get(), nullptr, OUT(prepList)), "prep list");
#else
        check(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, prepAlloc.get(), nullptr, OUT(prepList)), "prep list");
#endif
        check(prepList->Close(), "prep initial close");

        createMixedPipeline(dev, 1, 3, 2, g_cscompact, sizeof(g_cscompact), compactRs, compactPso, "compact pipeline");
        createMixedPipeline(dev, 3, 17, 4, g_cswide, sizeof(g_cswide), wideRs, widePso, "wide pipeline");
        createMixedPipeline(dev, 4, 32, 4, g_csatlas, sizeof(g_csatlas), atlasRs, atlasPso, "atlas pipeline");

        for (UINT c = 0; c < layout.staticChunks; ++c) {
            ChunkMaterialCbv cb{c, 0u, makeChunkSalt(c, 0u), 0u, {}};
            staticChunkCbvBuf.writeCpuRange(size_t(1u + c) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
        }
        dynamicChunkCbvRing.create(dev, size_t(layout.ringFrames) * (layout.workload + layout.dynChunks) * kCbvStride,
                                   useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "dyn chunk CBVs");
        staticWorldCbvBuf.create(dev, kCbvStride, useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "static world CBV");
        StaticWorldCbv sw{0x574f524cu, blockCount, kPageWords, 0x3c6ef372u, {}};
        staticWorldCbvBuf.writeCpuRange(0, &sw, sizeof(sw), cpuUmaBufUpdates);

        staticClusterCbvBuf.create(dev, size_t(layout.staticCompact + layout.staticWide + layout.staticAtlas) * kCbvStride,
                                   useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "static cluster CBVs");
        streamClusterCbvBuf.create(dev, size_t(layout.streamWide + layout.streamAtlas) * kCbvStride,
                                   useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "stream cluster CBVs");
        dynamicClusterCbvRing.create(dev, size_t(layout.ringFrames) * (layout.dynCompact + layout.dynWide + layout.dynAtlas) * kCbvStride,
                                     useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "dyn cluster CBVs");
        staticOptAtlasCbvBuf.create(dev, size_t(layout.staticAtlas + layout.streamAtlas) * kCbvStride,
                                    useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "static opt CBVs");
        dynamicOptAtlasCbvRing.create(dev, size_t(layout.ringFrames) * layout.dynAtlas * kCbvStride,
                                      useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "dyn opt CBVs");

        for (UINT cid = 0; cid < layout.staticCompact; ++cid) {
            auto cb = layout.makeCompactCbv(cid, 0u, 0u, 0u, 0u);
            staticClusterCbvBuf.writeCpuRange(size_t(cid) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
        }
        for (UINT cid = 0; cid < layout.staticWide; ++cid) {
            auto cb = layout.makeWideCbv(cid, 0u, 0u);
            staticClusterCbvBuf.writeCpuRange(size_t(layout.staticCompact + cid) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
        }
        for (UINT bid = 0; bid < layout.staticAtlas; ++bid) {
            auto cb = layout.makeAtlasCbv(bid, 0u, 0u);
            staticClusterCbvBuf.writeCpuRange(size_t(layout.staticCompact + layout.staticWide + bid) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
            auto ob = layout.makeOptAtlasCbv(bid, 0u, 0u);
            staticOptAtlasCbvBuf.writeCpuRange(size_t(bid) * kCbvStride, &ob, sizeof(ob), cpuUmaBufUpdates);
        }

        // Single oracle init supplies initial GPU contents for ownershipBuf and temporalBuf/Tex (no duplicate init formulas).
        frameJournalWords = layout.compactCount + layout.wideCount + layout.atlasCount + 1u;
        journalBytes = size_t(frames) * frameJournalWords * 4u;
        oracle.initialize(frames, frameJournalWords);
        capturedFeedback.resize(frames);
        capturedOwnership.reserve(frames / ownershipEpochFrames + 2u);

        tmpPage.resize(kPageWords);
        staticPaletteBuf.create(dev, size_t(kPageWords) * 4u, useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "static palette");
        fillPage([](UINT i) { return paletteWord(i); });
        staticPaletteBuf.writeCpuRange(0, tmpPage.data(), tmpPage.size() * 4u, cpuUmaBufUpdates);

        dynamicSceneBuf.create(dev, size_t(kDynamicPages) * kPageWords * 4u, useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "dynamic scene");
        fillPage([](UINT i) { return dynamicSceneWord(3u, i, 0u, 0u, 0u); });
        dynamicSceneBuf.writeCpuRange(size_t(3u) * kPageWords * 4u, tmpPage.data(), tmpPage.size() * 4u, cpuUmaBufUpdates);

        ownershipBuf.create(dev, size_t(kOwnershipTotalWords) * 4u, useUmaBuf, true, true,
                            useUmaBuf ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST, "ownership buf");
        for (UINT p = 0; p < 2u; ++p) {
            const auto st = (p == 0u) ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            temporalBuf[p].create(dev, size_t(kPageWords) * 4u, useUmaBuf, true, true, useUmaBuf ? st : D3D12_RESOURCE_STATE_COPY_DEST, "temporal buf");
            temporalBuf[p].writeCpuRange(0, oracle.temporalBuf[p].data(), size_t(kPageWords) * 4u, cpuUmaBufUpdates);
            temporalTex[p].create(dev, kTemporalTexSize, kTemporalTexSize, 1, useUmaTex, tiledTex, true, true, st, "temporal tex");
            temporalTex[p].writeCpuMips(oracle.temporalTex[p].data(), nullptr, cpuUmaTexUpdates);
        }

        staticWideOutBuf.create(dev, size_t(kPageWords) * 4u, useUmaBuf, true, false, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "static wide buf");
        staticWideOutTex.create(dev, kTemporalTexSize, kTemporalTexSize, 1, useUmaTex, tiledTex, true, false, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "static wide tex");
        staticScratchUav.create(dev, size_t(kPageWords) * 4u, useUmaBuf, true, false, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "static scratch");
        atlasAuxBuf.create(dev, 4096u, useUmaBuf, true, false, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "atlas aux");
        atlasOptBuf.create(dev, 4096u, useUmaBuf, true, false, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "atlas opt");

        tmpMip0.resize(size_t(kTexSize) * kTexSize);
        tmpMip1.resize(size_t(kTexMip1Size) * kTexMip1Size);
        staticLutTex.create(dev, kTexSize, kTexSize, 2, useUmaTex, tiledTex, false, true, kShaderReadState, "static LUT");
        fillMips([](UINT x, UINT y, UINT m) { return staticLutTexel(x, y, m); });
        staticLutTex.writeCpuMips(tmpMip0.data(), tmpMip1.data(), cpuUmaTexUpdates);
        dynamicBiomeTex.create(dev, kTexSize, kTexSize, 2, useUmaTex, tiledTex, false, true, kShaderReadState, "dynamic biome");

        auto zeroUpload = [&](Obj<ID3D12Resource>& dst, Obj<ID3D12Resource>& initBuf, Obj<ID3D12Resource>& rb, size_t bytes, const char* name) {
            resource(dev, dst, buffer(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, name);
            resource(dev, initBuf, buffer(bytes), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, name);
            void* p = nullptr; check(initBuf->Map(0, nullptr, &p), name); std::memset(p, 0, bytes); initBuf->Unmap(0, nullptr);
            resource(dev, rb, buffer(bytes), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, name);
        };
        zeroUpload(clusterJournal, clusterJournalInit, clusterJournalReadback, journalBytes, "cluster journal");
        zeroUpload(feedbackBuf, feedbackInit, feedbackReadback, kFeedbackWords * 4u, "feedback");
        resource(dev, ownershipReadback, buffer(size_t(kOwnershipTotalWords) * 4u), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "ownership readback");
        needInitPrep = true;
    }

    void writeBufSlot(ID3D12Device* dev, BufSlotKind kind, UINT prevIdx, D3D12_CPU_DESCRIPTOR_HANDLE dst) {
        switch (kind) {
            case BufSlotKind::Null: writeNullUintBufSrv(dev, dst, nullDescriptorsBound); break;
            case BufSlotKind::StaticPalette: writeUintBufSrv(dev, staticPaletteBuf.res.get(), 0, kPageWords, dst); break;
            case BufSlotKind::DynPage0: writeUintBufSrv(dev, dynamicSceneBuf.res.get(), 0, kPageWords, dst); break;
            case BufSlotKind::DynPage1: writeUintBufSrv(dev, dynamicSceneBuf.res.get(), kPageWords, kPageWords, dst); break;
            case BufSlotKind::DynPage2: writeUintBufSrv(dev, dynamicSceneBuf.res.get(), UINT64(kPageWords) * 2u, kPageWords, dst); break;
            case BufSlotKind::DynPage3: writeUintBufSrv(dev, dynamicSceneBuf.res.get(), UINT64(kPageWords) * 3u, kPageWords, dst); break;
            case BufSlotKind::OwnerPage0: writeUintBufSrv(dev, ownershipBuf.res.get(), 0, kPageWords, dst); break;
            case BufSlotKind::OwnerPage1: writeUintBufSrv(dev, ownershipBuf.res.get(), kPageWords, kPageWords, dst); break;
            case BufSlotKind::StreamChunk: writeUintBufSrv(dev, streamChunkBuf.res.get(), 0, kPageWords, dst); break;
            case BufSlotKind::TemporalPrev: writeUintBufSrv(dev, temporalBuf[prevIdx].res.get(), 0, kPageWords, dst); break;
        }
    }

    void writeTexSlot(ID3D12Device* dev, TexSlotKind kind, UINT prevIdx, D3D12_CPU_DESCRIPTOR_HANDLE dst) {
        switch (kind) {
            case TexSlotKind::Null: writeNullUintTexSrv(dev, dst, nullDescriptorsBound); break;
            case TexSlotKind::StaticLutMip0: writeUintTexSrv(dev, staticLutTex.res.get(), 0, 2, dst); break;
            case TexSlotKind::StaticLutMip1: writeUintTexSrv(dev, staticLutTex.res.get(), 1, 1, dst); break;
            case TexSlotKind::BiomeMip0: writeUintTexSrv(dev, dynamicBiomeTex.res.get(), 0, 2, dst); break;
            case TexSlotKind::BiomeMip1: writeUintTexSrv(dev, dynamicBiomeTex.res.get(), 1, 1, dst); break;
            case TexSlotKind::StreamMip0: writeUintTexSrv(dev, streamDetailTex.res.get(), 0, 2, dst); break;
            case TexSlotKind::StreamMip1: writeUintTexSrv(dev, streamDetailTex.res.get(), 1, 1, dst); break;
            case TexSlotKind::TemporalPrev: writeUintTexSrv(dev, temporalTex[prevIdx].res.get(), 0, 1, dst); break;
        }
    }

    void writeCompactTable(ID3D12Device* dev, UINT cid, UINT frame, D3D12_CPU_DESCRIPTOR_HANDLE baseDst, UINT inc) {
        auto at = [&](UINT off) { return D3D12_CPU_DESCRIPTOR_HANDLE{baseDst.ptr + SIZE_T(off) * inc}; };
        const bool isStatic = cid < layout.staticCompact;
        if (isStatic) {
            writeCbv(dev, staticClusterCbvBuf.res.get(), UINT64(cid) * kCbvStride, at(0));
        } else {
            const UINT ringIdx = frame % layout.ringFrames;
            const UINT dynPerSlice = layout.dynCompact + layout.dynWide + layout.dynAtlas;
            writeCbv(dev, dynamicClusterCbvRing.res.get(), UINT64(ringIdx * dynPerSlice + (cid - layout.staticCompact)) * kCbvStride, at(0));
        }
        writeUintBufSrv(dev, ownershipBuf.res.get(), 0, kOwnershipTotalWords, at(1));
        writeUintBufSrv(dev, dynamicSceneBuf.res.get(), 0, kDynamicPages * kPageWords, at(2));
        if (compactHasLiveTex(cid, layout.staticCompact, frame))
            writeUintTexSrv(dev, isStatic ? staticLutTex.res.get() : streamDetailTex.res.get(), 0, 2, at(3));
        else writeNullUintTexSrv(dev, at(3), nullDescriptorsBound);
        if (compactHasLiveUav(cid, layout.staticCompact, frame))
            writeRawBufUav(dev, isStatic ? staticScratchUav.res.get() : transientScratchUav.res.get(), kPageWords, at(4));
        else writeNullRawBufUav(dev, at(4), nullDescriptorsBound);
        writeRawBufUav(dev, clusterJournal.get(), static_cast<UINT>(journalBytes / 4u), at(5));
    }

    void writeWideTable(ID3D12Device* dev, ID3D12Resource* blocksRes, UINT cid, UINT frame, UINT prevIdx, UINT currIdx,
                        D3D12_CPU_DESCRIPTOR_HANDLE baseDst, UINT inc) {
        auto at = [&](UINT off) { return D3D12_CPU_DESCRIPTOR_HANDLE{baseDst.ptr + SIZE_T(off) * inc}; };
        const UINT tier = layout.wideTier(cid), ringIdx = frame % layout.ringFrames;
        writeCbv(dev, (tier < 2u) ? frameCbvFixed.res.get() : frameCbvRing.res.get(), (tier < 2u) ? 0ull : UINT64(ringIdx) * kCbvStride, at(0));
        if (wideHasNullStaticCbv(tier, cid, frame)) writeNullCbv(dev, at(1), nullDescriptorsBound);
        else writeCbv(dev, staticWorldCbvBuf.res.get(), 0, at(1));

        if (tier == 0u) writeCbv(dev, staticClusterCbvBuf.res.get(), UINT64(layout.staticCompact + cid) * kCbvStride, at(2));
        else if (tier == 1u) writeCbv(dev, streamClusterCbvBuf.res.get(), UINT64(cid - layout.staticWide) * kCbvStride, at(2));
        else {
            const UINT slot = ringIdx * (layout.dynCompact + layout.dynWide + layout.dynAtlas) + layout.dynCompact + (cid - layout.staticWide - layout.streamWide);
            writeCbv(dev, dynamicClusterCbvRing.res.get(), UINT64(slot) * kCbvStride, at(2));
        }

        writeUintBufSrv(dev, staticPaletteBuf.res.get(), 0, kPageWords, at(3));
        writeUintBufSrv(dev, dynamicSceneBuf.res.get(), 0, kDynamicPages * kPageWords, at(4));
        D3D12_SHADER_RESOURCE_VIEW_DESC blkSrv{};
        blkSrv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER; blkSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        blkSrv.Buffer.NumElements = blockCount; blkSrv.Buffer.StructureByteStride = sizeof(Block);
        dev->CreateShaderResourceView(blocksRes, &blkSrv, at(5));
        writeUintBufSrv(dev, (tier == 0u) ? staticPaletteBuf.res.get() : streamChunkBuf.res.get(), 0, kPageWords, at(6));
        writeUintBufSrv(dev, (tier < 2u) ? staticPaletteBuf.res.get() : temporalBuf[prevIdx].res.get(), 0, kPageWords, at(7));
        writeUintBufSrv(dev, ownershipBuf.res.get(), 0, kOwnershipTotalWords, at(8));
        writeUintTexSrv(dev, staticLutTex.res.get(), 0, 2, at(9));
        writeUintTexSrv(dev, dynamicBiomeTex.res.get(), 0, 2, at(10));
        writeUintTexSrv(dev, (tier == 0u) ? staticLutTex.res.get() : streamDetailTex.res.get(), 0, 2, at(11));
        if (tier < 2u) writeUintTexSrv(dev, staticLutTex.res.get(), 0, 2, at(12));
        else writeUintTexSrv(dev, temporalTex[prevIdx].res.get(), 0, 1, at(12));
        for (UINT b = 0; b < 4u; ++b) writeBufSlot(dev, wideOptBufKind(tier, cid, frame, b), prevIdx, at(13 + b));
        for (UINT t = 0; t < 3u; ++t) writeTexSlot(dev, wideOptTexKind(tier, cid, frame, t), prevIdx, at(17 + t));

        writeRawBufUav(dev, (tier < 2u) ? staticWideOutBuf.res.get() : temporalBuf[currIdx].res.get(), kPageWords, at(20));
        writeUintTexUav(dev, (tier < 2u) ? staticWideOutTex.res.get() : temporalTex[currIdx].res.get(), 0, at(21));
        writeRawBufUav(dev, clusterJournal.get(), static_cast<UINT>(journalBytes / 4u), at(22));
        if (wideHasLiveScratchUav(tier, cid, layout.staticWide, frame))
            writeRawBufUav(dev, (tier == 0u) ? staticScratchUav.res.get() : transientScratchUav.res.get(), kPageWords, at(23));
        else writeNullRawBufUav(dev, at(23), nullDescriptorsBound);
    }

    void writeAtlasTable(ID3D12Device* dev, UINT bid, UINT frame, UINT prevIdx, D3D12_CPU_DESCRIPTOR_HANDLE baseDst, UINT inc) {
        auto at = [&](UINT off) { return D3D12_CPU_DESCRIPTOR_HANDLE{baseDst.ptr + SIZE_T(off) * inc}; };
        const UINT tier = layout.atlasTier(bid), ringIdx = frame % layout.ringFrames;
        writeCbv(dev, (tier < 2u) ? frameCbvFixed.res.get() : frameCbvRing.res.get(), (tier < 2u) ? 0ull : UINT64(ringIdx) * kCbvStride, at(0));
        writeCbv(dev, staticWorldCbvBuf.res.get(), 0, at(1));

        if (tier == 0u) writeCbv(dev, staticClusterCbvBuf.res.get(), UINT64(layout.staticCompact + layout.staticWide + bid) * kCbvStride, at(2));
        else if (tier == 1u) writeCbv(dev, streamClusterCbvBuf.res.get(), UINT64(layout.streamWide + (bid - layout.staticAtlas)) * kCbvStride, at(2));
        else {
            const UINT slot = ringIdx * (layout.dynCompact + layout.dynWide + layout.dynAtlas) + layout.dynCompact + layout.dynWide + (bid - layout.staticAtlas - layout.streamAtlas);
            writeCbv(dev, dynamicClusterCbvRing.res.get(), UINT64(slot) * kCbvStride, at(2));
        }
        if (atlasHasNullOptCbv(bid)) writeNullCbv(dev, at(3), nullDescriptorsBound);
        else if (tier < 2u) writeCbv(dev, staticOptAtlasCbvBuf.res.get(), UINT64(bid) * kCbvStride, at(3));
        else writeCbv(dev, dynamicOptAtlasCbvRing.res.get(), UINT64(ringIdx * layout.dynAtlas + (bid - layout.staticAtlas - layout.streamAtlas)) * kCbvStride, at(3));

        for (UINT b = 0; b < 16u; ++b) writeBufSlot(dev, atlasBufKind(tier, bid, frame, b), prevIdx, at(4 + b));
        for (UINT t = 0; t < 16u; ++t) writeTexSlot(dev, atlasTexKind(tier, bid, frame, t), prevIdx, at(20 + t));
        writeRawBufUav(dev, clusterJournal.get(), static_cast<UINT>(journalBytes / 4u), at(36));
        writeRawBufUav(dev, atlasAuxBuf.res.get(), 1024u, at(37));
        writeRawBufUav(dev, (tier == 0u) ? staticScratchUav.res.get() : transientScratchUav.res.get(), kPageWords, at(38));
        if (atlasHasLiveOptUav(bid)) writeRawBufUav(dev, atlasOptBuf.res.get(), 1024u, at(39));
        else writeNullRawBufUav(dev, at(39), nullDescriptorsBound);
    }

    void populateStaticDescriptors(ID3D12Device* dev, ID3D12Resource* blocksRes,
                                   D3D12_CPU_DESCRIPTOR_HANDLE heapCpu, D3D12_CPU_DESCRIPTOR_HANDLE stageCpu, UINT inc) {
        auto cpuAt = [&](UINT s) { return D3D12_CPU_DESCRIPTOR_HANDLE{heapCpu.ptr + SIZE_T(s) * inc}; };
        auto stageAt = [&](UINT s) { return D3D12_CPU_DESCRIPTOR_HANDLE{stageCpu.ptr + SIZE_T(s) * inc}; };
        writeCbv(dev, frameCbvFixed.res.get(), 0, stageAt(kDemoCbvBase));
        writeCbv(dev, staticChunkCbvBuf.res.get(), 0, stageAt(kDemoCbvBase + 1));
        if (!enabled) return;

        for (UINT c = 0; c < layout.staticChunks; ++c) {
            const UINT base = layout.staticChunkBase + c * (kDemoSrvCount + kDemoCbvCount);
            dev->CopyDescriptorsSimple(kDemoSrvCount - 1, cpuAt(base), stageAt(kDemoGfxBase), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            writeNullUintTexSrv(dev, cpuAt(base + 7), nullDescriptorsBound);
            writeCbv(dev, frameCbvFixed.res.get(), 0, cpuAt(base + kDemoSrvCount));
            writeCbv(dev, staticChunkCbvBuf.res.get(), UINT64(1u + c) * kCbvStride, cpuAt(base + kDemoSrvCount + 1));
        }
        for (UINT cid = 0; cid < layout.staticCompact; ++cid) {
            writeCompactTable(dev, cid, 0u, cpuAt(layout.staticCompactBase + cid * kCompactTableSlots), inc);
        }
        for (UINT cid = 0; cid < layout.staticWide; ++cid)
            writeWideTable(dev, blocksRes, cid, 0u, 0u, 0u, cpuAt(layout.staticWideBase + cid * kWideTableSlots), inc);
        for (UINT bid = 0; bid < layout.staticAtlas; ++bid)
            writeAtlasTable(dev, bid, 0u, 0u, cpuAt(layout.staticAtlasBase + bid * kAtlasTableSlots), inc);
    }

    void updateFrameResources(ID3D12Device* dev, UINT frame) {
        frameCarries[frame] = currentCarry;
        const UINT streamGen = enabled ? (frame / streamEpochFrames) : 0u;
        const UINT ringIdx = frame % layout.ringFrames;
        const uint32_t salt = makeFrameSalt(frame, currentCarry);
        FrameSceneCbv fcb{-0.45f, 0.85f, -0.25f, 1.0f, frame, streamGen, currentCarry, salt, {}};
        frameCbvFixed.writeCpuRange(0, &fcb, sizeof(fcb), cpuUmaBufUpdates);
        if (!enabled) return;
        frameCbvRing.writeCpuRange(size_t(ringIdx) * kCbvStride, &fcb, sizeof(fcb), cpuUmaBufUpdates);

        needBiomeCopy = needStreamTexCopy = needOwnerPage0Copy = needOwnerFullCopy = false;

        // Multi-page partial dirty updates: page 0 every frame, page 1 every 4 frames, page 2 every 8 frames, page 3 static.
        fillPage([&](UINT i) { return dynamicSceneWord(0u, i, frame, currentCarry, streamGen); });
        dynamicSceneBuf.writeCpuRange(0, tmpPage.data(), tmpPage.size() * 4u, cpuUmaBufUpdates);
        if ((frame % biomeUpdateFrames) == 0u) {
            fillPage([&](UINT i) { return dynamicSceneWord(1u, i, frame, currentCarry, streamGen); });
            dynamicSceneBuf.writeCpuRange(size_t(kPageWords) * 4u, tmpPage.data(), tmpPage.size() * 4u, cpuUmaBufUpdates);
            const UINT biomeEpoch = frame / biomeUpdateFrames;
            fillMips([&](UINT x, UINT y, UINT m) { return biomeTexel(x, y, m, biomeEpoch); });
            needBiomeCopy = dynamicBiomeTex.writeCpuMips(tmpMip0.data(), tmpMip1.data(), cpuUmaTexUpdates);
        }
        if ((frame % streamEpochFrames) == 0u) {
            fillPage([&](UINT i) { return dynamicSceneWord(2u, i, frame, currentCarry, streamGen); });
            dynamicSceneBuf.writeCpuRange(size_t(kPageWords) * 2u * 4u, tmpPage.data(), tmpPage.size() * 4u, cpuUmaBufUpdates);
        }

        // Streaming lifecycle rotation: allocate fresh generation and retire previous generation after fence.
        if (streamGen != activeStreamGen) {
            const uint64_t retireFence = uint64_t(frame) + 1u;
            if (streamChunkBuf.res.get()) retired.enqueue(streamChunkBuf.detachForRetire(retireFence));
            if (streamDetailTex.res.get()) retired.enqueue(streamDetailTex.detachForRetire(retireFence));
            if (transientScratchUav.res.get()) retired.enqueue(transientScratchUav.detachForRetire(retireFence));

            streamChunkBuf.create(dev, size_t(kPageWords) * 4u, useUmaBuf, false, false, D3D12_RESOURCE_STATE_GENERIC_READ, "stream chunk");
            fillPage([&](UINT i) { return streamBufWord(i, streamGen); });
            streamChunkBuf.writeCpuRange(0, tmpPage.data(), tmpPage.size() * 4u, cpuUmaBufUpdates);

            streamDetailTex.create(dev, kTexSize, kTexSize, 2, useUmaTex, tiledTex, false, true, kShaderReadState, "stream tex");
            fillMips([&](UINT x, UINT y, UINT m) { return streamTexel(x, y, m, streamGen); });
            needStreamTexCopy = streamDetailTex.writeCpuMips(tmpMip0.data(), tmpMip1.data(), cpuUmaTexUpdates);

            transientScratchUav.create(dev, size_t(kPageWords) * 4u, useUmaBuf, true, false, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "transient UAV");
            retired.createdCount += 3u;
            ++streamingGenerations;
            activeStreamGen = streamGen;

            for (UINT c = 0; c < layout.streamChunks; ++c) {
                ChunkMaterialCbv cb{layout.staticChunks + c, 1u, makeChunkSalt(layout.staticChunks + c, streamGen), 0u, {}};
                staticChunkCbvBuf.writeCpuRange(size_t(1u + layout.staticChunks + c) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
            }
            for (UINT w = 0; w < layout.streamWide; ++w) {
                auto cb = layout.makeWideCbv(layout.staticWide + w, frame, streamGen);
                streamClusterCbvBuf.writeCpuRange(size_t(w) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
            }
            for (UINT a = 0; a < layout.streamAtlas; ++a) {
                const UINT bid = layout.staticAtlas + a;
                auto cb = layout.makeAtlasCbv(bid, frame, streamGen);
                streamClusterCbvBuf.writeCpuRange(size_t(layout.streamWide + a) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
                auto ob = layout.makeOptAtlasCbv(bid, frame, streamGen);
                staticOptAtlasCbvBuf.writeCpuRange(size_t(bid) * kCbvStride, &ob, sizeof(ob), cpuUmaBufUpdates);
            }
        }

        // CPU ownership epoch on ownershipBuf: overwrite ONLY Region A (page 0), preserving GPU-owned Region B (page 1).
        if ((frame % ownershipEpochFrames) == 0u) {
            const UINT ownerEpoch = frame / ownershipEpochFrames;
            fillPage([&](UINT i) { return ownerCpuInitA(i, ownerEpoch, currentCarry); });
            if (frame == 0u) {
                std::vector<uint32_t> fullOwner(kOwnershipTotalWords);
                std::memcpy(fullOwner.data(), tmpPage.data(), size_t(kPageWords) * 4u);
                for (UINT i = 0; i < kPageWords; ++i) fullOwner[kPageWords + i] = ownerInitB(i);
                needOwnerFullCopy = ownershipBuf.writeCpuRange(0, fullOwner.data(), fullOwner.size() * 4u, cpuUmaBufUpdates);
            } else {
                needOwnerPage0Copy = ownershipBuf.writeCpuRange(0, tmpPage.data(), size_t(kPageWords) * 4u, cpuUmaBufUpdates);
            }
            ++ownershipHandoffs;
        }

        // Per-frame dynamic CBVs in the 3-frame ring slice.
        const UINT dynChunkPerSlice = layout.workload + layout.dynChunks;
        for (UINT j = 0; j < layout.workload; ++j) {
            ChunkMaterialCbv cb{j, 0u, makeChunkSalt(j, frame), 0u, {}};
            dynamicChunkCbvRing.writeCpuRange(size_t(ringIdx * dynChunkPerSlice + j) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
        }
        for (UINT c = 0; c < layout.dynChunks; ++c) {
            const UINT chunkId = layout.staticChunks + layout.streamChunks + c;
            ChunkMaterialCbv cb{chunkId, ((chunkId + frame) % 2u == 0u) ? 1u : 0u, makeChunkSalt(chunkId, frame), 0u, {}};
            dynamicChunkCbvRing.writeCpuRange(size_t(ringIdx * dynChunkPerSlice + layout.workload + c) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
        }
        const UINT dynPerSlice = layout.dynCompact + layout.dynWide + layout.dynAtlas;
        for (UINT k = 0; k < layout.dynCompact; ++k) {
            auto cb = layout.makeCompactCbv(layout.staticCompact + k, frame, streamGen, currentCarry, salt);
            dynamicClusterCbvRing.writeCpuRange(size_t(ringIdx * dynPerSlice + k) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
        }
        for (UINT k = 0; k < layout.dynWide; ++k) {
            auto cb = layout.makeWideCbv(layout.staticWide + layout.streamWide + k, frame, streamGen);
            dynamicClusterCbvRing.writeCpuRange(size_t(ringIdx * dynPerSlice + layout.dynCompact + k) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
        }
        for (UINT k = 0; k < layout.dynAtlas; ++k) {
            const UINT bid = layout.staticAtlas + layout.streamAtlas + k;
            auto cb = layout.makeAtlasCbv(bid, frame, streamGen);
            dynamicClusterCbvRing.writeCpuRange(size_t(ringIdx * dynPerSlice + layout.dynCompact + layout.dynWide + k) * kCbvStride, &cb, sizeof(cb), cpuUmaBufUpdates);
            auto ob = layout.makeOptAtlasCbv(bid, frame, streamGen);
            dynamicOptAtlasCbvRing.writeCpuRange(size_t(ringIdx * layout.dynAtlas + k) * kCbvStride, &ob, sizeof(ob), cpuUmaBufUpdates);
        }
    }

    void updateFrameDescriptors(ID3D12Device* dev, ID3D12Resource* blocksRes, ID3D12Resource* tagsRes,
                                D3D12_CPU_DESCRIPTOR_HANDLE heapCpu, D3D12_CPU_DESCRIPTOR_HANDLE stageCpu, UINT inc,
                                UINT frame, uint64_t& descriptorCopies) {
        if (!enabled) return;
        auto cpuAt = [&](UINT s) { return D3D12_CPU_DESCRIPTOR_HANDLE{heapCpu.ptr + SIZE_T(s) * inc}; };
        auto stageAt = [&](UINT s) { return D3D12_CPU_DESCRIPTOR_HANDLE{stageCpu.ptr + SIZE_T(s) * inc}; };
        const UINT ringIdx = frame % layout.ringFrames, prevIdx = frame & 1u, currIdx = (frame + 1u) & 1u;

        // Streaming partition updated only on streaming generation boundaries.
        if ((frame % streamEpochFrames) == 0u) {
            for (UINT c = 0; c < layout.streamChunks; ++c) {
                const UINT base = layout.streamChunkBase + c * (kDemoSrvCount + kDemoCbvCount);
                dev->CopyDescriptorsSimple(kDemoSrvCount - 1, cpuAt(base), stageAt(kDemoGfxBase), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                writeUintTexSrv(dev, streamDetailTex.res.get(), 0, 2, cpuAt(base + 7));
                writeCbv(dev, frameCbvFixed.res.get(), 0, cpuAt(base + kDemoSrvCount));
                writeCbv(dev, staticChunkCbvBuf.res.get(), UINT64(1u + layout.staticChunks + c) * kCbvStride, cpuAt(base + kDemoSrvCount + 1));
                descriptorCopies += (kDemoSrvCount - 1);
            }
            for (UINT w = 0; w < layout.streamWide; ++w)
                writeWideTable(dev, blocksRes, layout.staticWide + w, frame, prevIdx, currIdx, cpuAt(layout.streamWideBase + w * kWideTableSlots), inc);
            for (UINT a = 0; a < layout.streamAtlas; ++a)
                writeAtlasTable(dev, layout.staticAtlas + a, frame, prevIdx, cpuAt(layout.streamAtlasBase + a * kAtlasTableSlots), inc);
        }

        // Dynamic ring: core CS tables & graphics chunk tables.
        const UINT dynChunkPerSlice = layout.workload + layout.dynChunks;
        D3D12_SHADER_RESOURCE_VIEW_DESC tagView{};
        tagView.ViewDimension = D3D12_SRV_DIMENSION_BUFFER; tagView.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        tagView.Buffer.NumElements = 1; tagView.Buffer.StructureByteStride = 4;
        for (UINT j = 0; j < layout.workload; ++j) {
            tagView.Buffer.FirstElement = (frame % 2u) * layout.workload + j;
            dev->CreateShaderResourceView(tagsRes, &tagView, stageAt(kDemoCsBase + 4));
            const UINT dst = layout.coreCsSrvSlot(frame, j);
            dev->CopyDescriptorsSimple(kDemoSrvCount - 1, cpuAt(dst), stageAt(kDemoCsBase), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            writeNullUintTexSrv(dev, cpuAt(dst + 7), nullDescriptorsBound);
            writeCbv(dev, frameCbvRing.res.get(), UINT64(ringIdx) * kCbvStride, cpuAt(dst + kDemoSrvCount));
            writeCbv(dev, dynamicChunkCbvRing.res.get(), UINT64(ringIdx * dynChunkPerSlice + j) * kCbvStride, cpuAt(dst + kDemoSrvCount + 1));
            descriptorCopies += (kDemoSrvCount - 1);
        }
        for (UINT c = 0; c < layout.dynChunks; ++c) {
            const UINT chunkId = layout.staticChunks + layout.streamChunks + c;
            const UINT dst = layout.chunkSrvSlot(frame, chunkId);
            dev->CopyDescriptorsSimple(kDemoSrvCount - 1, cpuAt(dst), stageAt(kDemoGfxBase), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            if (((chunkId + frame) % 2u) == 0u) writeUintTexSrv(dev, streamDetailTex.res.get(), 0, 2, cpuAt(dst + 7));
            else writeNullUintTexSrv(dev, cpuAt(dst + 7), nullDescriptorsBound);
            writeCbv(dev, frameCbvRing.res.get(), UINT64(ringIdx) * kCbvStride, cpuAt(dst + kDemoSrvCount));
            writeCbv(dev, dynamicChunkCbvRing.res.get(), UINT64(ringIdx * dynChunkPerSlice + layout.workload + c) * kCbvStride, cpuAt(dst + kDemoSrvCount + 1));
            descriptorCopies += (kDemoSrvCount - 1);
        }

        // Dynamic ring: compact (6), ownership/feedback (6), wide (24), and atlas (40) mixed tables.
        const D3D12_CPU_DESCRIPTOR_HANDLE scratchBase = stageAt(kDemoBaseSlots);
        auto writeDynamicTable = [&](UINT dstSlot, UINT slotCount, bool viaStaging, auto&& writer) {
            const D3D12_CPU_DESCRIPTOR_HANDLE dst = viaStaging ? scratchBase : cpuAt(dstSlot);
            writer(dst);
            if (viaStaging) {
                dev->CopyDescriptorsSimple(slotCount, cpuAt(dstSlot), dst, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                descriptorCopies += slotCount;
            }
        };
        for (UINT k = 0; k < layout.dynCompact; ++k) {
            const UINT cid = layout.staticCompact + k;
            writeDynamicTable(layout.compactSlot(frame, cid), kCompactTableSlots, (k & 1u) == 0u,
                              [&](D3D12_CPU_DESCRIPTOR_HANDLE dst) { writeCompactTable(dev, cid, frame, dst, inc); });
        }
        {
            const UINT base = layout.ownershipStepSlot(frame);
            writeCbv(dev, frameCbvRing.res.get(), UINT64(ringIdx) * kCbvStride, cpuAt(base));
            writeUintBufSrv(dev, dynamicSceneBuf.res.get(), 0, kPageWords, cpuAt(base + 1));
            writeUintBufSrv(dev, temporalBuf[prevIdx].res.get(), 0, kPageWords, cpuAt(base + 2));
            writeUintTexSrv(dev, dynamicBiomeTex.res.get(), 0, 2, cpuAt(base + 3));
            writeRawBufUav(dev, ownershipBuf.res.get(), kOwnershipTotalWords, cpuAt(base + 4));
            writeRawBufUav(dev, clusterJournal.get(), static_cast<UINT>(journalBytes / 4u), cpuAt(base + 5));
        }
        {
            const UINT base = layout.feedbackReduceSlot(frame);
            writeCbv(dev, frameCbvRing.res.get(), UINT64(ringIdx) * kCbvStride, cpuAt(base));
            writeUintBufSrv(dev, ownershipBuf.res.get(), 0, kOwnershipTotalWords, cpuAt(base + 1));
            writeUintBufSrv(dev, transientScratchUav.res.get(), 0, kPageWords, cpuAt(base + 2));
            writeUintTexSrv(dev, streamDetailTex.res.get(), 0, 2, cpuAt(base + 3));
            writeRawBufUav(dev, clusterJournal.get(), static_cast<UINT>(journalBytes / 4u), cpuAt(base + 4));
            writeRawBufUav(dev, feedbackBuf.get(), kFeedbackWords, cpuAt(base + 5));
        }
        for (UINT k = 0; k < layout.dynWide; ++k) {
            const UINT cid = layout.staticWide + layout.streamWide + k;
            writeDynamicTable(layout.wideSlot(frame, cid), kWideTableSlots, (k & 1u) == 0u,
                              [&](D3D12_CPU_DESCRIPTOR_HANDLE dst) { writeWideTable(dev, blocksRes, cid, frame, prevIdx, currIdx, dst, inc); });
        }
        for (UINT k = 0; k < layout.dynAtlas; ++k) {
            const UINT bid = layout.staticAtlas + layout.streamAtlas + k;
            writeDynamicTable(layout.atlasSlot(frame, bid), kAtlasTableSlots, (k & 1u) == 0u,
                              [&](D3D12_CPU_DESCRIPTOR_HANDLE dst) { writeAtlasTable(dev, bid, frame, prevIdx, dst, inc); });
        }
    }

    bool recordPrepCommands(ID3D12QueryHeap* tsHeap, UINT tsStartIndex) {
        if (!enabled) return false;
        if (!(needInitPrep || needBiomeCopy || needStreamTexCopy || needOwnerFullCopy || needOwnerPage0Copy)) return false;
        check(prepAlloc->Reset(), "prep alloc reset");
        check(prepList->Reset(prepAlloc.get(), nullptr), "prep list reset");
        if (tsHeap) prepList->EndQuery(tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, tsStartIndex);
        if (needInitPrep) {
            prepList->CopyBufferRegion(clusterJournal.get(), 0, clusterJournalInit.get(), 0, journalBytes);
            transition(prepList.get(), clusterJournal.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            prepList->CopyBufferRegion(feedbackBuf.get(), 0, feedbackInit.get(), 0, kFeedbackWords * 4u);
            transition(prepList.get(), feedbackBuf.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if (!useUmaTex) {
                staticLutTex.recordUpload(prepList.get(), kShaderReadState);
                temporalTex[0].recordUpload(prepList.get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                temporalTex[1].recordUpload(prepList.get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            if (!useUmaBuf) {
                prepList->CopyBufferRegion(temporalBuf[0].res.get(), 0, temporalBuf[0].staging.get(), 0, size_t(kPageWords) * 4u);
                transition(prepList.get(), temporalBuf[0].res.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                prepList->CopyBufferRegion(temporalBuf[1].res.get(), 0, temporalBuf[1].staging.get(), 0, size_t(kPageWords) * 4u);
                transition(prepList.get(), temporalBuf[1].res.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            needInitPrep = false;
        }
        if (needBiomeCopy) dynamicBiomeTex.recordUpload(prepList.get(), kShaderReadState);
        if (needStreamTexCopy) streamDetailTex.recordUpload(prepList.get(), kShaderReadState);
        if (needOwnerFullCopy) {
            prepList->CopyBufferRegion(ownershipBuf.res.get(), 0, ownershipBuf.staging.get(), 0, size_t(kOwnershipTotalWords) * 4u);
            transition(prepList.get(), ownershipBuf.res.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        } else if (needOwnerPage0Copy) {
            transition(prepList.get(), ownershipBuf.res.get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            prepList->CopyBufferRegion(ownershipBuf.res.get(), 0, ownershipBuf.staging.get(), 0, size_t(kPageWords) * 4u);
            transition(prepList.get(), ownershipBuf.res.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        check(prepList->Close(), "prep list close");
        return true;
    }

    void recordClusterSubset(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE heapGpu, UINT inc,
                             UINT frame, UINT workerIndex, UINT workerCount) const {
        if (!enabled) return;
        auto gpuAt = [&](UINT s) { return D3D12_GPU_DESCRIPTOR_HANDLE{heapGpu.ptr + UINT64(s) * inc}; };
        const UINT frameBase = frame * frameJournalWords;
        cmd->SetComputeRootSignature(compactRs.get());
        cmd->SetPipelineState(compactPso.get());
        for (UINT cid = 0; cid < layout.compactCount; ++cid) {
            if (workerCount > 0u && (cid % workerCount) != workerIndex) continue;
            PassRootConstants rc{frame, cid, frameBase + cid, 0u};
            cmd->SetComputeRoot32BitConstants(0, 4, &rc, 0);
            cmd->SetComputeRootDescriptorTable(1, gpuAt(layout.compactSlot(frame, cid)));
            cmd->Dispatch(1, 1, 1);
        }
        cmd->SetComputeRootSignature(wideRs.get());
        cmd->SetPipelineState(widePso.get());
        for (UINT cid = 0; cid < layout.wideCount; ++cid) {
            if (workerCount > 0u && (cid % workerCount) != workerIndex) continue;
            PassRootConstants rc{frame, cid, frameBase + layout.compactCount + cid, 0u};
            cmd->SetComputeRoot32BitConstants(0, 4, &rc, 0);
            cmd->SetComputeRootDescriptorTable(1, gpuAt(layout.wideSlot(frame, cid)));
            cmd->Dispatch(1, 1, 1);
        }
    }

    void recordMainPostCluster(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE heapGpu, UINT inc,
                               UINT frame, UINT workerCount) {
        if (!enabled) return;
        auto gpuAt = [&](UINT s) { return D3D12_GPU_DESCRIPTOR_HANDLE{heapGpu.ptr + UINT64(s) * inc}; };
        const UINT frameBase = frame * frameJournalWords, prevIdx = frame & 1u, currIdx = (frame + 1u) & 1u;
        if (workerCount == 0u) recordClusterSubset(cmd, heapGpu, inc, frame, 0u, 0u);
        clusterDispatches += uint64_t(layout.compactCount) + layout.wideCount;
        staticTableBinds += uint64_t(layout.staticCompact) + layout.staticWide;
        streamingTableBinds += layout.streamWide;
        dynamicTableBinds += uint64_t(layout.dynCompact) + layout.dynWide;

        cmd->SetComputeRootSignature(atlasRs.get());
        cmd->SetPipelineState(atlasPso.get());
        for (UINT bid = 0; bid < layout.atlasCount; ++bid) {
            PassRootConstants rc{frame, bid, frameBase + layout.compactCount + layout.wideCount + bid, 0u};
            cmd->SetComputeRoot32BitConstants(0, 4, &rc, 0);
            cmd->SetComputeRootDescriptorTable(1, gpuAt(layout.atlasSlot(frame, bid)));
            cmd->Dispatch(1, 1, 1);
        }
        clusterDispatches += layout.atlasCount;
        staticTableBinds += layout.staticAtlas;
        streamingTableBinds += layout.streamAtlas;
        dynamicTableBinds += layout.dynAtlas;

        D3D12_RESOURCE_BARRIER uavBars[4]{};
        for (auto& b : uavBars) b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uavBars[0].UAV.pResource = clusterJournal.get();
        uavBars[1].UAV.pResource = transientScratchUav.res.get();
        uavBars[2].UAV.pResource = temporalBuf[currIdx].res.get();
        uavBars[3].UAV.pResource = temporalTex[currIdx].res.get();
        cmd->ResourceBarrier(4, uavBars);

        const bool takeoverA = ((frame % ownershipEpochFrames) == 3u);
        transition(cmd, ownershipBuf.res.get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmd->SetComputeRootSignature(compactRs.get());
        cmd->SetPipelineState(compactPso.get());
        {
            PassRootConstants rc{frame, 0u, frameBase + layout.compactCount + layout.wideCount + layout.atlasCount, 1u | (takeoverA ? 4u : 0u)};
            cmd->SetComputeRoot32BitConstants(0, 4, &rc, 0);
            cmd->SetComputeRootDescriptorTable(1, gpuAt(layout.ownershipStepSlot(frame)));
            cmd->Dispatch(4, 1, 1);
            ++clusterDispatches; ++dynamicTableBinds;
        }
        D3D12_RESOURCE_BARRIER ownBars[2]{};
        ownBars[0].Type = ownBars[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        ownBars[0].UAV.pResource = ownershipBuf.res.get();
        ownBars[1].UAV.pResource = clusterJournal.get();
        cmd->ResourceBarrier(2, ownBars);

        if (takeoverA || (frame + 1u == framesTotal)) {
            transition(cmd, ownershipBuf.res.get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            cmd->CopyBufferRegion(ownershipReadback.get(), 0, ownershipBuf.res.get(), 0, size_t(kOwnershipTotalWords) * 4u);
            transition(cmd, ownershipBuf.res.get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        } else {
            transition(cmd, ownershipBuf.res.get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }

        transition(cmd, transientScratchUav.res.get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        {
            PassRootConstants rc{frame, frameJournalWords, frameBase, 2u};
            cmd->SetComputeRoot32BitConstants(0, 4, &rc, 0);
            cmd->SetComputeRootDescriptorTable(1, gpuAt(layout.feedbackReduceSlot(frame)));
            cmd->Dispatch(1, 1, 1);
            ++clusterDispatches; ++dynamicTableBinds;
        }
        transition(cmd, transientScratchUav.res.get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        transition(cmd, feedbackBuf.get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmd->CopyBufferRegion(feedbackReadback.get(), 0, feedbackBuf.get(), 0, kFeedbackWords * 4u);
        transition(cmd, feedbackBuf.get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        transition(cmd, temporalBuf[prevIdx].res.get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        transition(cmd, temporalBuf[currIdx].res.get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(cmd, temporalTex[prevIdx].res.get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        transition(cmd, temporalTex[currIdx].res.get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        if (frame + 1u == framesTotal) {
            transition(cmd, clusterJournal.get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            cmd->CopyBufferRegion(clusterJournalReadback.get(), 0, clusterJournal.get(), 0, journalBytes);
        }
    }

    // Minimal post-fence GPU->CPU feedback carry capture; heavy CPU oracle replay runs post-loop in finalizeValidation.
    void captureFrameFeedbackAfterFence(UINT frame, uint64_t completedFence) {
        if (!enabled) return;
        const bool takeoverA = ((frame % ownershipEpochFrames) == 3u);
        if (takeoverA) ++ownershipHandoffs;

        void* fbPtr = nullptr;
        check(feedbackReadback->Map(0, nullptr, &fbPtr), "feedback map");
        const auto* fb = static_cast<const uint32_t*>(fbPtr);
        std::memcpy(capturedFeedback[frame].data(), fb, kFeedbackWords * sizeof(uint32_t));
        const uint32_t nextCarry = mixHash32(fb[0], fb[31] ^ fb[63]);
        feedbackReadback->Unmap(0, nullptr);
        currentCarry = nextCarry;
        ++feedbackRoundtrips;

        if (takeoverA || (frame + 1u == framesTotal)) {
            void* ownPtr = nullptr;
            check(ownershipReadback->Map(0, nullptr, &ownPtr), "ownership map");
            const auto* ow = static_cast<const uint32_t*>(ownPtr);
            OwnershipSnapshot snap{};
            snap.frame = frame;
            for (UINT tid = 0; tid < kOwnershipActiveSlots; ++tid) {
                const UINT idx = tid * kOwnershipStride;
                snap.words[tid * 4u + 0u] = ow[idx];
                snap.words[tid * 4u + 1u] = ow[idx + 1u];
                snap.words[tid * 4u + 2u] = ow[kPageWords + idx];
                snap.words[tid * 4u + 3u] = ow[kPageWords + idx + 1u];
            }
            ownershipReadback->Unmap(0, nullptr);
            capturedOwnership.push_back(snap);
        }
        retired.drain(completedFence);
    }

    void finalizeValidation(const std::vector<Block>& baseWorld) {
        if (!enabled) return;
        oracle.initialize(framesTotal, frameJournalWords);
        std::vector<Block> simBlocks = baseWorld;
        size_t ownSnapIdx = 0;
        for (UINT frame = 0; frame < framesTotal; ++frame) {
            for (UINT k = 0; k < 64u && k < simBlocks.size(); ++k) simBlocks[k].mat = float((k + frame) % 6u);
            oracle.feedbackCarry = frameCarries[frame];
            if ((frame % ownershipEpochFrames) == 0u) oracle.writeCpuOwnershipEpochA(frame / ownershipEpochFrames);
            oracle.stepFrame(layout, frame, frameJournalWords, streamEpochFrames, ownershipEpochFrames, biomeUpdateFrames, simBlocks);

            UINT fbBad = 0u;
            for (UINT lane = 0; lane < kFeedbackWords; ++lane)
                fbBad += (capturedFeedback[frame][lane] != oracle.expectedFeedback[lane]);
            ownershipErrors += fbBad;
            if (frame == 0u && fbBad != 0u) {
                for (UINT lane = 0; lane < kFeedbackWords; ++lane) {
                    if (capturedFeedback[frame][lane] != oracle.expectedFeedback[lane]) {
                        std::printf("CLUSTER_FEEDBACK_FIRST lane=%u expected=%08x actual=%08x\n",
                            lane, oracle.expectedFeedback[lane], capturedFeedback[frame][lane]);
                        break;
                    }
                }
            }
            if (fbBad && (frame % streamEpochFrames) == 0u) ++lifecycleErrors;

            const bool takeoverA = ((frame % ownershipEpochFrames) == 3u);
            if (takeoverA || (frame + 1u == framesTotal)) {
                const auto& snap = capturedOwnership[ownSnapIdx++];
                for (UINT tid = 0; tid < kOwnershipActiveSlots; ++tid) {
                    const UINT idx = tid * kOwnershipStride;
                    ownershipErrors += (snap.words[tid * 4u + 0u] != oracle.ownerState[idx]);
                    ownershipErrors += (snap.words[tid * 4u + 1u] != oracle.ownerState[idx + 1u]);
                    ownershipErrors += (snap.words[tid * 4u + 2u] != oracle.ownerState[kPageWords + idx]);
                    ownershipErrors += (snap.words[tid * 4u + 3u] != oracle.ownerState[kPageWords + idx + 1u]);
                }
            }
        }

        void* jp = nullptr;
        check(clusterJournalReadback->Map(0, nullptr, &jp), "cluster journal map");
        const auto* words = static_cast<const uint32_t*>(jp);
        for (size_t i = 0; i < oracle.expectedJournal.size(); ++i) {
            if (words[i] != oracle.expectedJournal[i]) {
                if (clusterErrors == 0u) {
                    std::printf("CLUSTER_JOURNAL_FIRST word=%zu expected=%08x actual=%08x\n",
                        i, oracle.expectedJournal[i], words[i]);
                }
                ++clusterErrors;
            }
        }
        clusterJournalReadback->Unmap(0, nullptr);

        retired.drainAll();
        const uint64_t expectedGens = (uint64_t(framesTotal) + streamEpochFrames - 1u) / streamEpochFrames;
        if (streamingGenerations != expectedGens) ++lifecycleErrors;
        if (retired.createdCount != expectedGens * 3u) ++lifecycleErrors;
        if (retired.retiredCount != (expectedGens > 1u ? (expectedGens - 1u) * 3u : 0u)) ++lifecycleErrors;
    }

    UINT distinctTableLengths() const { return enabled ? 6u : 3u; }
};

} // namespace demo_cluster

