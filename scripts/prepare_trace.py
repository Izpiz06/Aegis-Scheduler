#!/usr/bin/env python3
"""Convert real HPC traces (MIT Supercloud slurm-log.csv or PM100 CSV) to Aegis 11-col CSV."""

import argparse
import csv
import io
import re
import urllib.request

MIT_SLURM_URL = (
    "https://mit-supercloud-dataset.s3.amazonaws.com/"
    "datacenter-challenge/202201/slurm-log.csv"
)


def parse_tres(tres_str: str) -> dict:
    """Parse Slurm TRES string like '1=20,2=170000,4=1,1001=2'."""
    out = {}
    for part in tres_str.split(","):
        if "=" in part:
            k, v = part.split("=", 1)
            try:
                out[k.strip()] = float(v.strip())
            except ValueError:
                pass
    return out


def parse_gres_gpus(gres: str) -> int:
    """Extract GPU count from gres_used field (e.g. 'gpu:volta:2')."""
    if not gres:
        return 0
    m = re.search(r"gpu(?::[^:,\s]+)*:(\d+)", gres)
    return int(m.group(1)) if m else (1 if "gpu" in gres else 0)


def convert_mit_supercloud(rows_iter, limit: int, time_scale: float, max_cpus: int, max_mem: int):
    """Convert MIT Supercloud slurm-log rows to Aegis TraceReplayAdapter CSV rows."""
    out = []
    t0 = None
    for idx, row in enumerate(rows_iter):
        if len(out) >= limit:
            break
        try:
            ts = int(row.get("time_submit", 0) or 0)
            t_start = int(row.get("time_start", 0) or 0)
            t_end = int(row.get("time_end", 0) or 0)
        except ValueError:
            continue
        if t_start <= 0 or t_end <= t_start:
            continue

        if t0 is None:
            t0 = ts
        tres = parse_tres(row.get("tres_alloc", "") or row.get("tres_req", ""))
        cpus_raw = int(tres.get("1", row.get("cpus_req", 1) or 1))
        mem_raw = int(tres.get("2", 1024))
        gpus = max(parse_gres_gpus(row.get("gres_used", "")), int(tres.get("1001", 0)))

        cpus = max(1, min(max_cpus, cpus_raw))
        mem_mb = max(128, min(max_mem, mem_raw))
        submit_ms = max(0, int((ts - t0) * 1000.0 / time_scale))
        runtime_ms = max(100, min(3000, int((t_end - t_start) * 1000.0 / time_scale)))

        cpu_frac = min(1.0, cpus_raw / 40.0)
        ddr_frac = min(1.0, mem_raw / 340000.0)
        gpu_frac = min(1.0, gpus / 2.0) if gpus > 0 else 0.0
        out.append([
            idx + 1, submit_ms, runtime_ms, cpus, min(gpus, 1), mem_mb,
            f"{cpu_frac:.3f}", f"{ddr_frac:.3f}",
            f"{gpu_frac:.3f}", f"{gpu_frac * 0.85:.3f}", f"{gpu_frac * 0.40:.3f}",
        ])
    return out


def convert_pm100(rows_iter, limit: int, time_scale: float, max_cpus: int, max_mem: int):
    """Convert PM100 CSV rows (cores_alloc/num_gpus_alloc/run_time/avgpcon) to Aegis CSV."""
    out = []
    for idx, row in enumerate(rows_iter):
        if len(out) >= limit:
            break
        try:
            rt_s = float(row.get("run_time", row.get("runtime", 1)) or 1)
            cpus_raw = int(float(row.get("cores_alloc", row.get("num_cores_req", 1)) or 1))
            gpus = int(float(row.get("num_gpus_alloc", row.get("num_gpus_req", 0)) or 0))
            mem_raw = int(float(row.get("mem_req", 1024) or 1024))
            avg_p = float(row.get("avgpcon_per_node", row.get("avgpcon", 0)) or 0)
        except ValueError:
            continue
        if rt_s <= 0:
            continue

        cpus = max(1, min(max_cpus, cpus_raw))
        mem_mb = max(128, min(max_mem, mem_raw))
        runtime_ms = max(100, min(3000, int(rt_s * 1000.0 / time_scale)))
        power_frac = min(1.0, avg_p / 400.0) if avg_p > 0 else min(1.0, cpus_raw / 32.0)
        gpu_frac = min(1.0, gpus / 4.0) if gpus > 0 else 0.0
        out.append([
            idx + 1, 0, runtime_ms, cpus, min(gpus, 1), mem_mb,
            f"{power_frac:.3f}", f"{min(1.0, mem_raw / 262144.0):.3f}",
            f"{gpu_frac:.3f}", f"{gpu_frac * 0.85:.3f}", f"{gpu_frac * 0.40:.3f}",
        ])
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="Prepare MIT Supercloud / PM100 trace for Aegis.")
    ap.add_argument("--source", choices=["mit", "pm100"], default="mit")
    ap.add_argument("--input", default="", help="Local CSV path (empty streams MIT S3 sample).")
    ap.add_argument("--output", required=True, help="Output Aegis 11-column CSV path.")
    ap.add_argument("--limit", type=int, default=20, help="Max jobs to export.")
    ap.add_argument("--time-scale", type=float, default=1000.0, help="Time compression factor.")
    ap.add_argument("--max-cpus", type=int, default=4, help="Clamp CPUs to local test node.")
    ap.add_argument("--max-mem", type=int, default=4096, help="Clamp memory MB to local test node.")
    args = ap.parse_args()

    if args.input:
        with open(args.input, "r", encoding="utf-8") as fh:
            reader = csv.DictReader(fh)
            rows = (convert_mit_supercloud if args.source == "mit" else convert_pm100)(
                reader, args.limit, args.time_scale, args.max_cpus, args.max_mem
            )
    else:
        req = urllib.request.Request(MIT_SLURM_URL, headers={"Range": "bytes=0-262144"})
        with urllib.request.urlopen(req, timeout=15) as resp:
            text = resp.read().decode("utf-8", errors="replace")
        lines = text.splitlines()[:-1]  # drop potentially truncated last line
        reader = csv.DictReader(io.StringIO("\n".join(lines)))
        rows = convert_mit_supercloud(
            reader, args.limit, args.time_scale, args.max_cpus, args.max_mem
        )

    with open(args.output, "w", newline="", encoding="utf-8") as fh:
        writer = csv.writer(fh)
        writer.writerow([
            "job_id", "submit_ms", "runtime_ms", "cpus", "gpus", "memory_mb",
            "cpu", "ddr", "sm", "hbm", "pcie",
        ])
        writer.writerows(rows)
    print(f"Wrote {len(rows)} jobs to {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
