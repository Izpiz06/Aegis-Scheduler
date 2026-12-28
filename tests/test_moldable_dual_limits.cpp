#include "aegis/runtime/executor.h"
#include "aegis/runtime/job_monitor.h"
#include "aegis/scheduling/scheduler.h"
#include "aegis/scheduling/workload_profiler.h"
#include "test_common.h"
#include <chrono>
#include <memory>
#include <thread>

int main() {
    // 1. Moldable job expands from min_cpus=2 up to available=4 (capped below max_cpus=8)
    {
        auto node = std::make_shared<Node>(1, "mold-node", 4, 8192, 2);
        Scheduler sched(SchedulingPolicy::FIRST_FIT);
        sched.add_node(node);

        JobQueue q;
        auto mold_job = std::make_shared<Job>(
            1, "alice", "/bin/sh",
            std::vector<std::string>{
                "-c", "test \"$AEGIS_ALLOCATED_CPUS\" = \"4\" && test \"$OMP_NUM_THREADS\" = \"4\""},
            2, 1024, 10);
        mold_job->set_moldable_cpus(2, 8);
        mold_job->set_moldable_gpus(0, 2);
        AEGIS_CHECK(mold_job->is_moldable());
        q.submit(mold_job);

        auto allocs = sched.schedule_cycle(q);
        AEGIS_CHECK(allocs.size() == 1);
        AEGIS_CHECK(allocs[0].allocated_cpus == 4);
        AEGIS_CHECK(allocs[0].allocated_gpus == 2);
        AEGIS_CHECK(mold_job->get_allocated_cpus() == 4);
        AEGIS_CHECK(node->get_resource().get_available_cpus() == 0);
        AEGIS_CHECK(node->get_resource().get_available_gpus() == 0);

        Executor exec;
        JobMonitor monitor;
        auto lr = exec.launch(allocs[0]);
        AEGIS_CHECK(lr.success);
        monitor.track(allocs[0]);

        int guard = 0;
        while (monitor.has_active_jobs() && guard++ < 50) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            monitor.poll();
        }
        AEGIS_CHECK(mold_job->get_state() == JobState::COMPLETED);
        AEGIS_CHECK(mold_job->get_exit_code() == 0);
        // Reclaims full molded allocation (4 CPUs, 2 GPUs)
        AEGIS_CHECK(node->get_resource().get_available_cpus() == 4);
        AEGIS_CHECK(node->get_resource().get_available_gpus() == 2);
    }

    // 2. Dual time limits: expected_time_ms drives backfill, hard time_limit_ms drives TIMEOUT kill
    {
        auto node = std::make_shared<Node>(1, "dual-node", 4, 4096);
        node->allocate(2, 2048); // 2 CPUs free

        Scheduler sched(SchedulingPolicy::FIRST_FIT);
        sched.add_node(node);

        JobQueue q;
        auto head_blocked = std::make_shared<Job>(
            10, "alice", "/bin/true", std::vector<std::string>{}, 4, 1024, 100, 5000);
        auto dual_job = std::make_shared<Job>(
            11, "bob", "/bin/true", std::vector<std::string>{}, 1, 512, 50, 2500);
        dual_job->set_expected_time_ms(300); // Soft expected=300ms <= slack 500ms, even though hard=2500ms

        q.submit(head_blocked);
        q.submit(dual_job);

        auto allocs = sched.schedule_cycle(q, 500 /* slack */);
        AEGIS_CHECK(allocs.size() == 1);
        AEGIS_CHECK(allocs[0].job->get_id() == 11);
    }

    // 3. WorkloadProfiler sets both expected_time_ms (EMA) and hard time_limit_ms (tail-safe bound)
    {
        WorkloadProfiler prof(0.5);
        WorkloadStats st;
        st.total_runs = 2;
        st.completions = 2;
        st.ema_runtime_ms = 400.0;
        st.max_runtime_ms = 500;
        prof.import_stats("/bin/work", st);

        Job next_job(20, "carol", "/bin/work", {}, 1, 512, 10, 450);
        AEGIS_CHECK(prof.apply_proactive_sizing(next_job));
        AEGIS_CHECK(next_job.get_expected_time_ms() == 400);
        AEGIS_CHECK(next_job.get_time_limit_ms() >= 575);
    }

    return 0;
}
