#pragma once

#include "aegis/model/resource_vec.h"
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * @brief Placement mode for a dispatch decision.
 */
enum class DispatchMode {
    OPTIMISTIC,  // Shared / co-located / MPS
    PESSIMISTIC  // Exclusive / isolated / MIG
};

inline std::string to_string(DispatchMode mode) {
    return (mode == DispatchMode::OPTIMISTIC) ? "OPTIMISTIC" : "PESSIMISTIC";
}

/**
 * @brief Top-level ablation policy modes for Aegis meta-scheduling.
 */
enum class AegisMetaPolicy {
    EXCLUSIVE,        // Pure pessimistic baseline
    NAIVE_CONCURRENT, // Pure optimistic blind co-location
    OMECS_STATIC,     // Static 5D vector co-location (no temperature feedback)
    EFFINCIOMER       // Effinciomer: temperature-driven hybrid optimism + backoff
};

inline std::string to_string(AegisMetaPolicy p) {
    switch (p) {
        case AegisMetaPolicy::EXCLUSIVE:        return "exclusive";
        case AegisMetaPolicy::NAIVE_CONCURRENT: return "naive_concurrent";
        case AegisMetaPolicy::OMECS_STATIC:     return "omecs_static";
        case AegisMetaPolicy::EFFINCIOMER:      return "effinciomer";
    }
    return "effinciomer";
}

/**
 * @brief Configuration thresholds for the Effinciomer contention temperature loop.
 */
struct EffinciomerConfig {
    float saturation_knee = 0.80f;
    float heat_step = 0.30f;
    float decay = 0.75f;
    float hot_threshold = 0.70f;
    float cool_threshold = 0.45f;
    int backoff_windows = 3;
};

/**
 * @brief Per-node 5D contention temperature and backoff state.
 */
struct NodeContentionState {
    std::array<float, 5> temp{};
    DispatchMode mode = DispatchMode::OPTIMISTIC;
    int consecutive_hot_ticks = 0;
    bool backoff_active = false;
    uint64_t mode_switches = 0;

    float max_temp() const;
};

/**
 * @brief Structured event emitted on mode transitions or graduated backoff.
 */
struct ContentionEvent {
    int node_id = 0;
    DispatchMode new_mode = DispatchMode::OPTIMISTIC;
    bool backoff_triggered = false;
    ResourceDomain hottest_domain = ResourceDomain::CPU;
    float domain_temp = 0.0f;
    std::string message;
};

/**
 * @brief Effinciomer 5D contention temperature engine and backoff controller.
 */
class EffinciomerEngine {
private:
    AegisMetaPolicy policy_;
    EffinciomerConfig cfg_;
    std::unordered_map<int, NodeContentionState> node_states_;
    std::vector<ContentionEvent> event_history_;

public:
    explicit EffinciomerEngine(AegisMetaPolicy policy = AegisMetaPolicy::EFFINCIOMER,
                               EffinciomerConfig cfg = EffinciomerConfig{});

    void set_policy(AegisMetaPolicy policy);
    AegisMetaPolicy get_policy() const;

    /**
     * @brief Updates 5D contention temperatures for a node and evaluates mode transitions.
     */
    std::vector<ContentionEvent> update_node_telemetry(int node_id,
                                                       const ResourceVec& combined_load,
                                                       bool ipc_drop = false);

    /**
     * @brief Chooses OPTIMISTIC vs PESSIMISTIC dispatch mode for a candidate placement.
     */
    DispatchMode decide_dispatch_mode(int node_id,
                                      const ResourceVec& combined_load) const;

    bool is_node_backed_off(int node_id) const;
    NodeContentionState get_node_state(int node_id) const;
    const std::vector<ContentionEvent>& get_event_history() const;
};
