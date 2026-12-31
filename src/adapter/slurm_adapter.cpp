#include "aegis/adapter/slurm_adapter.h"
#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <unistd.h>

SlurmAdapter::SlurmAdapter(bool dry_run, std::string partition)
    : dry_run_(dry_run),
      partition_(std::move(partition)) {}

int SlurmAdapter::run_shell_command(const std::string& cmd) {
    command_log_.push_back(cmd);
    if (dry_run_) {
        return 0;
    }
    return std::system(cmd.c_str());
}

std::string SlurmAdapter::build_sbatch_command(const std::string& executable,
                                               const std::vector<std::string>& args,
                                               int cpus,
                                               int memory_mb,
                                               int gpus,
                                               int64_t time_limit_ms) const {
    std::ostringstream oss;
    oss << "sbatch --parsable"
        << " --partition=" << partition_
        << " --cpus-per-task=" << std::max(1, cpus)
        << " --mem=" << std::max(1, memory_mb) << "M";
    if (gpus > 0) {
        oss << " --gres=gpu:" << gpus;
    }
    if (time_limit_ms > 0) {
        int64_t mins = std::max<int64_t>(1, (time_limit_ms + 59999) / 60000);
        oss << " --time=" << mins;
    }
    oss << " --wrap=\"" << executable;
    for (const auto& a : args) {
        oss << " " << a;
    }
    oss << "\"";
    return oss.str();
}

std::string SlurmAdapter::build_actuation_command(int node_id,
                                                  double power_cap_watts,
                                                  int cpu_quota_pct) const {
    std::ostringstream oss;
    if (power_cap_watts > 0.0) {
        oss << "nvidia-smi -i " << node_id << " -pl " << static_cast<int>(power_cap_watts);
    } else if (cpu_quota_pct > 0) {
        oss << "scontrol update NodeName=node" << node_id << " CpuBind=" << cpu_quota_pct;
    }
    return oss.str();
}

const std::vector<std::string>& SlurmAdapter::get_command_log() const {
    return command_log_;
}

int SlurmAdapter::submit(const std::string& /*owner*/,
                         const std::string& executable,
                         const std::vector<std::string>& arguments,
                         int cpus,
                         int memory_mb,
                         int gpus,
                         int /*priority*/,
                         int64_t time_limit_ms,
                         int /*max_retries*/) {
    std::string cmd = build_sbatch_command(executable, arguments, cpus, memory_mb, gpus, time_limit_ms);
    return (run_shell_command(cmd) == 0) ? static_cast<int>(command_log_.size()) : -1;
}

std::vector<MonitoringEvent> SlurmAdapter::poll() {
    run_shell_command("squeue -h -o \"%i %T %M\"");
    return {};
}

bool SlurmAdapter::dispatch(int job_id, int target_node_id, DispatchMode mode) {
    std::ostringstream oss;
    oss << "scontrol update JobId=" << job_id
        << " NodeList=node" << target_node_id
        << (mode == DispatchMode::PESSIMISTIC ? " Exclusive=yes" : " Shared=yes");
    return run_shell_command(oss.str()) == 0;
}

bool SlurmAdapter::apply_actuation(int node_id, double power_cap_watts, int cpu_quota_pct) {
    if (!dry_run_ && geteuid() != 0) {
        return false; // Gracefully fail when running without root privileges
    }
    std::string cmd = build_actuation_command(node_id, power_cap_watts, cpu_quota_pct);
    if (cmd.empty()) return false;
    return run_shell_command(cmd) == 0;
}

HardwareTopology SlurmAdapter::get_topology() const {
    return HwlocTopology::discover();
}

PolicyConfig SlurmAdapter::apply_policy(const PolicyConfig& requested) {
    active_policy_ = requested;
    return active_policy_;
}

ClusterMetrics SlurmAdapter::get_metrics() const {
    return ClusterMetrics{};
}

std::vector<std::shared_ptr<Node>> SlurmAdapter::get_nodes() const {
    return {};
}

std::vector<std::shared_ptr<Job>> SlurmAdapter::get_all_jobs() const {
    return {};
}
