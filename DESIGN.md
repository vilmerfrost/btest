# btest Architecture & Roadmap

## Core Thesis

Replace multi-process Python test orchestration with **one native Blood `0.0.28+` binary** that runs existing Python test suites, native Blood test suites, and real OS kernel-boundary probes (macOS Seatbelt, Linux namespaces/`bwrap`, `SIGTERM`/`SIGHUP`) with **zero `python3` subprocess spawns**, **100.00% result parity**, and an instant `BTEST_OFF=1` kill switch.

---

## The 4-Layer Architecture

```text
  [CLI / CI / local dev / remote runners]
                     │
                     ▼
  ┌─────────────────────────────────────────────────────────────────────────┐
  │                      btest (ONE Native Blood Binary)                    │
  │                                                                         │
  │  LAYER 1: Parallel Discovery & AST-Exact Incremental Cache              │
  │    - Parallel Python AST parsing via pkg/tree_sitter (<20 ms for 1k+    │
  │      test files, zero Python imports during discovery).                 │
  │    - Content-addressed dependency cache in pkg/bsqlite:                 │
  │      hash(test AST + transitive prod ASTs + fixtures + env + OS/kernel).│
  │    - Cryptographically skips unchanged tests in ~0.05 ms.               │
  │                                                                         │
  │  LAYER 2: Supervised Execution (Stage 1 -> Stage 2 -> Stage 3)          │
  │    - Stage 1: Runs CPython in a fork pool or isolated worker.             │
  │      `VExec` intercepts `subprocess.run` for `python3` / repo CLIs and  │
  │      executes `main(argv)` in-process (~0.3 ms) with isolated           │
  │      stdin/stdout/stderr/env/cwd/argv.                                  │
  │      Routes `git` calls to in-process native git (`pkg/git`).           │
  │    - Stage 2 (`bpy`): Pure-Blood `.pyc` bytecode VM (~120 core opcodes) │
  │      backed by Blood `MemFs`, `pkg/bsqlite`, `std.json`, `pkg/regex`,   │
  │      handing off only C extensions to Stage 1 transparently.            │
  │    - Stage 3 (`bpy-aot` + `verify` + Live Gate): AOT Python -> Blood    │
  │      native compilation + virtual clock (`0 ms` sleep) + deterministic  │
  │      fault-injection / 10k-interleaving chaos prover (`--chaos`) +      │
  │      continuous `pkg/watch` background gate (`0 ms` warm hits).         │
  │                                                                         │
  │  LAYER 3: Native Blood OS Kernel-Boundary Micro-Probes (ZERO Python!)   │
  │    - Darwin Seatbelt: forks tiny ~300 KB Blood micro-child (~0.4 ms,    │
  │      ~1 MB RAM), invokes `sandbox_init_with_parameters()` via libSystem │
  │      FFI, executes real `open`/`rename`/`unlink`/`sysctl`/`libproc`/    │
  │      `chflags`/`LOCAL_PEERCRED` syscalls against the REAL macOS kernel, │
  │      and pipes back the exact kernel `errno`.                           │
  │    - Linux fences: forks tiny Blood micro-child, invokes real           │
  │      `clone(CLONE_NEWUSER|CLONE_NEWNS)` / `mount(MS_RDONLY)` / `prctl`  │
  │      / `bwrap` against the REAL Linux kernel (<1 ms).                   │
  │    - Signal hygiene: direct `sigaction()` snapshots before/after every  │
  │      test unit + real `kill(pid, SIGTERM)` delivery probes.             │
  │                                                                         │
  │  LAYER 4: CoW Fixture Pool & Native `blood test` Passthrough            │
  │    - APFS `clonefile` (macOS) / `FICLONE` reflink (Linux) clones        │
  │      pre-baked isolated `$HOME` + git fixtures in ~0.5 ms.              │
  │    - Runs native Blood test suites under the same runner & ledger.      │
  └─────────────────────────────────────────────────────────────────────────┘
```

