#pragma once

#include "aegis/adapter/trace_replay_adapter.h"
#include "aegis/runtime/experiment_csv_logger.h"
#include "aegis/scheduling/effinciomer_engine.h"
#include <cstdint>
#include <string>
#include <vector>

/**
 * @brief Cluster and analytical power/contention parameters for TraceSimulator.
 */
struct SimConfig {
    int num_nodes = 16;
    int cpus_per_node = 64;
    int gpus_per_node = 4;
    int mem_mb_per_node = 262144;
    double idle_watts = 150.0;
    double peak_dynamic_watts = 250.0;
    double contention_alpha = 3.5;
    int64_t tick_ms = 5000;
};

/**
 * @brief Aggregate cluster-wide metrics produced by a TraceSimulator run.
 */
struct SimSummary {
    AegisMetaPolicy policy = AegisMetaPolicy::EFFINCIOMER;
    size_t completed_jobs = 0;
    double makespan_s = 0.0;
    double total_joules = 0.0;
    double avg_cluster_watts = 0.0;
    double mean_edp = 0.0;
    double mean_queue_wait_s = 0.0;
    uint64_t total_mode_switches = 0;
    uint64_t total_backoffs = 0;
};

/**
 * @brief Fast discrete-event analytical simulator for large-scale trace ablations.
 */
class TraceSimulator {
private:
    SimConfig cfg_;

public:
    explicit TraceSimulator(SimConfig cfg = SimConfig{});

    /**
     * @brief Runs a 1-policy ablation over trace entries and optionally logs per-job CSV.
     */
    SimSummary run(const std::vector<TraceJobEntry>& entries,
                   AegisMetaPolicy policy,
                   const std::string& csv_path = "") const;
};
