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

struct StressReadbackLayout {
    unsigned descriptorWord;
    unsigned indirectProducerWord;
    unsigned indirectExecuteWord;
    unsigned workerWord;
    unsigned aliasSampleWord;
    unsigned indirectCount;
    unsigned workerCount;
    unsigned tagCount;
    size_t byteCount;

    StressReadbackLayout(unsigned tags,unsigned indirect,unsigned workers,bool alias):
        descriptorWord(16384/sizeof(uint32_t)),
        indirectProducerWord(descriptorWord+tags),
        indirectExecuteWord(indirectProducerWord+indirect),
        workerWord(indirectExecuteWord+indirect),
        aliasSampleWord(workerWord+workers),
        indirectCount(indirect),workerCount(workers),tagCount(tags),
        byteCount(size_t(aliasSampleWord+(alias?kAliasSampleWords:0))*sizeof(uint32_t)) {}
};

static uint32_t aliasMip0Value(unsigned x,unsigned y){
    return 0x3f000000u+((x+y*kAliasMip0Width)<<12);
}

static uint32_t aliasMip1Value(unsigned x,unsigned y){
    return 0x3f400000u+((x+y*kAliasMip1Width)<<11);
}
