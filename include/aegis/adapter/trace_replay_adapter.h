#pragma once

#include "aegis/adapter/scheduler_adapter.h"
#include "aegis/model/resource_vec.h"
#include <string>
#include <vector>

/**
 * @brief Single trace job entry parsed from CSV or SWF logs (e.g., MIT Supercloud / PM100).
 */
struct TraceJobEntry {
    int job_id = 0;
    int64_t submit_ms = 0;
    int64_t runtime_ms = 0;
    int cpus = 1;
    int gpus = 0;
    int memory_mb = 512;
    ResourceVec profile_vec{};
};

/**
 * @brief Replay adapter ingesting SWF/CSV workload traces for deterministic ablations.
 */
class TraceReplayAdapter : public SchedulerAdapter {
private:
    ClusterEngine& engine_;
    std::vector<TraceJobEntry> trace_entries_;
    size_t cursor_ = 0;
    PolicyConfig active_policy_;
    PolicyBounds bounds_;

public:
    explicit TraceReplayAdapter(ClusterEngine& engine,
                                PolicyBounds bounds = PolicyBounds{});

    bool load_csv(const std::string& path);
    bool load_swf(const std::string& path);
    void add_entry(const TraceJobEntry& entry);

    size_t replay_next_batch(size_t max_jobs);
    size_t remaining_trace_count() const;
    const std::vector<TraceJobEntry>& get_entries() const;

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
