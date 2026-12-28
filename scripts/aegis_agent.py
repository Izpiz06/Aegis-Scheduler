#!/usr/bin/env python3
"""Out-of-process energy-aware policy sidecar (aegis-agent) for Aegis Scheduler.

Reads cluster telemetry JSON lines from stdin and emits bounded policy
recommendations (policy, backfill_slack_ms, power_cap_watts) on stdout.
"""

import json
import sys


def decide_policy(telemetry: dict) -> dict:
    pending = int(telemetry.get("pending_jobs", 0))
    active = int(telemetry.get("active_jobs", 0))
    power_w = float(telemetry.get("current_power_watts", 0.0))
    cap_w = float(telemetry.get("power_cap_watts", 0.0))

    # High power pressure -> enforce ENERGY_EFFICIENT placement & tight backfill
    if cap_w > 0.0 and power_w >= 0.85 * cap_w:
        return {
            "policy": "ENERGY_EFFICIENT",
            "backfill_slack_ms": 500,
            "power_cap_watts": cap_w,
        }

    # Heavy queue backlog -> BEST_FIT bin-packing with wider backfill slack
    if pending >= 4:
        return {
            "policy": "BEST_FIT",
            "backfill_slack_ms": 1500,
            "power_cap_watts": cap_w,
        }

    # Light/moderate load -> ENERGY_EFFICIENT to favor ECO nodes
    if active <= 2 and pending > 0:
        return {
            "policy": "ENERGY_EFFICIENT",
            "backfill_slack_ms": 800,
            "power_cap_watts": cap_w,
        }

    return {
        "policy": "BEST_FIT",
        "backfill_slack_ms": -1,
        "power_cap_watts": cap_w,
    }


def main() -> int:
    for raw in sys.stdin:
        line = raw.strip()
        if not line:
            continue
        telemetry = json.loads(line)
        print(json.dumps(decide_policy(telemetry)), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