---

## Hard Correctness Invariants

1. **Zero false greens:** Differential parity mode (`btest --verify-parity`) compares `btest` against stock `python3` across every test and a deliberate mutation suite. Any test that fails under CPython MUST fail under `btest` 100.00% of the time.
2. **Real OS kernel enforcement:** Seatbelt, Linux namespaces/`bwrap`, signals, and filesystem flags are always probed via real kernel syscalls from native Blood micro-children — never mocked.
3. **Hermetic in-process isolation:** Every `VExec` call runs with isolated `argv`, `env`, `cwd`, `stdin`/`stdout`/`stderr`, `PATH`-mutation detection, network-disable enforcement, and `sigaction` leak detection.
4. **Clean fallback:** `BTEST_OFF=1` preserves stock output and exit status for `run`, `pytest` and `selftests`. Missing runners, `shard` and `canary` exit `78`.
5. **No verdict is no pass:** `--boat` exits `0` only with a complete, consistent report of every shard, else `3`. `--bisect-order` and `--postgres` exit `2` when they cannot give an answer.
6. **Nothing outlives a run:** a detached supervisor shell owns each disposable PostgreSQL server and each set of sandboxes. It cleans up when its stdin ends, so SIGKILL of `btest` is covered too.

---

## Planned Module Layout

```text
btest/
  package.blood
  src/
    main.blood           # CLI, sharding, live failure reporting, ledger output
    discover.blood       # Parallel pkg/tree_sitter Python test discovery
    graph.blood          # Transitive AST + fixture hash cache (pkg/bsqlite)
    cow_fixture.blood    # APFS clonefile / Linux reflink fixture pool
    vexec.blood          # In-process subprocess router (Python CLI / git / shell)
    py_embed.blood       # Stage 1: libpython bridge inside the worker
    vm_worker.blood      # Supervised VM execution and ordered replies
                         # The CLI enables supervise in WatchOpts and SelftestOpts.
                         # Library callers keep local execution (no worker protocol).
    watchdog.blood       # Nesting guard and worker reply deadlines
    heartbeat.blood      # Active and completed module counts
    supervision.blood    # Heartbeats, status, run deadline and aggregate RSS
    preflight.blood      # Selection limits, cost estimates and worker budget
    comparison.blood     # Case outcomes and shard ledgers
    baseline.blood       # Temporary checkout for a reference run
    validated_cache.blood # Fixture capability hints and pass publication
    darwin_shim.c        # Minimal C shim for libpython + sandbox_init + sigaction
    kernel_probe.blood   # Layer 3: 0.4 ms native Blood Seatbelt/bwrap/signal probes
    parity.blood         # Differential shadow verifier (0 false greens)
    bpy/                 # Stage 2/3: Pure-Blood Python VM -> AOT -> --chaos prover
```

---

## Milestones

- **Slice 0 (Bootstrap + Proof):** Parallel AST discovery (`<50 ms` for 1,000+ test files, 100% ID parity with `unittest` discovery) + native Blood Darwin Seatbelt micro-probe (`sandbox_init_with_parameters`) benchmarked head-to-head against `/usr/bin/sandbox-exec` + `python3`.
- **Slice 1 (Stage 1 Zero-Spawn Runner):** Embedded `libpython` + `VExec` + in-process `git` + APFS `clonefile` fixture pool + AST-exact skip cache + `--verify-parity` with `0` false greens.
- **Slice 2 (Stage 2 `bpy`):** Pure-Blood `.pyc` bytecode VM + `MemFs` + `bsqlite` with transparent Stage 1 handoff for C extensions.
- **Slice 3 (Stage 3 `bpy-aot` + `--chaos` + Live Gate):** AOT Python -> Blood native compilation, virtual clock (`0 ms` `sleep`), deterministic crash/interleaving prover (`--replay` seeds), and continuous watch-mode verification.
