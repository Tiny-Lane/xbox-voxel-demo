// Realistic multi-table compute passes for descriptor, UMA, lifecycle, and ownership coverage.
// Original deterministic shaders; identical source for Windows x64 and Xbox Scarlett.

cbuffer PassRootConstants : register(b0) {
    uint passTick;
    uint passIndex;
    uint passJournalOffset;
    uint passFlags;
};

uint mixHash(uint h, uint v) {
    h ^= v + 0x9e3779b9u + (h << 6) + (h >> 2);
    h ^= (h >> 16);
    h *= 0x7feb352du;
    h ^= (h >> 15);
    return h;
}

// ============================================================================
// Pass 1: Compact 6-slot mixed CBV + SRV + UAV table
//   Role 0 (passFlags & 3 == 0): Compact cluster pass (nullable SRV t2 + nullable UAV u0)
//   Role 1 (passFlags & 3 == 1): CPU/GPU ownership evolution on ownershipBuf (u0)
//   Role 2 (passFlags & 3 == 2): Per-frame GPU->CPU feedback reduction into feedbackBuf (u1)
// ============================================================================
#define CLUSTER_COMPACT_RS "RootConstants(num32BitConstants=4,b0),DescriptorTable(CBV(b1,numDescriptors=1),SRV(t0,numDescriptors=3),UAV(u0,numDescriptors=2))"

cbuffer CompactCbuf : register(b1) {
    uint c0;
    uint c1;
    uint c2;
    uint c3;
    uint c4;
    uint c5;
    uint c6;
    uint c7;
};

StructuredBuffer<uint> compactSrv0 : register(t0);
StructuredBuffer<uint> compactSrv1 : register(t1);
Texture2D<uint> compactTex : register(t2);
RWByteAddressBuffer compactUav0 : register(u0);
RWByteAddressBuffer compactUav1 : register(u1);

groupshared uint g_compactAcc[64];

