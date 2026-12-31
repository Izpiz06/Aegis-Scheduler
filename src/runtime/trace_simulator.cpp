#include "aegis/runtime/trace_simulator.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

namespace {

struct SimNode {
    int id = 0;
    int free_cpus = 0;
    int free_gpus = 0;
    int free_mem_mb = 0;
    bool throttled = false;
    std::vector<size_t> running_indices;
};

struct ActiveSimJob {
    TraceJobEntry entry;
    int node_id = -1;
    double remaining_work_ms = 0.0;
    int64_t start_ms = 0;
    double energy_joules = 0.0;
};

ResourceVec compute_node_load(const SimNode& node,
                              const std::vector<ActiveSimJob>& jobs) {
    ResourceVec sum;
    for (size_t idx : node.running_indices) {
        const ResourceVec& v = jobs[idx].entry.profile_vec;
        sum.cpu += v.cpu;
        sum.ddr += v.ddr;
        sum.sm += v.sm;
        sum.hbm += v.hbm;
        sum.pcie += v.pcie;
    }
    return sum;
}

double contention_slowdown(const ResourceVec& load, float knee, double alpha) {
    double penalty = 0.0;
    for (std::size_t d = 0; d < 5; ++d) {
        float excess = load[d] - knee;
        if (excess > 0.0f) {
            penalty += static_cast<double>(excess) * static_cast<double>(excess);
        }
    }
    return 1.0 + alpha * penalty;
}

bool can_fit_resources(const SimNode& node, const TraceJobEntry& e) {
    return node.free_cpus >= e.cpus &&
           node.free_gpus >= e.gpus &&
           node.free_mem_mb >= e.memory_mb;
}

int pick_node(const std::vector<SimNode>& nodes,
              const std::vector<ActiveSimJob>& jobs,
              const TraceJobEntry& e,
              const EffinciomerEngine& engine,
              AegisMetaPolicy policy) {
    int best_node = -1;
    double best_score = std::numeric_limits<double>::max();

    for (const auto& node : nodes) {
        if (!can_fit_resources(node, e)) continue;
        if (policy == AegisMetaPolicy::EXCLUSIVE && !node.running_indices.empty()) {
            continue;
        }

        ResourceVec cur = compute_node_load(node, jobs);
        ResourceVec comb{
            cur.cpu + e.profile_vec.cpu,
            cur.ddr + e.profile_vec.ddr,
            cur.sm + e.profile_vec.sm,
            cur.hbm + e.profile_vec.hbm,
            cur.pcie + e.profile_vec.pcie
        };

        if (policy == AegisMetaPolicy::OMECS_STATIC && !node.running_indices.empty()) {
            if (comb.max_component() > 1.0f) continue;
        }

        if (policy == AegisMetaPolicy::EFFINCIOMER && !node.running_indices.empty()) {
            if (engine.is_node_backed_off(node.id) ||
                engine.decide_dispatch_mode(node.id, comb) == DispatchMode::PESSIMISTIC) {
                continue;
            }
        }

        // Prefer already-active nodes when co-location is allowed to amortize idle power
        double score = node.running_indices.empty()
                           ? 1000.0 + static_cast<double>(node.id)
                           : static_cast<double>(comb.max_component());
        if (score < best_score) {
            best_score = score;
            best_node = node.id;
        }
    }
    return best_node;
}

} // namespace

TraceSimulator::TraceSimulator(SimConfig cfg) : cfg_(cfg) {}

