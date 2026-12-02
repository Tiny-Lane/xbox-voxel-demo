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
    double p99Ms,descriptorUpdateAvg,queueSubmitAvg,fenceWaitAvg,indirectRecordAvg;
    unsigned clusterErrors,ownershipErrors,lifecycleErrors;
    uint64_t clusterDispatches,nullDescriptorsBound;
    uint64_t staticTableBinds,streamingTableBinds,dynamicTableBinds;
    unsigned distinctTableLengths;
    uint64_t ownershipHandoffs,feedbackRoundtrips,streamingGenerations;
    uint64_t resourcesCreated,resourcesRetired;
    uint64_t cpuUmaTextureUpdates,cpuUmaBufferUpdates;
    double clusterRecordAvg,feedbackReadbackAvg;
    double gpuExecAvg;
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
        "  \"checks\": {\"ray_errors\": %u, \"reflection_errors\": %u, \"dynamic_errors\": %u, \"pattern_errors\": %u, \"descriptor_errors\": %u, \"indirect_errors\": %u, \"alias_errors\": %u, \"cluster_errors\": %u, \"ownership_errors\": %u, \"lifecycle_errors\": %u, \"non_sky_pixels\": %u, \"total_checks\": 1024},\n"
        "  \"workload\": {\"descriptor_churn\": %s, \"descriptor_slots\": %u, \"descriptor_copies\": %llu, \"draw_calls\": %llu, \"async_compute\": %s, \"queue_handoffs\": %llu, \"indirect_commands\": %llu, \"command_lists\": %llu, \"alias_passes\": %llu, \"worker_threads\": %u, \"cluster_dispatches\": %llu, \"null_descriptors_bound\": %llu, \"static_table_binds\": %llu, \"streaming_table_binds\": %llu, \"dynamic_table_binds\": %llu, \"distinct_table_lengths\": %u, \"ownership_handoffs\": %llu, \"feedback_roundtrips\": %llu, \"streaming_generations\": %llu, \"resources_created\": %llu, \"resources_retired\": %llu, \"cpu_uma_texture_updates\": %llu, \"cpu_uma_buffer_updates\": %llu},\n"
        "  \"timing\": {\"median_ms\": %.3f, \"p95_ms\": %.3f, \"record_avg_ms\": %.3f, \"submit_avg_ms\": %.3f, \"present_avg_ms\": %.3f, \"update_avg_ms\": %.3f, \"compute_avg_ms\": %.3f, \"graphics_avg_ms\": %.3f, \"queue_handoff_avg_ms\": %.3f, \"p99_ms\": %.3f, \"descriptor_update_avg_ms\": %.3f, \"queue_submit_avg_ms\": %.3f, \"fence_wait_avg_ms\": %.3f, \"indirect_record_avg_ms\": %.3f, \"cluster_record_avg_ms\": %.3f, \"feedback_readback_avg_ms\": %.3f, \"gpu_exec_avg_ms\": %.3f},\n"
        "  \"artifacts\": {\"final_frame\": \"frame.bmp\", \"frame_hash\": \"%016llx\"}\n"
        "}\n",
        r.scenario,r.target,jsonBool(r.present),r.passed?"completed":"failed",
        r.frames,r.measuredFrames,r.dispatches,r.presents,
        jsonBool(r.umaBuffer),jsonBool(r.umaTexture),jsonBool(r.umaColor),jsonBool(r.tiled),
        r.rayErrors,r.reflectionErrors,r.dynamicErrors,r.patternErrors,r.descriptorErrors,r.indirectErrors,r.aliasErrors,
        r.clusterErrors,r.ownershipErrors,r.lifecycleErrors,r.nonSky,
        jsonBool(r.descriptorChurn),r.descriptorSlots,static_cast<unsigned long long>(r.descriptorCopies),
        static_cast<unsigned long long>(r.drawCalls),jsonBool(r.asyncCompute),static_cast<unsigned long long>(r.queueHandoffs),
        static_cast<unsigned long long>(r.indirectCommands),static_cast<unsigned long long>(r.commandLists),
        static_cast<unsigned long long>(r.aliasPasses),r.workerThreads,
        static_cast<unsigned long long>(r.clusterDispatches),static_cast<unsigned long long>(r.nullDescriptorsBound),
        static_cast<unsigned long long>(r.staticTableBinds),static_cast<unsigned long long>(r.streamingTableBinds),
        static_cast<unsigned long long>(r.dynamicTableBinds),r.distinctTableLengths,
        static_cast<unsigned long long>(r.ownershipHandoffs),static_cast<unsigned long long>(r.feedbackRoundtrips),
        static_cast<unsigned long long>(r.streamingGenerations),
        static_cast<unsigned long long>(r.resourcesCreated),static_cast<unsigned long long>(r.resourcesRetired),
        static_cast<unsigned long long>(r.cpuUmaTextureUpdates),static_cast<unsigned long long>(r.cpuUmaBufferUpdates),
        r.medianMs,r.p95Ms,r.recordAvg,r.submitAvg,r.presentAvg,r.updateAvg,r.computeAvg,r.graphicsAvg,r.handoffAvg,
        r.p99Ms,r.descriptorUpdateAvg,r.queueSubmitAvg,r.fenceWaitAvg,r.indirectRecordAvg,
        r.clusterRecordAvg,r.feedbackReadbackAvg,r.gpuExecAvg,
        static_cast<unsigned long long>(r.frameHash));
    const bool failed=written<0 || std::fflush(f)!=0 || std::ferror(f)!=0;
    if(std::fclose(f)!=0 || failed)throw std::runtime_error("write result.json");
}