[RootSignature(CLUSTER_COMPACT_RS)]
[numthreads(64, 1, 1)]
void CSCompact(uint3 gtid : SV_GroupThreadID, uint3 dtid : SV_DispatchThreadID) {
    uint role = passFlags & 3u;
    if (role == 1u) {
        // Ownership evolution pass: 256 threads across 4 groups.
        // Page 0 (words 0..16383) is Region A (CPU-authored at epoch start, GPU-mutated mid-epoch).
        // Page 1 (words 16384..32767) is Region B (GPU-owned across frames).
        uint tid = dtid.x;
        if (tid < 256u) {
            uint wordIdx = tid * 64u;
            uint regA = compactUav0.Load(wordIdx * 4u);
            uint regB = compactUav0.Load((16384u + wordIdx) * 4u);
            uint sceneVal = compactSrv0[wordIdx & 16383u];
            uint histVal = compactSrv1[wordIdx & 16383u];
            uint biomeVal = compactTex.Load(int3(tid & 63u, (tid >> 2) & 63u, 0));
            uint nextB = mixHash(regB, regA ^ (passTick * 0x9e3779b9u) ^ c6 ^ sceneVal ^ histVal ^ biomeVal);
            compactUav0.Store((16384u + wordIdx) * 4u, nextB);
            if ((passFlags & 4u) != 0u) {
                uint nextA = mixHash(regA, nextB ^ (passTick << 8) ^ c6 ^ 0xa5a50000u);
                compactUav0.Store(wordIdx * 4u, nextA);
            }
            if (tid == 0u) {
                uint marker = mixHash(0x0a1e5000u ^ passTick, nextB ^ c7);
                compactUav1.Store(passJournalOffset * 4u, marker);
            }
        }
        return;
    }

    if (role == 2u) {
        // Per-frame GPU->CPU feedback reduction: 64 threads produce 64 deterministic words.
        uint lane = gtid.x;
        uint journalCount = passIndex;
        uint h = mixHash(0xfeed0000u ^ lane, passTick ^ c5 ^ c6 ^ c7);
        [loop] for (uint k = lane; k < journalCount; k += 64u) {
            uint jw = compactUav0.Load((passJournalOffset + k) * 4u);
            h = mixHash(h, jw);
        }
        // Fold post-mutation ownership Region A & Region B, all 3 transient scratch slices (t1), and stream texture (t2).
        uint ownerIdx = lane * 256u;
        h = mixHash(h, compactSrv0[ownerIdx]);
        h = mixHash(h, compactSrv0[16384u + ownerIdx]);
        h = mixHash(h, compactSrv1[512u + lane]);
        h = mixHash(h, compactSrv1[4224u + (lane & 31u)]);
        h = mixHash(h, compactSrv1[8320u + (lane & 31u)]);
        h = mixHash(h, compactTex.Load(int3(lane & 63u, (lane * 3u) & 63u, 0)));
        h = mixHash(h, compactTex.Load(int3(lane & 31u, (lane * 5u) & 31u, 1)));
        compactUav1.Store(lane * 4u, h);
        return;
    }

    // Role 0: Compact cluster compute pass (64 lanes -> groupshared deterministic reduction).
    uint lane = gtid.x;
    uint baseIdx = (passIndex * 64u + lane * 17u) & 16383u;
    uint pageSel = ((passIndex + lane) & 3u) * 16384u;
    uint h = mixHash(c0 ^ (passTick << 12), c1 ^ c2 ^ c3);
    h = mixHash(h, c4 ^ c5 ^ c6 ^ c7);
    h = mixHash(h, compactSrv0[baseIdx]);
    h = mixHash(h, compactSrv0[16384u + baseIdx]);
    h = mixHash(h, compactSrv1[pageSel + baseIdx]);
    // compactTex may be a genuine NULL SRV on alternating clusters; D3D12 guarantees Load returns 0.
    h = mixHash(h, compactTex.Load(int3((lane + passIndex) & 63u, (passIndex * 5u + lane) & 63u, 0)));
    // compactUav0 may be a genuine NULL UAV on alternating clusters; D3D12 discards writes cleanly.
    uint scratchWord = (passIndex * 64u + lane) & 4095u;
    compactUav0.Store(scratchWord * 4u, h);
    g_compactAcc[lane] = h;
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0u) {
        uint total = mixHash(0xc0a90000u ^ passIndex, passTick ^ c3);
        [loop] for (uint k = 0u; k < 64u; ++k) {
            total = mixHash(total, g_compactAcc[k]);
        }
        compactUav1.Store(passJournalOffset * 4u, total);
    }
}

// ============================================================================
// Pass 2: Wide 24-slot mixed CBV + SRV + UAV table (3 CBV + 17 SRV + 4 UAV)
// ============================================================================
#define CLUSTER_WIDE_RS "RootConstants(num32BitConstants=4,b0),DescriptorTable(CBV(b1,numDescriptors=3),SRV(t0,numDescriptors=17),UAV(u0,numDescriptors=4))"

cbuffer WideFrameCBV : register(b1) {
    float4 wideSunAndScale;
    uint wideFrameTick;
    uint wideStreamGen;
    uint wideFeedbackCarry;
    uint wideFrameSalt;
};

cbuffer WideStaticWorldCBV : register(b2) {
    uint wideWorldMagic;
    uint wideBlockCount;
    uint widePaletteStride;
    uint wideStaticSalt;
};

cbuffer WideClusterCBV : register(b3) {
    uint wideClusterId;
    uint wideSampleOffset;
    uint wideNullMask;
    uint wideClusterSalt;
};

StructuredBuffer<uint> wideStaticPalette : register(t0);
StructuredBuffer<uint> wideDynamicScene : register(t1);
StructuredBuffer<float4> wideBlocks : register(t2);
StructuredBuffer<uint> wideStreamChunk : register(t3);
StructuredBuffer<uint> wideTemporalPrev : register(t4);
StructuredBuffer<uint> wideOwnership : register(t5);
Texture2D<uint> wideStaticLut : register(t6);
Texture2D<uint> wideDynamicBiome : register(t7);
Texture2D<uint> wideStreamDetail : register(t8);
Texture2D<uint> wideTemporalTexPrev : register(t9);
StructuredBuffer<uint> wideOptBufs[4] : register(t10);
Texture2D<uint> wideOptTexs[3] : register(t14);

