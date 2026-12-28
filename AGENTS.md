# AGENTS.md

Instructions for AI coding agents and automated contributors working in **Aegis Scheduler**.

---

## 1. Repository Overview

Aegis Scheduler is a C++20 HPC job scheduler and self-healing orchestration engine inspired by HTCondor and Slurm, using **HPX 2.0.0** (optional for `aegis_core` + tests, required for `Aegis_Scheduler`), **libhwloc**, and **ncursesw**.

Key directories:
* `include/aegis/` — Public headers (`model/`, `scheduling/`, `runtime/`, `adapter/`, `ui/`) included via `#include "aegis/..."`.
* `src/` — Private `.cpp` implementations mirroring `include/aegis/`.
* `apps/main.cpp` — `Aegis_Scheduler` HPX runtime entry point (`cli`, `tui`, `exec`, `topo`, `nodes`, `demo`).
* `scripts/` — `check_limits.py` and `aegis_agent.py` out-of-process policy sidecar.
* `tests/` — CTest suite (12 targets).

---

## 2. Build, Test & Verification Commands

Run all three checks before finishing any code change:

```bash
# 1. Line-length (NOC <= 120) and file-length (LOC <= 500) check
python3 scripts/check_limits.py --max-chars 120 --max-lines 500

# 2. Build & run CTest (Debug or Release)
cmake -B build && cmake --build build -j && ctest --test-dir build --output-on-failure

# 3. Sanitizer build (recommended for concurrency, queue, fork/waitpid, or hwloc edits)
cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake --build build-asan -j
ASAN_OPTIONS=detect_leaks=0 ctest --test-dir build-asan --output-on-failure
```

---

## 3. Hard Constraints & Conventions

1. **Release-Safe Test Assertions**:
   * **Never** use `cassert` (`assert(...)`) in `tests/`. Under `-DCMAKE_BUILD_TYPE=Release` (`-DNDEBUG`), `assert(...)` compiles out and skips side effects.
   * Always include `tests/test_common.h` and use `AEGIS_CHECK(cond)`.
2. **Line & File Limits (`scripts/check_limits.py`)**:
   * Every file in `include/`, `src/`, `apps/`, and `tests/` must have `<= 120` characters per line and `<= 500` lines per file.
3. **Documentation**:
   * Do **not** use emojis in `README.md`, `docs/`, `CONTRIBUTING.md`, or code comments.
   * Use Doxygen-style doc comments (`/** ... */`) for new public classes, structs, and methods.
   * Record significant architectural choices in `docs/design-decisions.md`.
4. **Separation of Concerns**:
   * Keep `aegis_core` independent of HPX headers so `aegis_core` and all CTest targets compile and pass on runners without HPX installed.
   * Keep scheduling policy decisions in `Scheduler` (never inside `Node` or `Job`).
   * Preserve `Job::is_active_epoch()` commit-fence checks in `JobMonitor` so stale dispatches cannot mutate state or double-release resources.
5. **Hygiene**:
   * Never commit `build/`, `build-asan/`, `.idea/`, or `.vscode/` artifacts.
