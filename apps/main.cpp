#include <hpx/hpx_main.hpp>
#include <hpx/future.hpp>
#include <hpx/thread.hpp>
#include <hpx/runtime_local/runtime_local.hpp>

#include "aegis/runtime/cluster_engine.h"
#include "aegis/runtime/experiment_csv_logger.h"
#include "aegis/runtime/telemetry_collector.h"
#include "aegis/runtime/trace_simulator.h"
#include "aegis/scheduling/effinciomer_engine.h"
#include "aegis/adapter/local_cluster_adapter.h"
#include "aegis/adapter/slurm_adapter.h"
#include "aegis/adapter/trace_replay_adapter.h"
#include "aegis/ui/aegis_cli.h"
#include "aegis/ui/aegis_tui.h"

#include <chrono>
#include <iostream>
#include <string>
#include <unordered_map>

namespace {

AegisMetaPolicy parse_meta_policy(const std::string& val) {
    if (val == "exclusive")        return AegisMetaPolicy::EXCLUSIVE;
    if (val == "naive_concurrent") return AegisMetaPolicy::NAIVE_CONCURRENT;
    if (val == "omecs_static")     return AegisMetaPolicy::OMECS_STATIC;
    return AegisMetaPolicy::EFFINCIOMER;
}

SchedulingPolicy to_scheduling_policy(AegisMetaPolicy p) {
    switch (p) {
        case AegisMetaPolicy::EXCLUSIVE:        return SchedulingPolicy::LEAST_LOADED;
        case AegisMetaPolicy::NAIVE_CONCURRENT: return SchedulingPolicy::FIRST_FIT;
        case AegisMetaPolicy::OMECS_STATIC:     return SchedulingPolicy::BEST_FIT;
        case AegisMetaPolicy::EFFINCIOMER:      return SchedulingPolicy::ENERGY_EFFICIENT;
    }
    return SchedulingPolicy::ENERGY_EFFICIENT;
}

int run_ablation_loop(ClusterEngine& engine,
                      AegisMetaPolicy meta_policy,
                      const std::string& trace_path,
                      const std::string& csv_path,
                      std::size_t hpx_threads) {
    std::cout << "=========================================================\n";
    std::cout << "  Aegis Scheduler (HPX + Effinciomer) | Policy: "
              << to_string(meta_policy) << "\n";
    std::cout << "=========================================================\n";
    std::cout << "HPX Worker OS Threads: " << hpx_threads << "\n\n";

    EffinciomerEngine effinciomer(meta_policy);
    TelemetryCollector collector;
    LocalClusterAdapter adapter(engine);
    TraceReplayAdapter trace_adapter(engine);
    ExperimentCsvLogger csv(csv_path.empty() ? "aegis_ablation.csv" : csv_path);

    if (!trace_path.empty()) {
        bool loaded = (trace_path.size() >= 4 &&
                       trace_path.substr(trace_path.size() - 4) == ".swf")
                          ? trace_adapter.load_swf(trace_path)
                          : trace_adapter.load_csv(trace_path);
        if (!loaded) {
            std::cerr << "Failed to load trace file: " << trace_path << "\n";
            return 1;
        }
        trace_adapter.replay_next_batch(trace_adapter.remaining_trace_count());
    } else {
        engine.submit_job("alice", "/bin/echo", {"GPU training task finished cleanly"},
                          2, 2048, 1, 50, 0, 0, "gpu", {"a100"});
        engine.submit_job("bob", "/bin/false", {}, 1, 1024, 0, 40, 0, 0);
        engine.submit_job("carol", "/usr/bin/non_existent_binary_xyz", {}, 1, 1024, 0, 30, 0, 2);
        engine.submit_job("dave", "/bin/sleep", {"1"}, 1, 1024, 0, 20, 450, 2);
    }

    int iteration = 1;
    std::unordered_map<int, uint64_t> job_switches;
    while (engine.has_pending_or_active()) {
        std::cout << ">>> Iteration " << iteration++ << " <<<\n";
        TelemetrySample sample = hpx::async([&collector]() {
            return collector.sample();
        }).get();

        for (const auto& node : engine.get_nodes()) {
            auto cevs = effinciomer.update_node_telemetry(node->get_id(), sample.load);
            for (const auto& ce : cevs) {
                std::cout << "  [Effinciomer Node " << ce.node_id << "] "
                          << ce.message << "\n";
                if (ce.backoff_triggered) {
                    adapter.apply_actuation(ce.node_id, 200.0f, 0.5f);
                }
            }
        }

        auto launched = hpx::async([&engine]() {
            return engine.schedule_and_launch_step(-1);
        }).get();

        for (const auto& alloc : launched) {
            DispatchMode dm = effinciomer.decide_dispatch_mode(alloc.node->get_id(),
                                                                 sample.load);
            adapter.dispatch(alloc.job->get_id(), alloc.node->get_id(), dm);
            std::cout << "  -> Launched [Job " << alloc.job->get_id() << "] on ["
                      << alloc.node->get_name() << "] Mode: " << to_string(dm)
                      << " (PID " << alloc.job->get_pid() << ")\n";
        }

        hpx::this_thread::sleep_for(std::chrono::milliseconds(250));
        auto events = hpx::async([&engine]() {
            return engine.poll_and_recover_step();
        }).get();

        for (const auto& ev : events) {
            std::cout << "  " << ev.to_string_summary() << "\n";
            job_switches[ev.job_id] = effinciomer.get_node_state(ev.node_id).mode_switches;
        }
    }

    for (const auto& job : engine.get_all_jobs()) {
        double rt_s = static_cast<double>(job->get_elapsed_time_ms()) / 1000.0;
        double joules = job->get_energy_joules();
        double avg_w = (rt_s > 0.0) ? (joules / rt_s) : 0.0;
        csv.log_row(ExperimentRow{
            job->get_id(), meta_policy, 0.0, rt_s, avg_w, joules,
            joules * rt_s, job_switches[job->get_id()]
        });
    }
    csv.flush();
    return 0;
}

int run_sim_ablation(AegisMetaPolicy meta_policy,
                     const std::string& trace_path,
                     const std::string& csv_path,
                     int num_nodes) {
    if (trace_path.empty()) {
        std::cerr << "Error: --sim requires --trace=<file.csv|file.swf>\n";
        return 1;
    }
    ClusterEngine dummy;
    TraceReplayAdapter loader(dummy);
    bool ok = (trace_path.size() >= 4 && trace_path.substr(trace_path.size() - 4) == ".swf")
                  ? loader.load_swf(trace_path)
                  : loader.load_csv(trace_path);
    if (!ok) {
        std::cerr << "Failed to load trace: " << trace_path << "\n";
        return 1;
    }
    SimConfig cfg;
    if (num_nodes > 0) cfg.num_nodes = num_nodes;
    TraceSimulator sim(cfg);
    SimSummary s = sim.run(loader.get_entries(), meta_policy, csv_path);
    std::cout << "policy=" << to_string(s.policy)
              << " jobs=" << s.completed_jobs
              << " makespan_s=" << s.makespan_s
              << " total_joules=" << s.total_joules
              << " avg_watts=" << s.avg_cluster_watts
              << " mean_edp=" << s.mean_edp
              << " mean_wait_s=" << s.mean_queue_wait_s
              << " mode_switches=" << s.total_mode_switches
              << " backoffs=" << s.total_backoffs << "\n";
    return 0;
}

int run_slurm_loop(AegisMetaPolicy meta_policy,
                   bool dry_run,
                   const std::string& partition,
                   const std::string& csv_path,
                   std::size_t hpx_threads) {
    std::cout << "=========================================================\n";
    std::cout << "  Aegis Meta-Scheduler (SlurmAdapter"
              << (dry_run ? " DRY-RUN" : "") << ") | Policy: "
              << to_string(meta_policy) << "\n";
    std::cout << "=========================================================\n";
    std::cout << "HPX Worker OS Threads: " << hpx_threads
              << " | Partition: " << partition << "\n\n";

    SlurmAdapter slurm(dry_run, partition);
    EffinciomerEngine effinciomer(meta_policy);
    TelemetryCollector collector;
    ExperimentCsvLogger csv(csv_path.empty() ? "aegis_slurm.csv" : csv_path);

    TelemetrySample sample = hpx::async([&collector]() {
        return collector.sample();
    }).get();

    auto cevs = effinciomer.update_node_telemetry(1, sample.load);
    for (const auto& ce : cevs) {
        std::cout << "  [Effinciomer Node " << ce.node_id << "] " << ce.message << "\n";
        if (ce.backoff_triggered) {
            slurm.apply_actuation(ce.node_id, 200.0, 50);
        }
    }

    DispatchMode dm = effinciomer.decide_dispatch_mode(1, sample.load);
    int job_id = slurm.submit("aegis", "/bin/sleep", {"1"}, 2, 2048, 1, 10, 60000);
    slurm.dispatch(job_id, 1, dm);
    slurm.poll();

    for (const auto& cmd : slurm.get_command_log()) {
        std::cout << "  [SlurmCmd] " << cmd << "\n";
    }
    csv.log_row(ExperimentRow{
        job_id, meta_policy, 0.0, 0.0,
        sample.host_power_watts + sample.gpu_power_watts, 0.0, 0.0,
        effinciomer.get_node_state(1).mode_switches
    });
    csv.flush();
    return 0;
}

} // namespace

