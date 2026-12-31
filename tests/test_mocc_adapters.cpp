#include "aegis/adapter/slurm_adapter.h"
#include "aegis/adapter/trace_replay_adapter.h"
#include "aegis/runtime/experiment_csv_logger.h"
#include "aegis/runtime/telemetry_collector.h"
#include "aegis/scheduling/mocc_engine.h"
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

    // 2. MoccEngine temperature loop + 3-tick backoff + cooling recovery
    {
        MoccEngine mocc(AegisMetaPolicy::MOCC_AEGIS);
        ResourceVec hot_hbm{0.3f, 0.2f, 0.4f, 0.90f, 0.1f};
        ResourceVec cool{0.1f, 0.1f, 0.1f, 0.10f, 0.0f};

        AEGIS_CHECK(mocc.decide_dispatch_mode(1, cool) == DispatchMode::OPTIMISTIC);

        // Warm up past H=0.70 and hold 3 consecutive hot ticks -> PESSIMISTIC + backoff
        for (int i = 0; i < 4; ++i) {
            mocc.update_node_telemetry(1, hot_hbm);
        }
        auto evs = mocc.update_node_telemetry(1, hot_hbm);
        AEGIS_CHECK(mocc.get_node_state(1).mode == DispatchMode::PESSIMISTIC);
        AEGIS_CHECK(mocc.is_node_backed_off(1));
        AEGIS_CHECK(mocc.get_node_state(1).mode_switches == 1);
        AEGIS_CHECK(!evs.empty());

        // Cool down until exponential decay clears backoff and restores OPTIMISTIC
        for (int i = 0; i < 6; ++i) {
            mocc.update_node_telemetry(1, cool);
        }
        AEGIS_CHECK(!mocc.is_node_backed_off(1));
        AEGIS_CHECK(mocc.get_node_state(1).mode == DispatchMode::OPTIMISTIC);
        AEGIS_CHECK(mocc.get_node_state(1).mode_switches == 2);

        // Verify all 4 ablation policy modes
        mocc.set_policy(AegisMetaPolicy::EXCLUSIVE);
        AEGIS_CHECK(mocc.decide_dispatch_mode(1, cool) == DispatchMode::PESSIMISTIC);
        mocc.set_policy(AegisMetaPolicy::NAIVE_CONCURRENT);
        AEGIS_CHECK(mocc.decide_dispatch_mode(1, hot_hbm) == DispatchMode::OPTIMISTIC);
        mocc.set_policy(AegisMetaPolicy::OMECS_STATIC);
        AEGIS_CHECK(mocc.decide_dispatch_mode(1, hot_hbm) == DispatchMode::PESSIMISTIC);
        AEGIS_CHECK(mocc.decide_dispatch_mode(1, cool) == DispatchMode::OPTIMISTIC);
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
            logger.log_row(ExperimentRow{1, AegisMetaPolicy::MOCC_AEGIS, 0.1, 1.2, 180.0, 216.0, 259.2, 2});
            logger.flush();
        }
        std::ifstream in(out_csv);
        std::string header, row;
        std::getline(in, header);
        std::getline(in, row);
        AEGIS_CHECK(header == "job_id,policy,queue_wait_s,runtime_s,avg_watts,total_joules,edp,mode_switches");
        AEGIS_CHECK(row.find("1,mocc_aegis,") == 0);
        std::remove(out_csv.c_str());
    }

    return 0;
}
