# Novel HPC Scheduling Research & Adaptive Implementations in Aegis

## 1. Research Context

Modern HPC workload-management research highlights three major gaps in classical static schedulers (Slurm and HTCondor):

1. **Walltime Misestimation & Backfill Degradation**:
   Users routinely overestimate walltime limits (often using <10% of requested time) to avoid premature kills, or underestimate them and suffer `TIMEOUT` failures. Inaccurate walltimes break EASY/Conservative backfilling windows.
   Recent work on tail-aware predictors (e.g., TARE) and online learning emphasizes *underprediction mitigation*—applying asymmetric safety margins so jobs are not killed mid-flight while still tightening over-inflated estimates.

2. **Concept Drift in Online Workload Telemetry**:
   Static offline models degrade as user binaries, datasets, and cluster hardware evolve. Online Exponential Moving Average (EMA) and incremental updates allow schedulers to adapt continuously without offline retraining.

3. **Asynchronous Many-Task (AMT) Runtime Integration**:
   Traditional schedulers rely on coarse-grained polling loops or blocking OS threads. Runtimes like **HPX** replace blocking waits with lightweight user-level tasks, dataflow futures (`hpx::async` / `hpx::when_all`), work-stealing, and Active Global Address Space (AGAS) locality transparency.

---

## 2. Implemented Novel Capabilities in Aegis

### A. Online Tail-Aware `WorkloadProfiler`
Located in `include/aegis/scheduling/workload_profiler.h` and `src/scheduling/workload_profiler.cpp`:
* Aggregates per-executable telemetry online (`total_runs`, `completions`, `failures`, `timeouts`, `ema_runtime_ms`, `max_runtime_ms`).
* Uses EMA (`alpha = 0.3` default) to track recent runtime shifts (concept-drift adaptivity) combined with peak-observed bounds.
* Computes a tail-aware safety bound (`max(1.25 * ema_runtime_ms, 1.15 * max_runtime_ms)`) and proactively adjusts underestimated job time limits via `apply_proactive_sizing()` *before* dispatch, reducing wasted `TIMEOUT -> HELD -> Retry` cycles.

### B. Starvation-Free Priority Aging + EASY Backfilling
* `JobQueue::age_jobs()` prevents low-priority starvation across scheduling cycles.
* `Scheduler::schedule_cycle(queue, head_of_line_slack_ms)` backfills bounded short jobs into idle resource fragments whenever the head-of-line job is blocked.

### C. Effinciomer: MOCC-Inspired 5D Contention Temperature Engine & Self-Healing Backoff
Located in `include/aegis/scheduling/effinciomer_engine.h` and `src/scheduling/effinciomer_engine.cpp` (`EffinciomerEngine`):
* Models per-node contention temperature `temp[5]` across five normalized hardware dimensions (`ResourceVec`: `cpu`, `ddr`, `sm`, `hbm`, `pcie`) fed by `TelemetryCollector` (`/proc/stat`, `/proc/meminfo`, `sysfs powercap/intel-rapl`, and optional runtime-loaded `libnvidia-ml.so.1`).
* **Heat & Decay Update**: When a dimension crosses `saturation_knee` (default `0.80`) or an IPC drop is observed, `temp[d]` increases by `heat_step` (`0.30`); otherwise it decays exponentially (`temp[d] *= 0.75`).
* **Hybrid Optimism Switching**: Nodes start `OPTIMISTIC` (co-location/MPS) to amortize static idle power and switch to `PESSIMISTIC` (exclusive/MIG isolation) when any dimension reaches `hot_threshold` (`0.70`), restoring `OPTIMISTIC` only after cooling below `cool_threshold` (`0.45`).
* **Graduated 3-Tick Backoff**: After `backoff_windows` (`3`) consecutive hot ticks, `EffinciomerEngine` marks the node backed off, triggers `SchedulerAdapter::apply_actuation()` (power cap / CPU quota, failing gracefully without privileges), and logs every transition and recovery event.
* **4-Way Ablation & Pluggable Adapters**: `Aegis_Scheduler` supports `--policy=exclusive`, `--policy=naive_concurrent`, `--policy=omecs_static`, and `--policy=effinciomer`, paired with `TraceReplayAdapter` (SWF/CSV), `SlurmAdapter`, `TraceSimulator` (`--sim`), and `ExperimentCsvLogger`.

---

## 3. Future Research Extensions

1. **HPX Distributed Worker Localities (`AGAS` + `LCI` Parcelports)**:
   Replace local `fork()` dispatch with HPX component actions across physical compute nodes, overlapping scheduling computation with remote status telemetry.
2. **Preemptive Thermal/Health-Aware Node Draining**:
   Feed node health telemetry (correctable ECC memory errors, thermal throttling) into `NodeState::DRAINING` transitions before jobs fail.
3. **LLM / Script-Feature Walltime & Resource Inference**:
   Combine static job-script analysis (command flags, input sizes) with `WorkloadProfiler` online EMA priors for cold-start workloads with zero execution history.
