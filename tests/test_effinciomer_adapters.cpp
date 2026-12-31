#include "aegis/adapter/slurm_adapter.h"
#include "aegis/adapter/trace_replay_adapter.h"
#include "aegis/runtime/experiment_csv_logger.h"
#include "aegis/runtime/telemetry_collector.h"
#include "aegis/runtime/trace_simulator.h"
#include "aegis/scheduling/effinciomer_engine.h"
#include "test_common.h"
#include <cstdio>
#include <fstream>
#include <string>

int main() {
    // 1. 5D ResourceVec + TelemetryCollector (read-only safe)
    {
        ResourceVec a{0.5f, 0.2f, 0.4f, 0.1f, 0.0f};
        ResourceVec b{0.4f, 0.3f, 0.5f, 0.2f, 0.1f};
        ResourceVec sum = a + b;
        AEGIS_CHECK(sum.sm > 0.85f);
        AEGIS_CHECK(sum.max_component() > 0.85f);

        TelemetryCollector collector;
        TelemetrySample s1 = collector.sample();
        TelemetrySample s2 = collector.sample();
        AEGIS_CHECK(s2.load.cpu >= 0.0f && s2.load.cpu <= 1.0f);
        AEGIS_CHECK(s2.load.ddr >= 0.0f && s2.load.ddr <= 1.0f);
        (void)s1;
    }

    // 2. Effinciomer temperature loop + 3-tick backoff + cooling recovery
    {
        EffinciomerEngine engine(AegisMetaPolicy::EFFINCIOMER);
        ResourceVec hot_hbm{0.3f, 0.2f, 0.4f, 0.90f, 0.1f};
        ResourceVec cool{0.1f, 0.1f, 0.1f, 0.10f, 0.0f};

        AEGIS_CHECK(engine.decide_dispatch_mode(1, cool) == DispatchMode::OPTIMISTIC);

        // Warm up past H=0.70 and hold 3 consecutive hot ticks -> PESSIMISTIC + backoff
        for (int i = 0; i < 4; ++i) {
            engine.update_node_telemetry(1, hot_hbm);
        }
        auto evs = engine.update_node_telemetry(1, hot_hbm);
        AEGIS_CHECK(engine.get_node_state(1).mode == DispatchMode::PESSIMISTIC);
        AEGIS_CHECK(engine.is_node_backed_off(1));
        AEGIS_CHECK(engine.get_node_state(1).mode_switches == 1);
        AEGIS_CHECK(!evs.empty());

        // Cool down until exponential decay clears backoff and restores OPTIMISTIC
        for (int i = 0; i < 6; ++i) {
            engine.update_node_telemetry(1, cool);
        }
        AEGIS_CHECK(!engine.is_node_backed_off(1));
        AEGIS_CHECK(engine.get_node_state(1).mode == DispatchMode::OPTIMISTIC);
        AEGIS_CHECK(engine.get_node_state(1).mode_switches == 2);

        // Verify all 4 ablation policy modes
        engine.set_policy(AegisMetaPolicy::EXCLUSIVE);
        AEGIS_CHECK(engine.decide_dispatch_mode(1, cool) == DispatchMode::PESSIMISTIC);
        engine.set_policy(AegisMetaPolicy::NAIVE_CONCURRENT);
        AEGIS_CHECK(engine.decide_dispatch_mode(1, hot_hbm) == DispatchMode::OPTIMISTIC);
        engine.set_policy(AegisMetaPolicy::OMECS_STATIC);
        AEGIS_CHECK(engine.decide_dispatch_mode(1, hot_hbm) == DispatchMode::PESSIMISTIC);
        AEGIS_CHECK(engine.decide_dispatch_mode(1, cool) == DispatchMode::OPTIMISTIC);
    }

    // 3. TraceReplayAdapter CSV + SWF ingestion
    {
        const std::string csv_path = "/tmp/aegis_test_trace.csv";
        {
            std::ofstream out(csv_path);
            out << "job_id,submit_ms,runtime_ms,cpus,gpus,mem_mb,cpu,ddr,sm,hbm,pcie\n";
            out << "101,0,20,2,1,1024,0.5,0.2,0.7,0.85,0.1\n";
        }
        ClusterEngine engine;
        engine.add_node(std::make_shared<Node>(1, "n1", 4, 4096, 1));
        TraceReplayAdapter trace(engine);
        AEGIS_CHECK(trace.load_csv(csv_path));
        AEGIS_CHECK(trace.remaining_trace_count() == 1);
        AEGIS_CHECK(trace.get_entries()[0].profile_vec.hbm > 0.8f);
        AEGIS_CHECK(trace.replay_next_batch(1) == 1);
        AEGIS_CHECK(engine.pending_count() == 1);
        std::remove(csv_path.c_str());
    }

    // 4. SlurmAdapter dry-run command generation + ExperimentCsvLogger
    {
        SlurmAdapter slurm(true, "dgx_a100");
        int job_id = slurm.submit("izaaan", "/bin/sleep", {"10"}, 4, 8192, 1, 10, 120000);
        AEGIS_CHECK(job_id == 1);
        AEGIS_CHECK(slurm.dispatch(1, 2, DispatchMode::PESSIMISTIC));
        AEGIS_CHECK(slurm.apply_actuation(0, 250.0, 100));
        AEGIS_CHECK(slurm.get_command_log().size() == 3);
        AEGIS_CHECK(slurm.get_command_log()[0].find("sbatch") != std::string::npos);
        AEGIS_CHECK(slurm.get_command_log()[1].find("Exclusive=yes") != std::string::npos);
        AEGIS_CHECK(slurm.get_command_log()[2].find("nvidia-smi -i 0 -pl 250") != std::string::npos);

        const std::string out_csv = "/tmp/aegis_test_exp.csv";
        {
            ExperimentCsvLogger logger(out_csv);
            AEGIS_CHECK(logger.is_open());
            logger.log_row(ExperimentRow{1, AegisMetaPolicy::EFFINCIOMER, 0.1, 1.2, 180.0, 216.0, 259.2, 2});
            logger.flush();
        }
        std::ifstream in(out_csv);
        std::string header, row;
        std::getline(in, header);
        std::getline(in, row);
        AEGIS_CHECK(header == "job_id,policy,queue_wait_s,runtime_s,avg_watts,total_joules,edp,mode_switches");
        AEGIS_CHECK(row.find("1,effinciomer,") == 0);
        std::remove(out_csv.c_str());
    }

    // 5. TraceSimulator analytical 4-policy ablation check (mixed cold + hot HBM jobs)
    {
        std::vector<TraceJobEntry> batch;
        for (int i = 1; i <= 8; ++i) {
            TraceJobEntry e;
            e.job_id = i;
            e.submit_ms = (i <= 4) ? 0 : 15000;
            e.runtime_ms = 25000;
            e.cpus = 16;
            e.gpus = 1;
            e.memory_mb = 32768;
            // First 4 jobs are cold (0.35 <= knee/2); last 4 jobs are hot HBM (0.75)
            e.profile_vec = (i <= 4)
                                ? ResourceVec{0.35f, 0.30f, 0.35f, 0.35f, 0.20f}
                                : ResourceVec{0.40f, 0.40f, 0.60f, 0.75f, 0.35f};
            batch.push_back(e);
        }
        SimConfig sc;
        sc.num_nodes = 4;
        TraceSimulator sim(sc);
        SimSummary ex = sim.run(batch, AegisMetaPolicy::EXCLUSIVE);
        SimSummary nc = sim.run(batch, AegisMetaPolicy::NAIVE_CONCURRENT);
        SimSummary ma = sim.run(batch, AegisMetaPolicy::EFFINCIOMER);
        AEGIS_CHECK(ex.completed_jobs == 8);
        AEGIS_CHECK(nc.completed_jobs == 8);
        AEGIS_CHECK(ma.completed_jobs == 8);
        AEGIS_CHECK(ma.total_joules < ex.total_joules);
        AEGIS_CHECK(ma.mean_edp < nc.mean_edp);
    }

    return 0;
}
