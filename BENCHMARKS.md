# btest Benchmarks & Parity Log

All measurements compare stock `python3` (`3.15.3`) vs `btest` (`0.1.0`, Blood `0.0.23` release build, Apple Silicon `arm64`, 4P+6E cores) against a real **1,269-file / 17,058-test** Python repository (strictly read-only).

| Date | Benchmark | Stock `python3` | `btest` | Speedup | Parity |
|---|---|---:|---:|---:|---|
| 2026-12-26 | Slice 0: Full file scan + test-method discovery + FNV-1a hash (`darwin`, 1,269 files, serial) | Multi-second `unittest` import | **84–219 ms** (warm: 84 ms) | >10x vs `unittest` import | **100%** (`1269/1269`, 0 diff) |
| 2026-12-26 | Slice 1: Parallel discovery + test methods + FNV-1a + import extraction (`darwin`, 1,269 files, 10 cores) | Multi-second `unittest` import | **20.3–25.0 ms** warm (`37.8 ms` cold) | **~4x** vs Slice 0 serial | **100%** (`1269/1269`, 0 diff) |
| 2026-12-26 | Slice 1: Transitive local Python import graph (`2,334` `.py` files, `314,818` transitive dep links) | — | **37.8–45.6 ms** warm | — | Exact transitive invalidation |
| 2026-12-26 | Slice 0: 50 real macOS kernel Seatbelt probes (`sandbox_init` micro-child vs `/usr/bin/sandbox-exec` + `python3`) | 751 ms (15.0 ms/probe) | **218 ms** (4.3 ms/probe, **0 `python3` spawned**) | **3.4x** (single-threaded) | **100%** (`EPERM`/allow) |
| 2026-12-26 | Slice 1A.1: Persistent Seatbelt micro-child pool (`btest sandbox-pool-bench`, 850 real kernel probes across 9 ops) | ~24–40 s | **~17–75 µs/probe** (1 micro-child, **0 `python3` spawned**) | **240x–581x** | **100%** (`850/850` exact kernel `errno`) |
| 2026-12-26 | Slice 0: 50 APFS `clonefile` CoW directory clones (fixture pool) | ~400 ms/fixture (`git init` + bootstrap) | **23 ms total (0.46 ms/clone)** | **~850x** vs cold fixture setup | **100%** isolated CoW |
| 2026-12-26 | Slice 1A: Mutation suite (`btest mutate-check`: 27 deliberate defects incl. Seatbelt `.sb` loosening & `-I` isolated mode + 7 controls) | 27/27 failures | **27/27 caught, 7/7 controls** (`16` `VExec`, `6` `sandbox_pool` hits, **0 `python3` spawns**) | — | **100%** (**0** false greens) |
| 2026-12-26 | Slice 1A: Seatbelt-heavy module (`86` kernel probes, cold / warm) | 823 ms | **232 ms** cold (`56 MB` RSS, `86` `sandbox_pool` hits, `0` spawns) / **90.2 ms** warm (`22 MB` RSS) | **3.5x** cold / **9.1x** warm | **100%** (`4/4`, **0** false greens, **0** false reds) |
| 2026-12-26 | Slice 1A: Mac-only Seatbelt selftest (`20` kernel probes, cold / warm) | 2,470 ms | **404 ms** cold (`55 MB` RSS, `20` `sandbox_pool` hits, `0` `python3` spawns) / **93.5 ms** warm (`23 MB` RSS) | **6.1x** cold / **26.4x** warm | **100%** (`1/1`, **0** false greens, **0** false reds) |
| 2026-12-26 | Slice 1A: Full Mac-only gate (`--darwin-only --verify-parity`, **85 modules / 666 tests**, cold `--jobs 4`) | 941.0 s (serial) | **283.6 s** exec (`583 MB` aggregate RSS across 4 workers; `113` `VExec` in-proc, `352` `sandbox_pool` hits) | **3.3x** cold | **100%** (`666/666`, **0** false greens, **0** false reds) |
| 2026-12-26 | Slice 1: Single CLI-heavy module cold / warm (`48` tests, `26` `VExec` in-proc, `0` `python3` spawns) | 3,943 ms | **2,683 ms** cold (`97 MB` RSS) / **93.7 ms** warm (`21 MB` RSS, `libpython` skipped) | **1.4x** cold / **42x** warm | **100%** (`48/48`, 0 diff) |
| 2026-12-26 | Slice 1: 20-module real-world batch (`432` tests, cold single-threaded `--verify-parity`) | 139.2 s | **149.5 s** (`280 MB` RSS; `30` `VExec` in-proc) | **0.9x** cold (1-core) | **100%** (`432/432`, **0** false greens, **0** false reds) |

## Notes on Cold vs Warm Speed (Slice 1A Complete)

- **100% parity across the full Mac-only gate:** Across all **85 Mac-only modules (666 tests)**, the Seatbelt selftest, and **27 deliberate defect mutations** (including Seatbelt `.sb` policy loosening and `-I` isolated mode), `btest` reported **0 false greens** and **0 false reds**.
- **Real-kernel `sandbox_pool` wired into `VExec`:** `352` `/usr/bin/sandbox-exec` probes across the 85-module gate and `20` probes in the Seatbelt selftest executed directly against persistent macOS Seatbelt micro-children (`sandbox_init_with_parameters`) with `0` `python3` spawns, delivering **3.5x–6.1x** cold speedups on Seatbelt-heavy suites and **3.3x** overall cold speedup across all 85 modules (`283.6 s` vs `941.0 s` stock `python3` serial).
- **Warm incremental cache:** Unchanged modules skip booting `libpython` entirely (`~90–94 ms` total, `0.0 ms` exec, `22–23 MB` RSS), while `.sb` profile hashes are mixed into the cache contract so any Seatbelt policy edit invalidates cached passes immediately.