RWByteAddressBuffer wideTemporalCurr : register(u0);
RWTexture2D<uint> wideTemporalTexCurr : register(u1);
RWByteAddressBuffer wideJournal : register(u2);
RWByteAddressBuffer wideScratchUav : register(u3);

groupshared uint g_wideAcc[32];

[RootSignature(CLUSTER_WIDE_RS)]
[numthreads(32, 1, 1)]
void CSWide(uint3 gtid : SV_GroupThreadID) {
    uint lane = gtid.x;
    uint cid = passIndex;
    uint idx = (wideSampleOffset + lane * 19u) & 16383u;
    uint blockIdx = (cid * 32u + lane) % max(wideBlockCount, 1u);
    uint pageIdx = (lane & 3u) * 16384u;

    uint h = mixHash(wideFrameTick ^ (wideStreamGen << 8), wideFeedbackCarry ^ wideFrameSalt);
    // wideStaticWorldCBV (b2) is a genuine NULL CBV on selected clusters -> loads return 0.
    h = mixHash(h, wideWorldMagic ^ wideBlockCount ^ widePaletteStride ^ wideStaticSalt);
    h = mixHash(h, wideClusterId ^ wideSampleOffset ^ wideNullMask ^ wideClusterSalt);

    h = mixHash(h, wideStaticPalette[idx]);
    h = mixHash(h, wideDynamicScene[pageIdx + idx]);
    h = mixHash(h, asuint(wideBlocks[blockIdx].w));
    h = mixHash(h, wideStreamChunk[idx]);
    uint histWord = (cid * 32u + lane) & 4095u;
    h = mixHash(h, wideTemporalPrev[histWord]);
    h = mixHash(h, wideOwnership[idx]);
    h = mixHash(h, wideOwnership[16384u + idx]);

    uint2 uv64 = uint2((lane * 2u + cid) & 63u, (cid * 3u + lane) & 63u);
    uint2 uv32 = uint2(lane & 31u, cid & 31u);
    h = mixHash(h, wideStaticLut.Load(int3(uv64, 0)));
    h = mixHash(h, wideStaticLut.Load(int3(uv32, 1)));
    h = mixHash(h, wideDynamicBiome.Load(int3(uv64, 0)));
    h = mixHash(h, wideDynamicBiome.Load(int3(uv32, 1)));
    h = mixHash(h, wideStreamDetail.Load(int3(uv64, 0)));
    h = mixHash(h, wideStreamDetail.Load(int3(uv32, 1)));
    h = mixHash(h, wideTemporalTexPrev.Load(int3(uv32, 0)));

    // Read all 4 optional buffers and 3 optional textures (mix of live views and NULL descriptors).
    [unroll] for (uint b = 0u; b < 4u; ++b) {
        h = mixHash(h, wideOptBufs[b][(idx + b * 13u) & 16383u]);
    }
    [unroll] for (uint t = 0u; t < 3u; ++t) {
        h = mixHash(h, wideOptTexs[t].Load(int3((lane + t * 7u) & 31u, (cid + t * 5u) & 31u, 0)));
    }

    // Write ping-pong GPU history buffer & texture for next frame, plus optional/nullable scratch UAV.
    uint nextHist = mixHash(h, 0x7e490000u ^ passTick ^ lane);
    wideTemporalCurr.Store(histWord * 4u, nextHist);
    wideTemporalTexCurr[uv32] = nextHist ^ 0x55aa0000u;
    wideScratchUav.Store((4096u + histWord) * 4u, h ^ (wideStreamGen << 16));

    g_wideAcc[lane] = h;
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0u) {
        uint total = mixHash(0x1de24000u ^ cid, passTick ^ wideClusterSalt);
        [loop] for (uint k = 0u; k < 32u; ++k) {
            total = mixHash(total, g_wideAcc[k]);
        }
        wideJournal.Store(passJournalOffset * 4u, total);
    }
}

