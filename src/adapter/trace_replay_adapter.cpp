#include "aegis/adapter/trace_replay_adapter.h"
#include <algorithm>
#include <fstream>
#include <sstream>

TraceReplayAdapter::TraceReplayAdapter(ClusterEngine& engine, PolicyBounds bounds)
    : engine_(engine),
      bounds_(bounds) {
    active_policy_.policy = engine_.get_policy();
}

void TraceReplayAdapter::add_entry(const TraceJobEntry& entry) {
    trace_entries_.push_back(entry);
}

bool TraceReplayAdapter::load_csv(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) return false;

    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line.rfind("job_id", 0) == 0) {
            continue;
        }
        std::stringstream ss(line);
        std::string tok;
        std::vector<std::string> cols;
        while (std::getline(ss, tok, ',')) {
            cols.push_back(tok);
        }
        if (cols.size() < 6) continue;

        TraceJobEntry e;
        e.job_id = std::stoi(cols[0]);
        e.submit_ms = std::stoll(cols[1]);
        e.runtime_ms = std::stoll(cols[2]);
        e.cpus = std::stoi(cols[3]);
        e.gpus = std::stoi(cols[4]);
        e.memory_mb = std::stoi(cols[5]);
        if (cols.size() >= 11) {
            e.profile_vec.cpu = std::stof(cols[6]);
            e.profile_vec.ddr = std::stof(cols[7]);
            e.profile_vec.sm = std::stof(cols[8]);
            e.profile_vec.hbm = std::stof(cols[9]);
            e.profile_vec.pcie = std::stof(cols[10]);
        }
        trace_entries_.push_back(e);
    }
    return true;
}

bool TraceReplayAdapter::load_swf(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) return false;

    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == ';') continue;
        std::istringstream iss(line);
        int64_t jid = 0, submit_s = 0, wait_s = 0, run_s = 0;
        int procs = 1;
        if (!(iss >> jid >> submit_s >> wait_s >> run_s >> procs)) continue;
        if (run_s <= 0 || procs <= 0) continue;

        TraceJobEntry e;
        e.job_id = static_cast<int>(jid);
        e.submit_ms = submit_s * 1000;
        e.runtime_ms = run_s * 1000;
        e.cpus = procs;
        e.memory_mb = procs * 512;
        trace_entries_.push_back(e);
    }
    return true;
}

size_t TraceReplayAdapter::replay_next_batch(size_t max_jobs) {
    size_t count = 0;
    while (cursor_ < trace_entries_.size() && count < max_jobs) {
        const auto& e = trace_entries_[cursor_++];
        double sec = std::max(0.01, static_cast<double>(e.runtime_ms) / 1000.0);
        std::ostringstream dur;
        dur << sec;
        engine_.submit_job(
            "trace", "/bin/sleep", {dur.str()},
            e.cpus, e.memory_mb, e.gpus, 10, e.runtime_ms + 2000, 0);
        ++count;
    }
    return count;
}

size_t TraceReplayAdapter::remaining_trace_count() const {
    return (cursor_ < trace_entries_.size()) ? (trace_entries_.size() - cursor_) : 0;
}

const std::vector<TraceJobEntry>& TraceReplayAdapter::get_entries() const {
    return trace_entries_;
}

int TraceReplayAdapter::submit(const std::string& owner,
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
        priority, time_limit_ms, max_retries);
}

std::vector<MonitoringEvent> TraceReplayAdapter::poll() {
    engine_.schedule_and_launch_step(active_policy_.backfill_slack_ms);
    return engine_.poll_and_recover_step();
}

bool TraceReplayAdapter::dispatch(int job_id, int target_node_id, DispatchMode /*mode*/) {
    for (const auto& j : engine_.get_all_jobs()) {
        if (j && j->get_id() == job_id && j->get_state() == JobState::IDLE) {
            for (const auto& n : engine_.get_nodes()) {
                if (n && n->get_id() == target_node_id && n->can_fit(*j)) return true;
            }
        }
    }
    return false;
}

bool TraceReplayAdapter::apply_actuation(int /*node_id*/, double power_cap_watts, int /*cpu_quota_pct*/) {
    if (power_cap_watts > 0.0) {
        engine_.set_power_cap_watts(
            std::clamp(power_cap_watts, bounds_.min_power_cap_watts, bounds_.max_power_cap_watts));
    }
    return true;
}

HardwareTopology TraceReplayAdapter::get_topology() const {
    return engine_.get_topology();
}

PolicyConfig TraceReplayAdapter::apply_policy(const PolicyConfig& requested) {
    PolicyConfig clamped = requested;
    if (clamped.backfill_slack_ms >= 0) {
        clamped.backfill_slack_ms = std::clamp(
            clamped.backfill_slack_ms, bounds_.min_backfill_slack_ms, bounds_.max_backfill_slack_ms);
    }
    engine_.set_policy(clamped.policy);
    active_policy_ = clamped;
    return clamped;
}

ClusterMetrics TraceReplayAdapter::get_metrics() const {
    ClusterMetrics m;
    m.pending_jobs = engine_.pending_count();
    m.active_jobs = engine_.active_count();
    m.current_power_watts = engine_.get_total_power_watts();
    m.power_cap_watts = engine_.get_power_cap_watts();
    for (const auto& j : engine_.get_all_jobs()) {
        if (!j) continue;
        m.total_energy_joules += j->get_energy_joules();
        if (j->get_state() == JobState::COMPLETED) ++m.completed_jobs;
        else if (j->get_state() == JobState::FAILED) ++m.failed_jobs;
    }
    return m;
}

std::vector<std::shared_ptr<Node>> TraceReplayAdapter::get_nodes() const {
    return engine_.get_nodes();
}

std::vector<std::shared_ptr<Job>> TraceReplayAdapter::get_all_jobs() const {
    return engine_.get_all_jobs();
}
