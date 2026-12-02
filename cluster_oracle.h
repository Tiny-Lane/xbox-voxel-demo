#pragma once
// CPU reference state and exact per-frame GPU readback oracle for cluster, ownership,
// ping-pong history, and streaming lifecycle passes.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include "cluster_data.h"

namespace demo_cluster {

struct ClusterOracleState {
    uint32_t feedbackCarry = kInitialFeedbackCarry;
    std::vector<uint32_t> ownerState;          // 32768 words (Region A page 0 + Region B page 1)
    std::vector<uint32_t> temporalBuf[2];      // 16384 words per ping-pong slot
    std::vector<uint32_t> temporalTex[2];      // 32x32 words per ping-pong slot
    std::vector<uint32_t> expectedJournal;     // frames * frameJournalWords
    std::array<uint32_t, kFeedbackWords> expectedFeedback{};
    std::array<uint32_t, 64> scratchCompact{}; // cluster staticCompact (slot 8)
    std::array<uint32_t, 32> scratchWide{};    // cluster staticWide (slot 4)
    std::array<uint32_t, 32> scratchAtlas{};   // batch 4

    // Single initialization path shared with initial GPU buffer/texture population.
    void initialize(UINT frames, UINT frameJournalWords) {
        feedbackCarry = kInitialFeedbackCarry;
        ownerState.assign(kOwnershipTotalWords, 0u);
        for (UINT i = 0; i < kPageWords; ++i) ownerState[kPageWords + i] = ownerInitB(i);
        for (UINT p = 0; p < 2u; ++p) {
            temporalBuf[p].resize(kPageWords);
            for (UINT i = 0; i < kPageWords; ++i) temporalBuf[p][i] = temporalBufInit(i);
            temporalTex[p].resize(size_t(kTemporalTexSize) * kTemporalTexSize);
            for (UINT y = 0; y < kTemporalTexSize; ++y)
                for (UINT x = 0; x < kTemporalTexSize; ++x)
                    temporalTex[p][size_t(y) * kTemporalTexSize + x] = temporalTexInit(x, y);
        }
        expectedJournal.assign(size_t(frames) * frameJournalWords, 0u);
    }

    // Populates Region A (page 0) for CPU ownership epochs; returns pointer to page 0 data for GPU upload.
    const uint32_t* writeCpuOwnershipEpochA(UINT ownerEpoch) {
        for (UINT i = 0; i < kPageWords; ++i) ownerState[i] = ownerCpuInitA(i, ownerEpoch, feedbackCarry);
        return ownerState.data();
    }

    uint32_t evalBufSlot(BufSlotKind kind, UINT elem, UINT frame, UINT streamGen, UINT prevIdx) const {
        switch (kind) {
            case BufSlotKind::Null: return 0u;
            case BufSlotKind::StaticPalette: return paletteWord(elem);
            case BufSlotKind::DynPage0: return dynamicSceneWord(0u, elem, frame, feedbackCarry, streamGen);
            case BufSlotKind::DynPage1: return dynamicSceneWord(1u, elem, frame, feedbackCarry, streamGen);
            case BufSlotKind::DynPage2: return dynamicSceneWord(2u, elem, frame, feedbackCarry, streamGen);
            case BufSlotKind::DynPage3: return dynamicSceneWord(3u, elem, frame, feedbackCarry, streamGen);
            case BufSlotKind::OwnerPage0: return ownerState[elem];
            case BufSlotKind::OwnerPage1: return ownerState[kPageWords + elem];
            case BufSlotKind::StreamChunk: return streamBufWord(elem, streamGen);
            case BufSlotKind::TemporalPrev: return temporalBuf[prevIdx][elem];
        }
        return 0u;
    }

