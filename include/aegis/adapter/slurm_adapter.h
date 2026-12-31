#pragma once

#include "aegis/adapter/scheduler_adapter.h"
#include <string>
#include <vector>

/**
 * @brief Slurm adapter wrapping squeue/sbatch/scontrol and optional nvidia-smi actuation.
 *
 * Supports dry_run mode for offline command-generation testing without a live Slurm controller.
 */
class SlurmAdapter : public SchedulerAdapter {
private:
    bool dry_run_;
    std::string partition_;
    PolicyConfig active_policy_;
    std::vector<std::string> command_log_;

    int run_shell_command(const std::string& cmd);

public:
    explicit SlurmAdapter(bool dry_run = true, std::string partition = "gpu");

    std::string build_sbatch_command(const std::string& executable,
                                     const std::vector<std::string>& args,
                                     int cpus,
                                     int memory_mb,
                                     int gpus,
                                     int64_t time_limit_ms) const;

    std::string build_actuation_command(int node_id,
                                        double power_cap_watts,
                                        int cpu_quota_pct) const;

    const std::vector<std::string>& get_command_log() const;

    int submit(const std::string& owner,
               const std::string& executable,
               const std::vector<std::string>& arguments,
               int cpus,
               int memory_mb,
               int gpus = 0,
               int priority = 10,
               int64_t time_limit_ms = 0,
               int max_retries = 0) override;

    std::vector<MonitoringEvent> poll() override;
    bool dispatch(int job_id, int target_node_id, DispatchMode mode) override;
    bool apply_actuation(int node_id, double power_cap_watts, int cpu_quota_pct) override;
    HardwareTopology get_topology() const override;
    PolicyConfig apply_policy(const PolicyConfig& requested) override;
    ClusterMetrics get_metrics() const override;
    std::vector<std::shared_ptr<Node>> get_nodes() const override;
    std::vector<std::shared_ptr<Job>> get_all_jobs() const override;
};
