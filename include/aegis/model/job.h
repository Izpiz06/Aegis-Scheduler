#pragma once

#include "aegis/model/job_state.h"
#include "aegis/model/failure_info.h"
#include <string>
#include <vector>
#include <chrono>
#include <sys/types.h>

/**
 * @brief Represents a compute job and its lifecycle/execution state.
 *
 * Models workload specification, moldable resource bounds ([min, max]),
 * dual time limits (expected runtime vs hard kill limit), placement
 * constraints, and runtime/recovery accounting.
 */
class Job
{
private:
    int id_;
    std::string owner_;

    std::string executable_;
    std::vector<std::string> arguments_;

    int requested_cpus_;
    int max_cpus_;
    int allocated_cpus_;

    int requested_memory_;

    int requested_gpus_;
    int max_gpus_;
    int allocated_gpus_;

    int priority_;

    // Placement constraints (HTCondor Requirements / Slurm constraints)
    std::string required_partition_;
    std::vector<std::string> required_features_;

    JobState state_;

    // Execution & accounting metadata
    pid_t pid_;
    int assigned_node_id_;
    uint64_t dispatch_epoch_;
    std::chrono::system_clock::time_point start_time_;
    std::chrono::system_clock::time_point end_time_;
    int exit_code_;

    // Dual time limits (0 = unspecified / unlimited)
    int64_t time_limit_ms_;    // Hard wall-clock kill limit
    int64_t expected_time_ms_; // Soft expected runtime for backfilling
    double energy_joules_;     // Modeled energy consumed in Joules

    // Retry & recovery metadata
    int retry_count_;
    int max_retries_;

    // Failure diagnostic metadata
    FailureInfo failure_info_;

public:
    Job(int id,
        std::string owner,
        std::string executable,
        std::vector<std::string> arguments,
        int requested_cpus,
        int requested_memory,
        int priority,
        int64_t time_limit_ms = 0,
        int max_retries = 0,
        int requested_gpus = 0,
        std::string required_partition = "",
        std::vector<std::string> required_features = {});

    // Getters
    int get_id() const;
    const std::string& get_owner() const;
    const std::string& get_executable() const;
    const std::vector<std::string>& get_arguments() const;

    int get_requested_cpus() const;
    int get_max_cpus() const;
    int get_allocated_cpus() const;
    void set_moldable_cpus(int min_cpus, int max_cpus);

    int get_requested_memory() const;

    int get_requested_gpus() const;
    int get_max_gpus() const;
    int get_allocated_gpus() const;
    void set_moldable_gpus(int min_gpus, int max_gpus);

    bool is_moldable() const;
    void record_allocation(int cpus, int gpus);

    int get_priority() const;
    void boost_priority(int delta);

    int64_t get_time_limit_ms() const;
    void set_time_limit_ms(int64_t time_limit_ms);
    int64_t get_expected_time_ms() const;
    void set_expected_time_ms(int64_t expected_time_ms);
    int64_t get_effective_expected_time_ms() const;

    // Placement constraint getters/setters
    const std::string& get_required_partition() const;
    void set_required_partition(std::string partition);
    const std::vector<std::string>& get_required_features() const;
    void add_required_feature(std::string feature);

    JobState get_state() const;

    // Execution metadata getters
    pid_t get_pid() const;
    int get_assigned_node_id() const;
    uint64_t get_dispatch_epoch() const;
    bool is_active_epoch(uint64_t epoch) const;
    int get_exit_code() const;
    int64_t get_elapsed_time_ms() const;
    double get_energy_joules() const;
    void record_energy_joules(double joules);

    // Retry & failure diagnostic getters
    int get_retry_count() const;
    int get_max_retries() const;
    bool can_retry() const;
    const FailureInfo& get_failure_info() const;

    // Execution accounting hooks
    void record_launch(pid_t pid, int node_id);
    void record_completion(int exit_code);
    void record_failure(const FailureInfo& failure);
    void record_hold(const FailureInfo& failure);

    // Recovery hook: resets runtime metadata, increments retry_count, HELD -> IDLE
    bool prepare_retry();

    // Lifecycle state transitions
    bool transition_to(JobState new_state);

    // Semantic transition helpers
    bool mark_running();
    bool mark_completed();
    bool mark_failed();
    bool hold();
    bool release();
    bool cancel();
};
