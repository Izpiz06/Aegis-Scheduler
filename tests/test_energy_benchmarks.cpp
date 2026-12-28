#include "aegis/adapter/local_cluster_adapter.h"
#include "test_common.h"
#include <chrono>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

namespace {

struct BenchmarkMetrics {
    std::string name;
    double energy_joules = 0.0;
    int64_t makespan_ms = 0;
    double edp = 0.0; // Energy-Delay Product (Joules * seconds)
    double avg_wait_ms = 0.0;
};

BenchmarkMetrics run_mixed_workload(const std::string& label,
                                    SchedulingPolicy policy,
                                    int64_t backfill_slack_ms,
                                    bool bounded_agent_mode) {
    ClusterEngine engine(policy);

    // Heterogeneous nodes: PERFORMANCE (high wattage) listed first, ECO (low wattage) listed second
    auto perf_node = std::make_shared<Node>(1, "perf-01", 4, 8192);
    perf_node->set_power_profile(PowerProfile{80.0, 360.0, PowerTier::PERFORMANCE});

    auto eco_node = std::make_shared<Node>(2, "eco-01", 4, 8192);
    eco_node->set_power_profile(PowerProfile{30.0, 110.0, PowerTier::ECO});

    engine.add_node(perf_node);
    engine.add_node(eco_node);

    LocalClusterAdapter adapter(engine, PolicyBounds{50, 5000, 100.0, 2000.0});
    adapter.apply_policy(PolicyConfig{policy, backfill_slack_ms, 0.0});

    auto t_start = std::chrono::steady_clock::now();

    // Mixed large + tiny workload
    adapter.submit("u1", "/bin/sleep", {"0.08"}, 2, 1024, 0, 100, 2000, 0);
    adapter.submit("u2", "/bin/sleep", {"0.04"}, 1, 512, 0, 50, 200, 0);
    adapter.submit("u3", "/bin/sleep", {"0.04"}, 1, 512, 0, 40, 200, 0);
    adapter.submit("u4", "/bin/true", {}, 1, 256, 0, 30, 100, 0);

    int guard = 0;
    while (engine.has_pending_or_active() && guard++ < 100) {
        if (bounded_agent_mode) {
            auto m = adapter.get_metrics();
            // Bounded agentic tuning: switch to ENERGY_EFFICIENT under light load,
            // clamp out-of-range slack to verify PolicyBounds enforcement
            PolicyConfig req{
                (m.pending_jobs >= 3) ? SchedulingPolicy::ENERGY_EFFICIENT : SchedulingPolicy::BEST_FIT,
                999999, // intentionally above max_backfill_slack_ms to verify clamping
                0.0
            };
            auto clamped = adapter.apply_policy(req);
            AEGIS_CHECK(clamped.backfill_slack_ms == 5000);
        }
        adapter.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    auto t_end = std::chrono::steady_clock::now();
    int64_t makespan = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t_start).count();
    auto final_m = adapter.get_metrics();

    AEGIS_CHECK(final_m.completed_jobs == 4);
    AEGIS_CHECK(final_m.failed_jobs == 0);
    AEGIS_CHECK(final_m.total_energy_joules > 0.0);

    BenchmarkMetrics bm;
    bm.name = label;
    bm.energy_joules = final_m.total_energy_joules;
    bm.makespan_ms = makespan;
    bm.edp = final_m.total_energy_joules * (static_cast<double>(makespan) / 1000.0);
    bm.avg_wait_ms = static_cast<double>(makespan) / 4.0;
    return bm;
}

} // namespace

int main() {
    auto fcfs = run_mixed_workload("FCFS (FIRST_FIT)", SchedulingPolicy::FIRST_FIT, -1, false);
    auto backfill = run_mixed_workload("EASY Backfill (BEST_FIT)", SchedulingPolicy::BEST_FIT, 500, false);
    auto eco = run_mixed_workload(
        "Static Power-Aware (ENERGY_EFFICIENT)", SchedulingPolicy::ENERGY_EFFICIENT, 500, false);
    auto agent = run_mixed_workload("Bounded Agentic Policy", SchedulingPolicy::ENERGY_EFFICIENT, 500, true);

    std::cout << "=== Energy & Mixed-Workload Benchmark ===\n";
    for (const auto& r : {fcfs, backfill, eco, agent}) {
        std::cout << r.name
                  << " | Energy: " << r.energy_joules << " J"
                  << " | Makespan: " << r.makespan_ms << " ms"
                  << " | EDP: " << r.edp << " J*s"
                  << " | AvgWait: " << r.avg_wait_ms << " ms\n";
    }

    // Verify ENERGY_EFFICIENT saves energy compared to FIRST_FIT on perf-first cluster
    AEGIS_CHECK(eco.energy_joules < fcfs.energy_joules);

    // Verify PolicyBounds clamping on power cap
    ClusterEngine eng;
    eng.add_node(std::make_shared<Node>(1, "n1", 4, 4096));
    LocalClusterAdapter adapter(eng, PolicyBounds{50, 5000, 150.0, 1000.0});
    auto res = adapter.apply_policy(PolicyConfig{SchedulingPolicy::ENERGY_EFFICIENT, 10, 50.0});
    AEGIS_CHECK(res.backfill_slack_ms == 50);
    AEGIS_CHECK(res.power_cap_watts == 150.0);

    return 0;
}
