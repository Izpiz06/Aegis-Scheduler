#pragma once

#include "aegis/scheduling/effinciomer_engine.h"
#include <cstdint>
#include <fstream>
#include <string>

/**
 * @brief Per-job ablation telemetry row written to CSV.
 */
struct ExperimentRow {
    int job_id = 0;
    AegisMetaPolicy policy = AegisMetaPolicy::EFFINCIOMER;
    double queue_wait_s = 0.0;
    double runtime_s = 0.0;
    double avg_watts = 0.0;
    double total_joules = 0.0;
    double edp = 0.0;
    uint64_t mode_switches = 0;
};

/**
 * @brief Structured CSV logger producing plot-ready ablation data.
 *
 * Columns: job_id,policy,queue_wait_s,runtime_s,avg_watts,total_joules,edp,mode_switches
 */
class ExperimentCsvLogger {
private:
    std::ofstream out_;

public:
    explicit ExperimentCsvLogger(const std::string& path);

    bool is_open() const;
    void log_row(const ExperimentRow& row);
    void flush();
};
