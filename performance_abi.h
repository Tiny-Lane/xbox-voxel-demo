#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <stdexcept>

// Versioned title-owned wire result. No compatibility-layer private types,
// external process metrics, baseline decisions, or report generation.
struct DemoResultV1 {
    const char* scenario;
    const char* target;
    bool present,passed;
    unsigned frames;
    size_t measuredFrames;
    unsigned dispatches,presents;
    bool umaBuffer,umaTexture,umaColor,tiled;
    unsigned rayErrors,reflectionErrors,dynamicErrors,patternErrors,descriptorErrors,nonSky;
    bool descriptorChurn;
    unsigned descriptorSlots;
    uint64_t descriptorCopies,drawCalls;
    bool asyncCompute;
    uint64_t queueHandoffs;
    double medianMs,p95Ms,recordAvg,submitAvg,presentAvg,updateAvg,computeAvg,graphicsAvg,handoffAvg;
    uint64_t frameHash;
    unsigned indirectErrors,aliasErrors;
    uint64_t indirectCommands,commandLists,aliasPasses;
    unsigned workerThreads;
};
inline const char* jsonBool(bool b){return b?"true":"false";}
inline void writeDemoResult(const DemoResultV1& r){
    FILE* f=nullptr;
    if(fopen_s(&f,"result.json","wb")||!f)throw std::runtime_error("open result.json");
    const int written=std::fprintf(f,
        "{\n"
        "  \"schema_version\": 1,\n"
        "  \"scenario\": \"%s\",\n"
        "  \"target\": \"%s\",\n"
        "  \"present\": %s,\n"
        "  \"status\": \"%s\",\n"
        "  \"frames\": %u,\n"
        "  \"measured_frames\": %zu,\n"
        "  \"dispatches\": %u,\n"
        "  \"presents\": %u,\n"
        "  \"resource_mode\": {\"uma_buffer\": %s, \"uma_texture\": %s, \"uma_color_rt\": %s, \"tiled\": %s},\n"
        "  \"checks\": {\"ray_errors\": %u, \"reflection_errors\": %u, \"dynamic_errors\": %u, \"pattern_errors\": %u, \"descriptor_errors\": %u, \"indirect_errors\": %u, \"alias_errors\": %u, \"non_sky_pixels\": %u, \"total_checks\": 1024},\n"
        "  \"workload\": {\"descriptor_churn\": %s, \"descriptor_slots\": %u, \"descriptor_copies\": %llu, \"draw_calls\": %llu, \"async_compute\": %s, \"queue_handoffs\": %llu, \"indirect_commands\": %llu, \"command_lists\": %llu, \"alias_passes\": %llu, \"worker_threads\": %u},\n"
        "  \"timing\": {\"median_ms\": %.3f, \"p95_ms\": %.3f, \"record_avg_ms\": %.3f, \"submit_avg_ms\": %.3f, \"present_avg_ms\": %.3f, \"update_avg_ms\": %.3f, \"compute_avg_ms\": %.3f, \"graphics_avg_ms\": %.3f, \"queue_handoff_avg_ms\": %.3f},\n"
        "  \"artifacts\": {\"final_frame\": \"frame.bmp\", \"frame_hash\": \"%016llx\"}\n"
        "}\n",
        r.scenario,r.target,jsonBool(r.present),r.passed?"completed":"failed",
        r.frames,r.measuredFrames,r.dispatches,r.presents,
        jsonBool(r.umaBuffer),jsonBool(r.umaTexture),jsonBool(r.umaColor),jsonBool(r.tiled),
        r.rayErrors,r.reflectionErrors,r.dynamicErrors,r.patternErrors,r.descriptorErrors,r.indirectErrors,r.aliasErrors,r.nonSky,
        jsonBool(r.descriptorChurn),r.descriptorSlots,static_cast<unsigned long long>(r.descriptorCopies),
        static_cast<unsigned long long>(r.drawCalls),jsonBool(r.asyncCompute),static_cast<unsigned long long>(r.queueHandoffs),
        static_cast<unsigned long long>(r.indirectCommands),static_cast<unsigned long long>(r.commandLists),
        static_cast<unsigned long long>(r.aliasPasses),r.workerThreads,
        r.medianMs,r.p95Ms,r.recordAvg,r.submitAvg,r.presentAvg,r.updateAvg,r.computeAvg,r.graphicsAvg,r.handoffAvg,
        static_cast<unsigned long long>(r.frameHash));
    const bool failed=written<0 || std::fflush(f)!=0 || std::ferror(f)!=0;
    if(std::fclose(f)!=0 || failed)throw std::runtime_error("write result.json");
}
