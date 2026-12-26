# btest Benchmarks & Parity Log

All measurements compare stock `python3` vs `btest` (`0.1.0`, Blood `0.0.23` release build, `640 KB` arm64 binary) on Apple Silicon macOS against a real **1,269-file / 17,041-test** Python repository (strictly read-only).

| Date | Benchmark | Stock `python3` | `btest` | Speedup | Parity |
|---|---|---:|---:|---:|---|
| 2026-12-26 | Full file scan + 17,041 test-method discovery + FNV-1a content hash (`darwin`, 1,269 files, single-threaded) | Multi-second `unittest` import | **84–219 ms** (warm: 84 ms) | >10x vs `unittest` import | **100%** (`1269/1269`, 0 diff) |
| 2026-12-26 | Platform manifest filtering + scan (`linux`, 1,123 files, 16,117 test methods) | — | **84.12 ms** | — | **100%** (`1123/1123`, 0 diff) |
| 2026-12-26 | 50 real macOS kernel Seatbelt probes (`sandbox_init` micro-child vs `/usr/bin/sandbox-exec` + `python3`) | 751 ms (15.0 ms/probe) | **218 ms** (4.3 ms/probe, **0 `python3` spawned**) | **3.4x** (single-threaded) | **100%** (`EPERM`/allow) |
| 2026-12-26 | 50 APFS `clonefile` CoW directory clones (fixture pool) | ~400 ms/fixture (`git init` + bootstrap) | **23 ms total (0.46 ms/clone)** | **~850x** vs cold fixture setup | **100%** isolated CoW |
| — | Stage 1 zero-spawn suite (50 -> 1,269 files) | TBD | TBD | — | Pending Slice 1 |
