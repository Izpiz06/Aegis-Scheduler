#include "aegis/runtime/telemetry_collector.h"
#include <algorithm>
#include <chrono>
#include <dlfcn.h>
#include <fstream>
#include <sstream>
#include <string>

namespace {

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

TelemetryCollector::~TelemetryCollector() {
    if (nvml_handle_) {
        using shutdown_fn = int (*)();
        auto fn = reinterpret_cast<shutdown_fn>(dlsym(nvml_handle_, "nvmlShutdown"));
        if (fn) fn();
        dlclose(nvml_handle_);
        nvml_handle_ = nullptr;
    }
}

void TelemetryCollector::probe_nvml() {
    if (nvml_probed_) return;
    nvml_probed_ = true;
    nvml_handle_ = dlopen("libnvidia-ml.so.1", RTLD_LAZY);
    if (!nvml_handle_) return;

    using init_fn = int (*)();
    auto init = reinterpret_cast<init_fn>(dlsym(nvml_handle_, "nvmlInit_v2"));
    if (!init) init = reinterpret_cast<init_fn>(dlsym(nvml_handle_, "nvmlInit"));
    if (!init || init() != 0) {
        dlclose(nvml_handle_);
        nvml_handle_ = nullptr;
    }
}

float TelemetryCollector::sample_cpu_util() {
    std::ifstream in("/proc/stat");
    if (!in.is_open()) return 0.0f;

    std::string label;
    uint64_t user = 0, nice = 0, sys = 0, idle = 0, iowait = 0, irq = 0, softirq = 0;
    if (!(in >> label >> user >> nice >> sys >> idle >> iowait >> irq >> softirq)) {
        return 0.0f;
    }

    uint64_t idle_all = idle + iowait;
    uint64_t total = user + nice + sys + idle_all + irq + softirq;

    float util = 0.0f;
    if (prev_cpu_total_ > 0 && total > prev_cpu_total_) {
        uint64_t d_total = total - prev_cpu_total_;
        uint64_t d_idle = (idle_all >= prev_cpu_idle_) ? (idle_all - prev_cpu_idle_) : 0;
        util = static_cast<float>(d_total - d_idle) / static_cast<float>(d_total);
    }
    prev_cpu_total_ = total;
    prev_cpu_idle_ = idle_all;
    return std::clamp(util, 0.0f, 1.0f);
}

float TelemetryCollector::sample_ddr_pressure() {
    std::ifstream in("/proc/meminfo");
    if (!in.is_open()) return 0.0f;

    uint64_t total_kb = 0, avail_kb = 0;
    std::string key;
    uint64_t val = 0;
    std::string unit;
    while (in >> key >> val >> unit) {
        if (key == "MemTotal:") total_kb = val;
        else if (key == "MemAvailable:") avail_kb = val;
        if (total_kb > 0 && avail_kb > 0) break;
    }
    if (total_kb == 0 || avail_kb > total_kb) return 0.0f;
    return std::clamp(
        static_cast<float>(total_kb - avail_kb) / static_cast<float>(total_kb),
        0.0f, 1.0f);
}

double TelemetryCollector::sample_rapl_watts(bool& ok) {
    ok = false;
    std::ifstream in("/sys/class/powercap/intel-rapl/intel-rapl:0/energy_uj");
    if (!in.is_open()) return 0.0;

    uint64_t uj = 0;
    if (!(in >> uj)) return 0.0;

    int64_t ts = now_ms();
    double watts = 0.0;
    if (prev_rapl_ts_ms_ > 0 && ts > prev_rapl_ts_ms_ && uj >= prev_rapl_uj_) {
        double dt_s = static_cast<double>(ts - prev_rapl_ts_ms_) / 1000.0;
        double d_j = static_cast<double>(uj - prev_rapl_uj_) / 1e6;
        watts = d_j / dt_s;
        ok = true;
    }
    prev_rapl_uj_ = uj;
    prev_rapl_ts_ms_ = ts;
    return watts;
}

bool TelemetryCollector::sample_nvml_gpu(ResourceVec& vec, double& watts, bool& throttled) {
    probe_nvml();
    if (!nvml_handle_) return false;

    using get_handle_fn = int (*)(unsigned int, void**);
    struct NvmlUtil { unsigned int gpu; unsigned int memory; };
    using get_util_fn = int (*)(void*, NvmlUtil*);
    using get_power_fn = int (*)(void*, unsigned int*);

    auto get_handle = reinterpret_cast<get_handle_fn>(dlsym(nvml_handle_, "nvmlDeviceGetHandleByIndex_v2"));
    auto get_util = reinterpret_cast<get_util_fn>(dlsym(nvml_handle_, "nvmlDeviceGetUtilizationRates"));
    auto get_power = reinterpret_cast<get_power_fn>(dlsym(nvml_handle_, "nvmlDeviceGetPowerUsage"));

    void* dev = nullptr;
    if (!get_handle || get_handle(0, &dev) != 0 || !dev) return false;

    NvmlUtil u{0, 0};
    if (get_util && get_util(dev, &u) == 0) {
        vec.sm = std::clamp(static_cast<float>(u.gpu) / 100.0f, 0.0f, 1.0f);
        vec.hbm = std::clamp(static_cast<float>(u.memory) / 100.0f, 0.0f, 1.0f);
    }
    unsigned int mw = 0;
    if (get_power && get_power(dev, &mw) == 0) {
        watts = static_cast<double>(mw) / 1000.0;
    }
    throttled = false;
    return true;
}

TelemetrySample TelemetryCollector::sample() {
    TelemetrySample s;
    s.load.cpu = sample_cpu_util();
    s.load.ddr = sample_ddr_pressure();
    s.host_power_watts = sample_rapl_watts(s.has_live_rapl);
    s.has_live_gpu = sample_nvml_gpu(s.load, s.gpu_power_watts, s.gpu_throttled);
    return s;
}