SimSummary TraceSimulator::run(const std::vector<TraceJobEntry>& entries,
                               AegisMetaPolicy policy,
                               const std::string& csv_path) const {
    SimSummary summary;
    summary.policy = policy;
    if (entries.empty()) return summary;

    std::vector<TraceJobEntry> sorted = entries;
    std::sort(sorted.begin(), sorted.end(), [](const TraceJobEntry& a, const TraceJobEntry& b) {
        return a.submit_ms < b.submit_ms;
    });

    std::vector<SimNode> nodes;
    nodes.reserve(static_cast<size_t>(cfg_.num_nodes));
    for (int i = 0; i < cfg_.num_nodes; ++i) {
        nodes.push_back(SimNode{i + 1, cfg_.cpus_per_node, cfg_.gpus_per_node,
                                cfg_.mem_mb_per_node, false, {}});
    }

    EffinciomerEngine effinciomer(policy);
    std::vector<ActiveSimJob> jobs;
    jobs.reserve(sorted.size());
    for (const auto& e : sorted) {
        TraceJobEntry clamped = e;
        clamped.cpus = std::max(1, std::min(cfg_.cpus_per_node, clamped.cpus));
        clamped.gpus = std::max(0, std::min(cfg_.gpus_per_node, clamped.gpus));
        clamped.memory_mb = std::max(128, std::min(cfg_.mem_mb_per_node, clamped.memory_mb));
        jobs.push_back(ActiveSimJob{clamped, -1,
                                    static_cast<double>(std::max<int64_t>(1, clamped.runtime_ms)),
                                    0, 0.0});
    }

    std::deque<size_t> pending;
    size_t next_arrival = 0;
    size_t completed = 0;
    int64_t now_ms = sorted.front().submit_ms;
    int64_t first_ms = now_ms;

    double sum_edp = 0.0;
    double sum_wait_s = 0.0;

    std::unique_ptr<ExperimentCsvLogger> csv;
    if (!csv_path.empty()) {
        csv = std::make_unique<ExperimentCsvLogger>(csv_path);
    }

    while (completed < jobs.size()) {
        while (next_arrival < jobs.size() && jobs[next_arrival].entry.submit_ms <= now_ms) {
            pending.push_back(next_arrival++);
        }

        // Dispatch pending jobs where policy + resources allow
        std::deque<size_t> deferred;
        while (!pending.empty()) {
            size_t jidx = pending.front();
            pending.pop_front();
            int nid = pick_node(nodes, jobs, jobs[jidx].entry, effinciomer, policy);
            if (nid < 0) {
                deferred.push_back(jidx);
                continue;
            }
            SimNode& node = nodes[static_cast<size_t>(nid - 1)];
            node.free_cpus -= jobs[jidx].entry.cpus;
            node.free_gpus -= jobs[jidx].entry.gpus;
            node.free_mem_mb -= jobs[jidx].entry.memory_mb;
            node.running_indices.push_back(jidx);
            jobs[jidx].node_id = nid;
            jobs[jidx].start_ms = now_ms;
        }
        pending.swap(deferred);

        // Determine time step to next telemetry tick or arrival
        int64_t dt_ms = cfg_.tick_ms;
        if (next_arrival < jobs.size()) {
            int64_t until_arr = jobs[next_arrival].entry.submit_ms - now_ms;
            if (until_arr > 0 && until_arr < dt_ms) dt_ms = until_arr;
        }

        bool any_running = false;
        for (const auto& n : nodes) {
            if (!n.running_indices.empty()) {
                any_running = true;
                break;
            }
        }
        if (!any_running && next_arrival < jobs.size()) {
            now_ms = jobs[next_arrival].entry.submit_ms;
            continue;
        }

        // Advance active nodes: update Effinciomer telemetry, power, and work progress
        for (auto& node : nodes) {
            if (node.running_indices.empty()) {
                effinciomer.update_node_telemetry(node.id, ResourceVec{});
                node.throttled = false;
                continue;
            }

            ResourceVec load = compute_node_load(node, jobs);
            auto evs = effinciomer.update_node_telemetry(node.id, load);
            for (const auto& ev : evs) {
                ++summary.total_mode_switches;
                if (ev.backoff_triggered) {
                    ++summary.total_backoffs;
                    node.throttled = true;
                }
            }
            if (!effinciomer.is_node_backed_off(node.id)) {
                node.throttled = false;
            }

            double util = std::min(1.0, static_cast<double>(load.max_component()));
            double power_cap_scale = node.throttled ? 0.80 : 1.0;
            double node_watts = (cfg_.idle_watts + cfg_.peak_dynamic_watts * util) * power_cap_scale;
            double slowdown = contention_slowdown(load, 0.80f, cfg_.contention_alpha);
            double work_done_ms = (static_cast<double>(dt_ms) / slowdown) * (node.throttled ? 0.85 : 1.0);
            double dt_s = static_cast<double>(dt_ms) / 1000.0;
            double share_joules = (node_watts * dt_s) / static_cast<double>(node.running_indices.size());

            std::vector<size_t> still_running;
            for (size_t jidx : node.running_indices) {
                jobs[jidx].remaining_work_ms -= work_done_ms;
                jobs[jidx].energy_joules += share_joules;
                summary.total_joules += share_joules;

                if (jobs[jidx].remaining_work_ms <= 0.0) {
                    node.free_cpus += jobs[jidx].entry.cpus;
                    node.free_gpus += jobs[jidx].entry.gpus;
                    node.free_mem_mb += jobs[jidx].entry.memory_mb;

                    int64_t end_ms = now_ms + dt_ms;
                    double rt_s = static_cast<double>(end_ms - jobs[jidx].start_ms) / 1000.0;
                    double wait_s = static_cast<double>(jobs[jidx].start_ms - jobs[jidx].entry.submit_ms) / 1000.0;
                    double joules = jobs[jidx].energy_joules;
                    double avg_w = (rt_s > 0.0) ? (joules / rt_s) : 0.0;
                    double edp = joules * rt_s;
                    sum_edp += edp;
                    sum_wait_s += wait_s;
                    ++completed;

                    if (csv) {
                        csv->log_row(ExperimentRow{
                            jobs[jidx].entry.job_id, policy, wait_s, rt_s, avg_w, joules, edp,
                            effinciomer.get_node_state(node.id).mode_switches
                        });
                    }
                } else {
                    still_running.push_back(jidx);
                }
            }
            node.running_indices.swap(still_running);
        }
        now_ms += dt_ms;
    }

    if (csv) csv->flush();
    summary.completed_jobs = completed;
    summary.makespan_s = static_cast<double>(now_ms - first_ms) / 1000.0;
    summary.avg_cluster_watts = (summary.makespan_s > 0.0)
                                    ? (summary.total_joules / summary.makespan_s)
                                    : 0.0;
    summary.mean_edp = (completed > 0) ? (sum_edp / static_cast<double>(completed)) : 0.0;
    summary.mean_queue_wait_s = (completed > 0) ? (sum_wait_s / static_cast<double>(completed)) : 0.0;
    return summary;
}
