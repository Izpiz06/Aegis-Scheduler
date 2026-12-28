#pragma once

#include "aegis/model/node_state.h"
#include "aegis/model/resource.h"
#include "aegis/model/job.h"
#include <string>
#include <vector>
#include <unordered_set>

/**
 * @brief Power efficiency classification for heterogeneous compute nodes.
 */
enum class PowerTier {
    PERFORMANCE,
    BALANCED,
    ECO
};

inline std::string to_string(PowerTier tier) {
    switch (tier) {
        case PowerTier::PERFORMANCE: return "PERFORMANCE";
        case PowerTier::BALANCED:    return "BALANCED";
        case PowerTier::ECO:         return "ECO";
    }
    return "UNKNOWN";
}

/**
 * @brief Node power consumption profile in Watts.
 */
struct PowerProfile {
    double idle_watts = 45.0;
    double peak_watts = 220.0;
    PowerTier tier = PowerTier::BALANCED;
};

/**
 * @brief Represents a compute node capable of executing workloads.
 * 
 * Owns resource capacity (CPU, Memory, GPU), operational state,
 * partition membership, and hardware feature tags.
 * 
 * Invariant: The Node does NOT make scheduling or job selection decisions.
 * It strictly acts as a resource container and execution target.
 */
class Node {
private:
    int id_;
    std::string name_;
    NodeState state_;
    Resource resource_;
    std::string partition_;
    std::unordered_set<std::string> features_;
    PowerProfile power_profile_;

public:
    Node(int id,
         std::string name,
         int total_cpus,
         int total_memory,
         int total_gpus = 0,
         std::string partition = "default",
         std::vector<std::string> features = {});

    // Identity & State Getters/Setters
    int get_id() const;
    const std::string& get_name() const;
    NodeState get_state() const;
    void set_state(NodeState new_state);

    // Partition & Feature Attributes
    const std::string& get_partition() const;
    void set_partition(std::string partition);
    void add_feature(const std::string& feature);
    bool has_feature(const std::string& feature) const;
    bool has_all_features(const std::vector<std::string>& required) const;
    const std::unordered_set<std::string>& get_features() const;

    // Resource Accessors
    const Resource& get_resource() const;
    Resource& get_resource();

    // Power Profile & Estimation
    const PowerProfile& get_power_profile() const;
    void set_power_profile(const PowerProfile& profile);
    double estimate_power_watts(int extra_cpus = 0) const;
    double estimate_marginal_power_watts(int cpus) const;

    // Capacity & Allocation Checks
    bool can_fit(const Job& job) const;
    bool can_fit(int cpus, int memory, int gpus = 0) const;

    bool allocate(const Job& job);
    bool allocate(int cpus, int memory, int gpus = 0);

    bool release(const Job& job);
    bool release(int cpus, int memory, int gpus = 0);

    std::string to_string_summary() const;
};
