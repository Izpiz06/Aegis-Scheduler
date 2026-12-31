#pragma once

#include "aegis/adapter/scheduler_adapter.h"

/**
 * @brief SchedulerAdapter implementation backed by local ClusterEngine.
 *
 * Enforces hard PolicyBounds on all external or agentic policy updates before
 * forwarding them to ClusterEngine.
 */
class LocalClusterAdapter : public SchedulerAdapter {
private:
    ClusterEngine& engine_;
    PolicyBounds bounds_;
    PolicyConfig active_policy_;

public:
    explicit LocalClusterAdapter(ClusterEngine& engine,
                                 PolicyBounds bounds = PolicyBounds{});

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

    const PolicyConfig& get_active_policy() const;
    const PolicyBounds& get_bounds() const;
};
