#pragma once

#include <array>
#include <cstddef>
#include <string>

/**
 * @brief Hardware contention domains tracked by Aegis 5D telemetry and Effinciomer.
 */
enum class ResourceDomain : std::size_t {
    CPU  = 0,
    DDR  = 1,
    SM   = 2,
    HBM  = 3,
    PCIE = 4
};

inline std::string to_string(ResourceDomain domain) {
    switch (domain) {
        case ResourceDomain::CPU:  return "CPU";
        case ResourceDomain::DDR:  return "DDR";
        case ResourceDomain::SM:   return "SM";
        case ResourceDomain::HBM:  return "HBM";
        case ResourceDomain::PCIE: return "PCIE";
    }
    return "UNKNOWN";
}

/**
 * @brief Normalized 5D hardware resource utilization vector in [0.0, 1.0].
 */
struct ResourceVec {
    float cpu  = 0.0f;
    float ddr  = 0.0f;
    float sm   = 0.0f;
    float hbm  = 0.0f;
    float pcie = 0.0f;

    float& operator[](std::size_t idx) {
        switch (idx) {
            case 0: return cpu;
            case 1: return ddr;
            case 2: return sm;
            case 3: return hbm;
            default: return pcie;
        }
    }

    float operator[](std::size_t idx) const {
        switch (idx) {
            case 0: return cpu;
            case 1: return ddr;
            case 2: return sm;
            case 3: return hbm;
            default: return pcie;
        }
    }

    ResourceVec operator+(const ResourceVec& other) const {
        return ResourceVec{
            cpu + other.cpu,
            ddr + other.ddr,
            sm + other.sm,
            hbm + other.hbm,
            pcie + other.pcie
        };
    }

    float max_component() const {
        float m = cpu;
        if (ddr > m) m = ddr;
        if (sm > m) m = sm;
        if (hbm > m) m = hbm;
        if (pcie > m) m = pcie;
        return m;
    }
};