    uint32_t evalTexSlot(TexSlotKind kind, UINT x, UINT y, UINT biomeEpoch, UINT streamGen, UINT prevIdx) const {
        switch (kind) {
            case TexSlotKind::Null: return 0u;
            case TexSlotKind::StaticLutMip0: return staticLutTexel(x, y, 0u);
            case TexSlotKind::StaticLutMip1: return staticLutTexel(x, y, 1u);
            case TexSlotKind::BiomeMip0: return biomeTexel(x, y, 0u, biomeEpoch);
            case TexSlotKind::BiomeMip1: return biomeTexel(x, y, 1u, biomeEpoch);
            case TexSlotKind::StreamMip0: return streamTexel(x, y, 0u, streamGen);
            case TexSlotKind::StreamMip1: return streamTexel(x, y, 1u, streamGen);
            case TexSlotKind::TemporalPrev: return temporalTex[prevIdx][size_t(y) * kTemporalTexSize + x];
        }
        return 0u;
    }

    // Mirrors CSCompact, CSWide, CSAtlas, ownership evolution, and feedback reduction for one frame.
    void stepFrame(const ClusterHeapLayout& layout, UINT frame, UINT frameJournalWords,
                   UINT streamEpochFrames, UINT ownershipEpochFrames, UINT biomeUpdateFrames,
                   const std::vector<Block>& blocks) {
        const UINT streamGen = frame / streamEpochFrames;
        const UINT biomeEpoch = frame / biomeUpdateFrames;
        const UINT prevIdx = frame & 1u;
        const UINT currIdx = (frame + 1u) & 1u;
        const UINT frameBase = frame * frameJournalWords;
        const uint32_t frameSalt = makeFrameSalt(frame, feedbackCarry);
        const UINT blockCount = static_cast<UINT>(blocks.size());

        // 1) CSCompact Role 0
        for (UINT cid = 0; cid < layout.compactCount; ++cid) {
            const bool isStatic = cid < layout.staticCompact;
            const CompactCbv cb = layout.makeCompactCbv(cid, frame, streamGen, feedbackCarry, frameSalt);
            const bool liveTex = compactHasLiveTex(cid, layout.staticCompact, frame);
            std::array<uint32_t, 64> acc{};
            for (UINT lane = 0; lane < 64u; ++lane) {
                const UINT baseIdx = (cid * 64u + lane * 17u) & 16383u;
                uint32_t h = mixHash32(cb.c0 ^ (frame << 12), cb.c1 ^ cb.c2 ^ cb.c3);
                h = mixHash32(h, cb.c4 ^ cb.c5 ^ cb.c6 ^ cb.c7);
                h = mixHash32(h, ownerState[baseIdx]);
                h = mixHash32(h, ownerState[kPageWords + baseIdx]);
                h = mixHash32(h, dynamicSceneWord((cid + lane) & 3u, baseIdx, frame, feedbackCarry, streamGen));
                const UINT tx = (lane + cid) & 63u, ty = (cid * 5u + lane) & 63u;
                h = mixHash32(h, liveTex ? (isStatic ? staticLutTexel(tx, ty, 0u) : streamTexel(tx, ty, 0u, streamGen)) : 0u);
                if (cid == layout.staticCompact) scratchCompact[lane] = h;
                acc[lane] = h;
            }
            uint32_t total = mixHash32(0xc0a90000u ^ cid, frame ^ cb.c3);
            for (UINT k = 0; k < 64u; ++k) total = mixHash32(total, acc[k]);
            expectedJournal[frameBase + cid] = total;
        }

        // 2) CSWide
        for (UINT cid = 0; cid < layout.wideCount; ++cid) {
            const UINT tier = layout.wideTier(cid);
            const bool nullSw = wideHasNullStaticCbv(tier, cid, frame);
            const uint32_t swXor = nullSw ? 0u : (0x574f524cu ^ blockCount ^ kPageWords ^ 0x3c6ef372u);
            const UINT blkMod = nullSw ? 1u : std::max(blockCount, 1u);
            const ClusterParamsCbv cb = layout.makeWideCbv(cid, frame, streamGen);
            std::array<uint32_t, 32> acc{};
            for (UINT lane = 0; lane < 32u; ++lane) {
                const UINT idx = (cb.sampleOffset + lane * 19u) & 16383u;
                const UINT histWord = (cid * 32u + lane) & 4095u;
                uint32_t matBits = 0u;
                std::memcpy(&matBits, &blocks[(cid * 32u + lane) % blkMod].mat, sizeof(matBits));

                uint32_t h = mixHash32(frame ^ (streamGen << 8), feedbackCarry ^ frameSalt);
                h = mixHash32(h, swXor);
                h = mixHash32(h, cb.clusterId ^ cb.sampleOffset ^ cb.nullMask ^ cb.clusterSalt);
                h = mixHash32(h, paletteWord(idx));
                h = mixHash32(h, dynamicSceneWord(lane & 3u, idx, frame, feedbackCarry, streamGen));
                h = mixHash32(h, matBits);
                h = mixHash32(h, (tier == 0u) ? paletteWord(idx) : streamBufWord(idx, streamGen));
                h = mixHash32(h, (tier < 2u) ? paletteWord(histWord) : temporalBuf[prevIdx][histWord]);
                h = mixHash32(h, ownerState[idx]);
                h = mixHash32(h, ownerState[kPageWords + idx]);

                const UINT ux64 = (lane * 2u + cid) & 63u, uy64 = (cid * 3u + lane) & 63u;
                const UINT ux32 = lane & 31u, uy32 = cid & 31u;
                h = mixHash32(h, staticLutTexel(ux64, uy64, 0u));
                h = mixHash32(h, staticLutTexel(ux32, uy32, 1u));
                h = mixHash32(h, biomeTexel(ux64, uy64, 0u, biomeEpoch));
                h = mixHash32(h, biomeTexel(ux32, uy32, 1u, biomeEpoch));
                h = mixHash32(h, (tier == 0u) ? staticLutTexel(ux64, uy64, 0u) : streamTexel(ux64, uy64, 0u, streamGen));
                h = mixHash32(h, (tier == 0u) ? staticLutTexel(ux32, uy32, 1u) : streamTexel(ux32, uy32, 1u, streamGen));
                h = mixHash32(h, (tier < 2u) ? staticLutTexel(ux32, uy32, 0u)
                                             : temporalTex[prevIdx][size_t(uy32) * kTemporalTexSize + ux32]);
                for (UINT b = 0; b < 4u; ++b)
                    h = mixHash32(h, evalBufSlot(wideOptBufKind(tier, cid, frame, b), (idx + b * 13u) & 16383u, frame, streamGen, prevIdx));
                for (UINT t = 0; t < 3u; ++t)
                    h = mixHash32(h, evalTexSlot(wideOptTexKind(tier, cid, frame, t), (lane + t * 7u) & 31u, (cid + t * 5u) & 31u, biomeEpoch, streamGen, prevIdx));

                const uint32_t nextHist = mixHash32(h, 0x7e490000u ^ frame ^ lane);
                if (tier == 2u) {
                    temporalBuf[currIdx][histWord] = nextHist;
                    temporalTex[currIdx][size_t(uy32) * kTemporalTexSize + ux32] = nextHist ^ 0x55aa0000u;
                }
                if (cid == layout.staticWide) scratchWide[lane] = h ^ (streamGen << 16);
                acc[lane] = h;
            }
            uint32_t total = mixHash32(0x1de24000u ^ cid, frame ^ cb.clusterSalt);
            for (UINT k = 0; k < 32u; ++k) total = mixHash32(total, acc[k]);
            expectedJournal[frameBase + layout.compactCount + cid] = total;
        }

        // 3) CSAtlas
        for (UINT bid = 0; bid < layout.atlasCount; ++bid) {
            const UINT tier = layout.atlasTier(bid);
            const ClusterParamsCbv cb = layout.makeAtlasCbv(bid, frame, streamGen);
            const OptionalAtlasCbv ob = atlasHasNullOptCbv(bid) ? OptionalAtlasCbv{} : layout.makeOptAtlasCbv(bid, frame, streamGen);
            std::array<uint32_t, 32> acc{};
            for (UINT lane = 0; lane < 32u; ++lane) {
                const UINT baseIdx = (cb.sampleOffset + lane * 23u) & 16383u;
                uint32_t h = mixHash32(frame ^ (streamGen << 8), feedbackCarry ^ frameSalt);
                h = mixHash32(h, 0x574f524cu ^ blockCount ^ kPageWords ^ 0x3c6ef372u);
                h = mixHash32(h, cb.clusterId ^ cb.sampleOffset ^ cb.nullMask ^ cb.clusterSalt);
                h = mixHash32(h, ob.atlasId ^ ob.atlasScale ^ ob.atlasMask ^ ob.atlasSalt);
                for (UINT b = 0; b < 16u; ++b)
                    h = mixHash32(h, evalBufSlot(atlasBufKind(tier, bid, frame, b), (baseIdx + b * 29u) & 16383u, frame, streamGen, prevIdx));
                for (UINT t = 0; t < 16u; ++t)
                    h = mixHash32(h, evalTexSlot(atlasTexKind(tier, bid, frame, t), (lane + t * 3u) & 31u, (bid * 2u + t) & 31u, biomeEpoch, streamGen, prevIdx));
                if (bid == 4u) scratchAtlas[lane] = h ^ 0xa71a5000u;
                acc[lane] = h;
            }
            uint32_t total = mixHash32(0xa71a4000u ^ bid, frame ^ cb.clusterSalt);
            for (UINT k = 0; k < 32u; ++k) total = mixHash32(total, acc[k]);
            expectedJournal[frameBase + layout.compactCount + layout.wideCount + bid] = total;
        }

        // 4) CSCompact Role 1 (Ownership Step)
        const bool takeoverA = ((frame % ownershipEpochFrames) == 3u);
        for (UINT tid = 0; tid < kOwnershipActiveSlots; ++tid) {
            const UINT wordIdx = tid * kOwnershipStride;
            const uint32_t regA = ownerState[wordIdx];
            const uint32_t regB = ownerState[kPageWords + wordIdx];
            const uint32_t sceneVal = dynamicSceneWord(0u, wordIdx & 16383u, frame, feedbackCarry, streamGen);
            const uint32_t histVal = temporalBuf[prevIdx][wordIdx & 16383u];
            const uint32_t biomeVal = biomeTexel(tid & 63u, (tid >> 2) & 63u, 0u, biomeEpoch);
            const uint32_t nextB = mixHash32(regB, regA ^ (frame * 0x9e3779b9u) ^ feedbackCarry ^ sceneVal ^ histVal ^ biomeVal);
            ownerState[kPageWords + wordIdx] = nextB;
            if (takeoverA) ownerState[wordIdx] = mixHash32(regA, nextB ^ (frame << 8) ^ feedbackCarry ^ 0xa5a50000u);
            if (tid == 0u) {
                expectedJournal[frameBase + layout.compactCount + layout.wideCount + layout.atlasCount] =
                    mixHash32(0x0a1e5000u ^ frame, nextB ^ frameSalt);
            }
        }

        // 5) CSCompact Role 2 (Feedback Reduce)
        for (UINT lane = 0; lane < kFeedbackWords; ++lane) {
            uint32_t h = mixHash32(0xfeed0000u ^ lane, frame ^ streamGen ^ feedbackCarry ^ frameSalt);
            for (UINT k = lane; k < frameJournalWords; k += kFeedbackWords)
                h = mixHash32(h, expectedJournal[frameBase + k]);
            const UINT ownerIdx = lane * 256u;
            h = mixHash32(h, ownerState[ownerIdx]);
            h = mixHash32(h, ownerState[kPageWords + ownerIdx]);
            h = mixHash32(h, scratchCompact[lane]);
            h = mixHash32(h, scratchWide[lane & 31u]);
            h = mixHash32(h, scratchAtlas[lane & 31u]);
            h = mixHash32(h, streamTexel(lane & 63u, (lane * 3u) & 63u, 0u, streamGen));
            h = mixHash32(h, streamTexel(lane & 31u, (lane * 5u) & 31u, 1u, streamGen));
            expectedFeedback[lane] = h;
        }
    }
};

} // namespace demo_cluster