int main(int argc, char* argv[]) {
    std::size_t hpx_threads = hpx::get_num_worker_threads();
    AegisMetaPolicy meta_policy = AegisMetaPolicy::EFFINCIOMER;
    std::string mode = "--cli";
    int sim_nodes = 16;
    std::string adapter_type = "local";
    std::string partition = "gpu";
    bool slurm_dry_run = false;
    std::string trace_path;
    std::string csv_path;
    std::vector<std::string> exec_args;
    bool in_exec = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (in_exec) {
            exec_args.push_back(arg);
        } else if (arg.rfind("--policy=", 0) == 0) {
            meta_policy = parse_meta_policy(arg.substr(9));
        } else if (arg == "--sim" || arg == "sim") {
            mode = "--sim";
        } else if (arg.rfind("--sim-nodes=", 0) == 0) {
            sim_nodes = std::stoi(arg.substr(12));
        } else if (arg.rfind("--adapter=", 0) == 0) {
            adapter_type = arg.substr(10);
        } else if (arg.rfind("--partition=", 0) == 0) {
            partition = arg.substr(12);
        } else if (arg == "--slurm-dry-run") {
            slurm_dry_run = true;
        } else if (arg.rfind("--trace=", 0) == 0) {
            trace_path = arg.substr(8);
            if (mode == "--cli") mode = "--demo";
        } else if (arg.rfind("--csv=", 0) == 0) {
            csv_path = arg.substr(6);
        } else if (arg == "--exec" || arg == "exec") {
            mode = "--exec";
            in_exec = true;
        } else {
            mode = arg;
        }
    }

    if (mode == "--demo" || mode == "demo") {
        if (adapter_type == "slurm") {
            return run_slurm_loop(meta_policy, slurm_dry_run, partition,
                                  csv_path, hpx_threads);
        }
    }

    ClusterEngine engine(to_scheduling_policy(meta_policy));
    engine.init_default_cluster(true);

    if (mode == "--topo" || mode == "topo") {
        std::cout << engine.get_topology().to_string_tree();
        return 0;
    }
    if (mode == "--nodes" || mode == "nodes") {
        for (const auto& node : engine.get_nodes()) {
            std::cout << node->to_string_summary() << "\n";
        }
        return 0;
    }
    if (mode == "--exec") {
        return AegisCLI::run_oneshot_exec(engine, exec_args);
    }
    if (mode == "--sim") {
        return run_sim_ablation(meta_policy, trace_path, csv_path, sim_nodes);
    }
    if (mode == "--demo" || mode == "demo") {
        return run_ablation_loop(engine, meta_policy, trace_path, csv_path, hpx_threads);
    }
    if (mode == "--tui" || mode == "tui") {
        AegisTUI::run(engine, hpx_threads);
        return 0;
    }
    if (mode == "--cli" || mode == "cli") {
        AegisCLI::run(engine, hpx_threads);
        return 0;
    }

    std::cout << "Usage: Aegis_Scheduler [cli | tui | demo | sim | topo | nodes | exec] "
              << "[--policy=exclusive|naive_concurrent|omecs_static|effinciomer] "
              << "[--adapter=local|slurm] [--slurm-dry-run] [--partition=<name>] "
              << "[--sim-nodes=<N>] [--trace=<file>] [--csv=<out.csv>]\n";
    return 1;
}