// ============================================================================
// Pass 3: Large 40-slot sparse mixed table (4 CBV + 32 SRV + 4 UAV)
// ============================================================================
#define SCENE_ATLAS_RS "RootConstants(num32BitConstants=4,b0),DescriptorTable(CBV(b1,numDescriptors=4),SRV(t0,numDescriptors=32),UAV(u0,numDescriptors=4))"

cbuffer AtlasFrameCBV : register(b1) {
    float4 atlasSunAndScale;
    uint atlasFrameTick;
    uint atlasStreamGen;
    uint atlasFeedbackCarry;
    uint atlasFrameSalt;
};

cbuffer AtlasStaticCBV : register(b2) {
    uint atlasWorldMagic;
    uint atlasBlockCount;
    uint atlasPaletteStride;
    uint atlasStaticSalt;
};

cbuffer AtlasBatchCBV : register(b3) {
    uint atlasBatchId;
    uint atlasSampleOffset;
    uint atlasSlotMask;
    uint atlasBatchSalt;
};

cbuffer AtlasOptionalCBV : register(b4) {
    uint atlasOptId;
    uint atlasOptScale;
    uint atlasOptMask;
    uint atlasOptSalt;
};

StructuredBuffer<uint> atlasBufs[16] : register(t0);
Texture2D<uint> atlasTexs[16] : register(t16);

RWByteAddressBuffer atlasJournal : register(u0);
RWByteAddressBuffer atlasAuxUav : register(u1);
RWByteAddressBuffer atlasScratchUav : register(u2);
RWByteAddressBuffer atlasOptionalUav : register(u3);

groupshared uint g_atlasAcc[32];

[RootSignature(SCENE_ATLAS_RS)]
[numthreads(32, 1, 1)]
void CSAtlas(uint3 gtid : SV_GroupThreadID) {
    uint lane = gtid.x;
    uint bid = passIndex;
    uint baseIdx = (atlasSampleOffset + lane * 23u) & 16383u;

    uint h = mixHash(atlasFrameTick ^ (atlasStreamGen << 8), atlasFeedbackCarry ^ atlasFrameSalt);
    h = mixHash(h, atlasWorldMagic ^ atlasBlockCount ^ atlasPaletteStride ^ atlasStaticSalt);
    h = mixHash(h, atlasBatchId ^ atlasSampleOffset ^ atlasSlotMask ^ atlasBatchSalt);
    // b4 is a genuine NULL CBV on odd batches -> loads return 0.
    h = mixHash(h, atlasOptId ^ atlasOptScale ^ atlasOptMask ^ atlasOptSalt);

    [unroll] for (uint b = 0u; b < 16u; ++b) {
        uint elem = (baseIdx + b * 29u) & 16383u;
        h = mixHash(h, atlasBufs[b][elem]);
    }
    [unroll] for (uint t = 0u; t < 16u; ++t) {
        uint2 uv = uint2((lane + t * 3u) & 31u, (bid * 2u + t) & 31u);
        h = mixHash(h, atlasTexs[t].Load(int3(uv, 0)));
    }

    uint scratchWord = 8192u + ((bid * 32u + lane) & 4095u);
    atlasScratchUav.Store(scratchWord * 4u, h ^ 0xa71a5000u);
    // u3 may be a genuine NULL UAV on odd batches.
    atlasOptionalUav.Store(((bid * 32u + lane) & 1023u) * 4u, h);

    g_atlasAcc[lane] = h;
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0u) {
        uint total = mixHash(0xa71a4000u ^ bid, passTick ^ atlasBatchSalt);
        [loop] for (uint k = 0u; k < 32u; ++k) {
            total = mixHash(total, g_atlasAcc[k]);
        }
        atlasJournal.Store(passJournalOffset * 4u, total);
        atlasAuxUav.Store((bid & 255u) * 4u, total ^ atlasFrameSalt);
    }
}
