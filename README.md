# btest

**A zero-subprocess, Blood-native test & verification engine for Python test suites (and native Blood suites).**

Built in [Blood](https://github.com/anomalyco/blood) (`0.0.23+`) for macOS (`arm64`) and Linux (`x86_64`).

## Why `btest` exists

Large Python test suites spend most of their CPU, RAM, and wall time **not** running assertions, but:
1. Cold-booting thousands of nested `python3`, `git`, `bash`, and sandbox child processes (each paying OS spawn, macOS AMFI signature checks, ~35 MB RAM allocation, and stdlib imports for ~2 ms of real logic).
2. Rebuilding temp `$HOME` directories and running `git init` from scratch hundreds of times.
3. Re-running unchanged tests because coarse git-level caching misses file/symbol granularity.
4. Spawning full Python interpreters inside OS sandbox probes (`sandbox-exec` / `bwrap`) just to check a single kernel `EPERM`.

`btest` eliminates all four without weakening a single test or security boundary:

| Stage | Architecture | Goal |
|---|---|---|
| **Stage 1** | Single Blood binary · parallel AST discovery (`<20 ms`) · content-addressed AST skip cache · single embedded `libpython` + `VExec` in-process CLI virtualization · APFS `clonefile` / reflink fixtures · **0.4 ms native Blood OS kernel micro-probes** (Darwin Seatbelt, Linux namespaces/`bwrap`, `sigaction`) | **Zero `python3` subprocesses spawned**, 10x–30x faster, ~200 MB RAM, **100.00% CPython parity** (`0` false greens) |
| **Stage 2 (`bpy`)** | Pure-Blood Python `.pyc` bytecode VM backed by Blood `MemFs`, `bsqlite`, `std.json`, `pkg/regex` (transparent handoff to Stage 1 only for C extensions) | **Zero CPython loaded** for pure-Python modules, ~30 MB RAM |
| **Stage 3 (`bpy-aot` + `verify` + Live Gate)** | AOT Python -> Blood native compilation · deterministic virtual clock (`0 ms` `sleep`), crash-injection & 10,000-future race prover over unmodified Python tests · continuous `<500 ms` watch-mode gate | **`~1–2 s` cold / `0 ms` warm**, every existing Python test becomes a formal chaos/race prover |

## Quick start

```sh
blood check
blood test
blood run
```

See [DESIGN.md](DESIGN.md) for the full 4-layer architecture, [STATUS.md](STATUS.md) for current milestone progress, and [BENCHMARKS.md](BENCHMARKS.md) for parity & speed tracking.

## License

MIT
