#pragma once
#include <cstddef>
#include <cstdint>

static constexpr uint32_t kIndirectProducerFlag=0x80000000u;
static constexpr uint32_t kWorkerProducerFlag=0x40000000u;
static constexpr uint32_t kAliasWriterFlag=0x20000000u;
static constexpr uint32_t kAliasSampleFlag=0x10000000u;
static constexpr uint32_t kHdrMarkerFlag=0x08000000u;
static constexpr uint32_t kIndirectExecuteMode=0x40000000u;
static constexpr uint32_t kIndirectProducerMagic=0x1d1ec700u;
static constexpr uint32_t kIndirectExecuteMagic=0xecec7000u;
static constexpr uint32_t kWorkerMagic=0x57a77000u;
static constexpr unsigned kAliasMip0Width=32;
static constexpr unsigned kAliasMip1Width=16;
static constexpr unsigned kAliasSampleWords=kAliasMip0Width*kAliasMip0Width+kAliasMip1Width*kAliasMip1Width;
static constexpr unsigned kFeedbackWords=64;
static constexpr unsigned kOwnershipWordsPerPage=16384;
static constexpr unsigned kOwnershipTotalWords=kOwnershipWordsPerPage*2;
static constexpr unsigned kOwnershipStride=64;
static constexpr unsigned kOwnershipActiveSlots=256;

static inline uint32_t mixHash32(uint32_t h,uint32_t v){
    h^=v+0x9e3779b9u+(h<<6)+(h>>2);
    h^=(h>>16);
    h*=0x7feb352du;
    h^=(h>>15);
    return h;
}

struct StressReadbackLayout {
    // One compact marker range per frame, followed by the final alias samples.
    unsigned descriptorWord, indirectProducerWord, indirectExecuteWord, workerWord;
    unsigned frameWords, aliasSampleWord;
    size_t byteCount;

    StressReadbackLayout(unsigned tags,unsigned indirect,unsigned workers,unsigned frames,bool alias):
        descriptorWord(16384/sizeof(uint32_t)),
        indirectProducerWord(descriptorWord+tags),
        indirectExecuteWord(indirectProducerWord+indirect),
        workerWord(indirectExecuteWord+indirect),
        frameWords(tags+2*indirect+workers),
        aliasSampleWord(descriptorWord+frames*frameWords),
        byteCount(size_t(aliasSampleWord+(alias?kAliasSampleWords:0))*sizeof(uint32_t)) {}
    unsigned at(unsigned base,unsigned frame) const { return base+frame*frameWords; }
};

static uint32_t aliasMip0Value(unsigned x,unsigned y,unsigned frame){
    return 0x3f000000u+((x+y*kAliasMip0Width)<<12)+(frame&0xfffu);
}

static uint32_t aliasMip1Value(unsigned x,unsigned y,unsigned frame){
    return 0x3f400000u+((x+y*kAliasMip1Width)<<11)+(frame&0x7ffu);
}
