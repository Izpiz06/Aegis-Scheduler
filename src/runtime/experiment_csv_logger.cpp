#include "aegis/runtime/experiment_csv_logger.h"
#include <iomanip>

ExperimentCsvLogger::ExperimentCsvLogger(const std::string& path)
    : out_(path) {
    if (out_.is_open()) {
        out_ << "job_id,policy,queue_wait_s,runtime_s,avg_watts,total_joules,edp,mode_switches\n";
    }
}

bool ExperimentCsvLogger::is_open() const {
    return out_.is_open();
}

void ExperimentCsvLogger::log_row(const ExperimentRow& row) {
    if (!out_.is_open()) return;
    out_ << row.job_id << ','
         << to_string(row.policy) << ','
         << std::fixed << std::setprecision(4)
         << row.queue_wait_s << ','
         << row.runtime_s << ','
         << row.avg_watts << ','
         << row.total_joules << ','
         << row.edp << ','
         << row.mode_switches << '\n';
}

void ExperimentCsvLogger::flush() {
    if (out_.is_open()) {
        out_.flush();
    }
}
