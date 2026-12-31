#pragma once

#include "aegis/model/resource_vec.h"
#include <cstdint>

/**
 * @brief Snapshot of live host CPU/DDR/RAPL and optional GPU NVML counters.
 */
struct TelemetrySample {
    ResourceVec load;
    double host_power_watts = 0.0;
    double gpu_power_watts = 0.0;
    bool gpu_throttled = false;
    bool has_live_rapl = false;
    bool has_live_gpu = false;
};

/**
 * @brief Read-only safe hardware counter collector.
 *
 * Reads Linux /proc/stat, /proc/meminfo, and sysfs powercap/intel-rapl
 * where exposed without requiring root privileges. Optionally probes GPU
 * counters via runtime dlopen("libnvidia-ml.so.1") if available.
 */
class TelemetryCollector {
private:
    uint64_t prev_cpu_total_ = 0;
    uint64_t prev_cpu_idle_ = 0;
    uint64_t prev_rapl_uj_ = 0;
    int64_t prev_rapl_ts_ms_ = 0;

    void* nvml_handle_ = nullptr;
    bool nvml_probed_ = false;

    void probe_nvml();
    float sample_cpu_util();
    float sample_ddr_pressure();
    double sample_rapl_watts(bool& ok);
    bool sample_nvml_gpu(ResourceVec& vec, double& watts, bool& throttled);

public:
    TelemetryCollector() = default;
    ~TelemetryCollector();

    TelemetryCollector(const TelemetryCollector&) = delete;
    TelemetryCollector& operator=(const TelemetryCollector&) = delete;

    TelemetrySample sample();
};
