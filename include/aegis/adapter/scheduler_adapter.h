#pragma once

#include "aegis/runtime/cluster_engine.h"
#include "aegis/scheduling/effinciomer_engine.h"
#include <vector>
#include <memory>
#include <string>

/**
 * @brief Bounded policy configuration applied through SchedulerAdapter.
 */
struct PolicyConfig {
    SchedulingPolicy policy = SchedulingPolicy::BEST_FIT;
    int64_t backfill_slack_ms = -1; // -1 = dynamic monitor estimate
    double power_cap_watts = 0.0;   // 0 = unlimited
};

/**
 * @brief Hard safety bounds enforced on external/agentic policy updates.
 */
struct PolicyBounds {
    int64_t min_backfill_slack_ms = 50;
    int64_t max_backfill_slack_ms = 60000;
    double min_power_cap_watts = 100.0;
    double max_power_cap_watts = 10000.0;
};

/**
 * @brief Cluster-wide telemetry snapshot exposed to adapters and sidecar agents.
 */
struct ClusterMetrics {
    size_t pending_jobs = 0;
    size_t active_jobs = 0;
    size_t completed_jobs = 0;
    size_t failed_jobs = 0;
    double total_energy_joules = 0.0;
    double current_power_watts = 0.0;
    double power_cap_watts = 0.0;
};

/**
 * @brief Abstract adapter interface decoupling Aegis policies from the execution backend.
 *
 * Allows the same scheduling/energy-tuning policy engine to run standalone on
 * ClusterEngine or plug into an external workload manager (e.g., Slurm / Flux).
 */
class SchedulerAdapter {
public:
    virtual ~SchedulerAdapter() = default;

    virtual int submit(const std::string& owner,
                       const std::string& executable,
                       const std::vector<std::string>& arguments,
                       int cpus,
                       int memory_mb,
                       int gpus = 0,
                       int priority = 10,
                       int64_t time_limit_ms = 0,
                       int max_retries = 0) = 0;

    virtual std::vector<MonitoringEvent> poll() = 0;
    virtual bool dispatch(int job_id, int target_node_id, DispatchMode mode) = 0;
    virtual bool apply_actuation(int node_id, double power_cap_watts, int cpu_quota_pct) = 0;
    virtual HardwareTopology get_topology() const = 0;
    virtual PolicyConfig apply_policy(const PolicyConfig& requested) = 0;
    virtual ClusterMetrics get_metrics() const = 0;
    virtual std::vector<std::shared_ptr<Node>> get_nodes() const = 0;
    virtual std::vector<std::shared_ptr<Job>> get_all_jobs() const = 0;
};
