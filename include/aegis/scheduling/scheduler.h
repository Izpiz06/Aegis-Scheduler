#pragma once

#include "aegis/model/job.h"
#include "aegis/model/node.h"
#include "aegis/scheduling/job_queue.h"
#include <vector>
#include <memory>

/**
 * @brief Node selection ranking policy (HTCondor Rank / Slurm select policy).
 * 
 * - FIRST_FIT: Selects the first eligible node in registration order.
 * - BEST_FIT: Bin-packing — prefers the eligible node with the fewest remaining
 *             free resources (leaves larger contiguous capacity for big jobs).
 * - LEAST_LOADED: Spread — prefers the eligible node with the most remaining
 *                 free resources (balances workload across the cluster).
 */
enum class SchedulingPolicy {
    FIRST_FIT,
    BEST_FIT,
    LEAST_LOADED,
    ENERGY_EFFICIENT
};

/**
 * @brief Represents a scheduled resource binding between a Job and a Node.
 */
struct Allocation {
    std::shared_ptr<Job> job;
    std::shared_ptr<Node> node;
    uint64_t epoch = 0;
    int allocated_cpus = 0;
    int allocated_gpus = 0;
};

/**
 * @brief Core scheduler responsible for resource matchmaking and job dispatch decisions.
 * 
 * Evaluates pending jobs in priority order against compute nodes using
 * HTCondor-style Requirements (node->can_fit: READY state, partition, features, CPU/Mem/GPU)
 * and Rank (SchedulingPolicy: FIRST_FIT, BEST_FIT, LEAST_LOADED).
 */
class Scheduler {
private:
    std::vector<std::shared_ptr<Node>> nodes_;
    SchedulingPolicy policy_;
    double power_cap_watts_ = 0.0; // 0 = unlimited

    std::shared_ptr<Node> select_node(const Job& job) const;

public:
    explicit Scheduler(SchedulingPolicy policy = SchedulingPolicy::FIRST_FIT);

    // Policy & Power Cap configuration
    SchedulingPolicy get_policy() const;
    void set_policy(SchedulingPolicy policy);
    double get_power_cap_watts() const;
    void set_power_cap_watts(double cap_watts);
    double get_total_power_watts() const;

    // Node Registration
    void add_node(std::shared_ptr<Node> node);
    const std::vector<std::shared_ptr<Node>>& get_nodes() const;

    // Scheduling Cycle
    // When head_of_line_slack_ms >= 0 and the top-priority job cannot fit,
    // EASY backfilling only places subsequent jobs whose time_limit_ms fits within the slack window.
    std::vector<Allocation> schedule_cycle(JobQueue& queue, int64_t head_of_line_slack_ms = -1);
};
