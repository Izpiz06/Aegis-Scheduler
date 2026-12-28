#include "aegis/scheduling/scheduler.h"
#include <algorithm>
#include <limits>

Scheduler::Scheduler(SchedulingPolicy policy)
    : policy_(policy) {}

SchedulingPolicy Scheduler::get_policy() const {
    return policy_;
}

void Scheduler::set_policy(SchedulingPolicy policy) {
    policy_ = policy;
}

double Scheduler::get_power_cap_watts() const {
    return power_cap_watts_;
}

void Scheduler::set_power_cap_watts(double cap_watts) {
    power_cap_watts_ = cap_watts > 0.0 ? cap_watts : 0.0;
}

double Scheduler::get_total_power_watts() const {
    double total = 0.0;
    for (const auto& node : nodes_) {
        if (node) total += node->estimate_power_watts();
    }
    return total;
}

void Scheduler::add_node(std::shared_ptr<Node> node) {
    if (node) {
        nodes_.push_back(std::move(node));
    }
}

const std::vector<std::shared_ptr<Node>>& Scheduler::get_nodes() const {
    return nodes_;
}

std::shared_ptr<Node> Scheduler::select_node(const Job& job) const {
    std::shared_ptr<Node> best_node = nullptr;
    double best_score = (policy_ == SchedulingPolicy::BEST_FIT ||
                         policy_ == SchedulingPolicy::ENERGY_EFFICIENT)
                          ? std::numeric_limits<double>::max()
                          : -std::numeric_limits<double>::max();
    double current_cluster_watts = (power_cap_watts_ > 0.0) ? get_total_power_watts() : 0.0;

    for (const auto& node : nodes_) {
        if (!node || !node->can_fit(job)) {
            continue;
        }

        if (power_cap_watts_ > 0.0) {
            double marginal = node->estimate_marginal_power_watts(job.get_requested_cpus());
            if (current_cluster_watts + marginal > power_cap_watts_) {
                continue;
            }
        }

        if (policy_ == SchedulingPolicy::FIRST_FIT) {
            return node;
        }

        if (policy_ == SchedulingPolicy::ENERGY_EFFICIENT) {
            double score = node->estimate_marginal_power_watts(job.get_requested_cpus());
            if (score < best_score) {
                best_score = score;
                best_node = node;
            }
            continue;
        }

        // Normalized remaining capacity score across CPU, Memory, and GPU
        const Resource& res = node->get_resource();
        double rem_cpus = static_cast<double>(res.get_available_cpus() - job.get_requested_cpus());
        double rem_mem  = static_cast<double>(res.get_available_memory() - job.get_requested_memory()) / 1024.0;
        double rem_gpus = static_cast<double>(res.get_available_gpus() - job.get_requested_gpus()) * 4.0;
        double score = rem_cpus + rem_mem + rem_gpus;

        if (policy_ == SchedulingPolicy::BEST_FIT) {
            if (score < best_score) {
                best_score = score;
                best_node = node;
            }
        } else if (policy_ == SchedulingPolicy::LEAST_LOADED) {
            if (score > best_score) {
                best_score = score;
                best_node = node;
            }
        }
    }

    return best_node;
}

std::vector<Allocation> Scheduler::schedule_cycle(JobQueue& queue, int64_t head_of_line_slack_ms) {
    std::vector<Allocation> allocations;
    std::vector<int> scheduled_job_ids;
    bool head_blocked = false;

    // Iterate through queued jobs in priority order
    for (const auto& job : queue.get_jobs()) {
        if (!job || job->get_state() != JobState::IDLE) {
            continue;
        }

        // EASY Backfill guard: if the head-of-line job is blocked, only backfill
        // smaller jobs whose expected runtime fits within the slack window.
        if (head_blocked && head_of_line_slack_ms >= 0) {
            int64_t expected_ms = job->get_effective_expected_time_ms();
            if (expected_ms <= 0 || expected_ms > head_of_line_slack_ms) {
                continue;
            }
        }

        auto chosen_node = select_node(*job);
        if (chosen_node) {
            const Resource& avail = chosen_node->get_resource();
            int alloc_cpus = std::clamp(
                avail.get_available_cpus(), job->get_requested_cpus(), job->get_max_cpus());
            int alloc_gpus = std::clamp(
                avail.get_available_gpus(), job->get_requested_gpus(), job->get_max_gpus());
            job->record_allocation(alloc_cpus, alloc_gpus);

            if (chosen_node->allocate(*job)) {
                job->mark_running();
                allocations.push_back(Allocation{
                    job, chosen_node, job->get_dispatch_epoch() + 1, alloc_cpus, alloc_gpus});
                scheduled_job_ids.push_back(job->get_id());
                continue;
            }
        }
        if (scheduled_job_ids.empty()) {
            // Highest-priority IDLE job could not be placed
            head_blocked = true;
        }
    }

    // Remove placed jobs from pending queue
    for (int job_id : scheduled_job_ids) {
        queue.remove(job_id);
    }

    return allocations;
}
