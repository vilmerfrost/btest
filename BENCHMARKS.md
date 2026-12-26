# btest Benchmarks & Parity Log

All measurements compare stock `python3` (`3.15.3`) vs `btest` (`0.1.0`, Blood `0.0.23` release build, Apple Silicon `arm64`) against a real **1,269-file / 17,058-test** Python repository (strictly read-only).

| Date | Benchmark | Stock `python3` | `btest` | Speedup | Parity |
|---|---|---:|---:|---:|---|
| 2026-12-26 | Slice 0: Full file scan + test-method discovery + FNV-1a hash (`darwin`, 1,269 files, serial) | Multi-second `unittest` import | **84–219 ms** (warm: 84 ms) | >10x vs `unittest` import | **100%** (`1269/1269`, 0 diff) |
| 2026-12-26 | Slice 1: Parallel discovery + test methods + FNV-1a + import extraction (`darwin`, 1,269 files, 10 cores) | Multi-second `unittest` import | **20.3–25.0 ms** warm (`37.8 ms` cold) | **~4x** vs Slice 0 serial | **100%** (`1269/1269`, 0 diff) |
| 2026-12-26 | Slice 1: Transitive local Python import graph (`2,334` `.py` files, `314,818` transitive dep links) | — | **37.8–45.6 ms** warm | — | Exact transitive invalidation |
| 2026-12-26 | Slice 0: 50 real macOS kernel Seatbelt probes (`sandbox_init` micro-child vs `/usr/bin/sandbox-exec` + `python3`) | 751 ms (15.0 ms/probe) | **218 ms** (4.3 ms/probe, **0 `python3` spawned**) | **3.4x** (single-threaded) | **100%** (`EPERM`/allow) |
| 2026-12-26 | Slice 0: 50 APFS `clonefile` CoW directory clones (fixture pool) | ~400 ms/fixture (`git init` + bootstrap) | **23 ms total (0.46 ms/clone)** | **~850x** vs cold fixture setup | **100%** isolated CoW |
| 2026-12-26 | Slice 1: Mutation suite (`btest mutate-check`: 25 deliberate defects + 5 clean controls, `VExec` on) | 25/25 failures | **25/25 caught, 5/5 controls** (`14` in-proc `VExec`, **0 `python3` spawns**) | — | **100%** (**0** false greens) |
| 2026-12-26 | Slice 1: Single CLI-heavy module cold (`48` tests, `VExec` in-proc: `26` calls, `0` `python3` spawns) | 3,943 ms | **2,683 ms** (`97 MB` RSS) | **1.4x** cold | **100%** (`48/48`, 0 diff) |
| 2026-12-26 | Slice 1: Same CLI-heavy module warm (`bsqlite` content-addressed skip cache, `libpython` not booted) | 3,943 ms | **93.7 ms total / 8.5 ms exec** (`21 MB` RSS) | **42x** total (**464x** exec) | **100%** (`cached_pass`) |
| 2026-12-26 | Slice 1: 20-module real-world batch (`432` tests, cold single-threaded `--verify-parity`) | 139.2 s | **149.5 s** (`280 MB` RSS; `30` `VExec` in-proc, `238` `python3` fallbacks + `git`/`bash`) | **0.9x** cold (1-core) | **100%** (`432/432`, **0** false greens, **0** false reds) |

## Notes on Cold vs Warm Speed (Slice 1 -> Next)

- **100% parity achieved first:** Across 432 real production tests (including passing, failing, skipped, `subTest`, `ThreadPoolExecutor`, and signal-handling tests) plus 25 deliberate defect mutations, `btest` reported **0 false greens** and **0 false reds**.
- **Where cold time currently goes in the 20-module batch:** Most of the `149.5 s` is spent in serial execution of `git`/`bash` and `-I`/`signal`-bearing child processes (`3,108` real spawns on 1 core). Next optimizations for Slice 1.6 / Slice 2:
  1. Parallel module execution across CPU cores (`PoolTasks` + PEP 684 subinterpreters / worker pool).
  2. Broader `VExec` coverage (`-I` isolated mode + in-process `git` routing via `pkg/git`).
