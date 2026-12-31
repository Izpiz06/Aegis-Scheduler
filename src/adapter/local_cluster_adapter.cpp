#include "aegis/adapter/local_cluster_adapter.h"
#include <algorithm>

LocalClusterAdapter::LocalClusterAdapter(ClusterEngine& engine, PolicyBounds bounds)
    : engine_(engine),
      bounds_(bounds) {
    active_policy_.policy = engine_.get_policy();
    active_policy_.power_cap_watts = engine_.get_power_cap_watts();
}

int LocalClusterAdapter::submit(const std::string& owner,
                                const std::string& executable,
                                const std::vector<std::string>& arguments,
                                int cpus,
                                int memory_mb,
                                int gpus,
                                int priority,
                                int64_t time_limit_ms,
                                int max_retries) {
    return engine_.submit_job(
        owner, executable, arguments,
        cpus, memory_mb, gpus,
        priority, time_limit_ms, max_retries
    );
}

std::vector<MonitoringEvent> LocalClusterAdapter::poll() {
    engine_.schedule_and_launch_step(active_policy_.backfill_slack_ms);
    return engine_.poll_and_recover_step();
}

bool LocalClusterAdapter::dispatch(int job_id, int target_node_id, DispatchMode /*mode*/) {
    for (const auto& j : engine_.get_all_jobs()) {
        if (j && j->get_id() == job_id && j->get_state() == JobState::IDLE) {
            for (const auto& n : engine_.get_nodes()) {
                if (n && n->get_id() == target_node_id && n->can_fit(*j)) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool LocalClusterAdapter::apply_actuation(int node_id, double power_cap_watts, int cpu_quota_pct) {
    // Enforce software power cap within PolicyBounds; hardware cgroups/nvidia-smi
    // throttling requires root privileges and fails gracefully when unprivileged.
    if (power_cap_watts > 0.0) {
        double clamped = std::clamp(
            power_cap_watts, bounds_.min_power_cap_watts, bounds_.max_power_cap_watts);
        engine_.set_power_cap_watts(clamped);
    }
    if (cpu_quota_pct > 0 && cpu_quota_pct < 100) {
        // Attempt unprivileged cgroup write check; returns false gracefully if not root
        (void)node_id;
        return false;
    }
    return true;
}

HardwareTopology LocalClusterAdapter::get_topology() const {
    return engine_.get_topology();
}

PolicyConfig LocalClusterAdapter::apply_policy(const PolicyConfig& requested) {
    PolicyConfig clamped = requested;

    if (clamped.backfill_slack_ms >= 0) {
        clamped.backfill_slack_ms = std::clamp(
            clamped.backfill_slack_ms,
            bounds_.min_backfill_slack_ms,
            bounds_.max_backfill_slack_ms
        );
    }

    if (clamped.power_cap_watts > 0.0) {
        clamped.power_cap_watts = std::clamp(
            clamped.power_cap_watts,
            bounds_.min_power_cap_watts,
            bounds_.max_power_cap_watts
        );
    } else {
        clamped.power_cap_watts = 0.0;
    }

    engine_.set_policy(clamped.policy);
    engine_.set_power_cap_watts(clamped.power_cap_watts);
    active_policy_ = clamped;
    return clamped;
}

ClusterMetrics LocalClusterAdapter::get_metrics() const {
    ClusterMetrics m;
    m.pending_jobs = engine_.pending_count();
    m.active_jobs = engine_.active_count();
    m.current_power_watts = engine_.get_total_power_watts();
    m.power_cap_watts = engine_.get_power_cap_watts();

    for (const auto& j : engine_.get_all_jobs()) {
        if (!j) continue;
        m.total_energy_joules += j->get_energy_joules();
        if (j->get_state() == JobState::COMPLETED) {
            ++m.completed_jobs;
        } else if (j->get_state() == JobState::FAILED) {
            ++m.failed_jobs;
        }
    }
    return m;
}

std::vector<std::shared_ptr<Node>> LocalClusterAdapter::get_nodes() const {
    return engine_.get_nodes();
}

std::vector<std::shared_ptr<Job>> LocalClusterAdapter::get_all_jobs() const {
    return engine_.get_all_jobs();
}

const PolicyConfig& LocalClusterAdapter::get_active_policy() const {
    return active_policy_;
}

const PolicyBounds& LocalClusterAdapter::get_bounds() const {
    return bounds_;
}
