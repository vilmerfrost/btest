<picture>
  <source media="(prefers-color-scheme: dark)" srcset="logo/wordmark-dark.svg">
  <img src="logo/wordmark-light.svg" alt="btest" height="56">
</picture>

btest runs Python and Blood test suites in a single native [Blood](https://blood-lang.org) binary without spawning child `python3` processes, keeping real OS kernel probes (macOS Seatbelt, Linux namespaces/`bwrap`, `sigaction`) and copy-on-write fixtures intact. Set `BTEST_OFF=1` to fall back to stock `python3` at any time.

All three execution stages are live in Blood `0.0.23` (`0` lint findings, `38/38` Blood tests, `50/50` mutation detection, `12/12` adversarial torture checks):

- **Stage 1 (`--engine embed`):** Single embedded `libpython` with `VExec` in-process subprocess virtualization, persistent macOS Seatbelt micro-child pool (`~17–75 µs/probe`), APFS `clonefile` / Linux reflink CoW fixtures, parallel AST discovery, transitive `bsqlite` skip cache, and native `--blood-pkg` passthrough. Verified at **100% parity across 1,271 real modules (`22,494` test/subtest outcomes)** with **0 false greens, 0 false reds** and **3.8x** aggregate cold speedup (**141.6x** warm).
- **Stage 2 (`--engine bpy`, default via `--engine auto`):** Pure-Blood Python `.py` compiler, CPython `.pyc` `marshal` v4 decoder, zero-GC bytecode VM, and Blood-native stdlib (`unittest`/`mock`, `json`, `re`->`regex`, `sqlite3`->`bsqlite`, `os`/`pathlib`/`tempfile`/`io`, `hashlib`/`base64`/`collections`/`itertools`/`functools`/`dataclasses`/`datetime`). Runs pure-Python suites with **`libpython_loaded=false`**, `0` `python3` spawns, and **`9–10 MB` RSS** (`3.1x` batch / up to `8.1x` per-module speedup), falling back transparently to Stage 1 only on C extensions.
- **Stage 3 (`--engine aot` + `--chaos` / `--replay` + `btest watch`):**
  - **`bpy-aot` (`--engine aot`):** Lowers eligible pure-Python `unittest` suites directly from Python AST -> Blood source -> cached native ARM64/x86_64 binaries (`<cache-dir>/aot/<sha256>/`), running compute-heavy suites in **`2.8–11.7 ms`** at **`7–8 MB` RSS** (**`13.4x–24.1x`** faster than stock `python3`, **`233.3x`** faster than `bpy`) with clean fallback and **0 false greens**.
  - **Deterministic Multiverse Chaos Prover (`--chaos --chaos-runs N --replay 0x...`):** Virtual clock (`DetClock`: `time.sleep(5.0)` runs in **`0.17 ms`** wall time) + crash-injectable in-memory CoW filesystem (`CrashFs`) with automatic counterexample shrinking and 1-command deterministic `--replay`. Catches non-atomic Python state writers that pass `100%` under stock `python3`, while hardened temp+`flush`+`os.fsync`+`os.replace` Python survives **`1,000/1,000` chaos futures in `26 ms` (`0` violations)**.
  - **Speculative Live Gate (`btest watch`):** Uses Blood `pkg/watch` (macOS FSEvents / Linux `inotify`) at **`17 MB` RSS** to re-run ONLY transitively affected modules in **`22.6 ms`** on save, write atomic `watch_status.json`, and populate `btest-cache.sqlite` so subsequent `btest run` calls get an instant **`0.0 ms` exec** warm cache hit.

## Slice 0 -> Stage 3 highlights

Measured on Apple Silicon macOS (Blood `0.0.23` release build) against a 1,271-file, 17,107-test Python repository (strictly read-only) plus compute, chaos, and live-watch benchmarks. Shorter bars are better. Each panel uses its own scale.

<!-- picture -->
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/numbers-dark.svg">
  <img src="docs/numbers-light.svg" alt="50 macOS Seatbelt probes: btest 218 ms (4.3 ms/probe, 0 python3 spawned), sandbox-exec + python3 751 ms (15.0 ms/probe). Isolated fixture setup per fixture: btest 0.46 ms (APFS clonefile CoW), git init + bootstrap ~400 ms." width="760">
</picture>
<!-- end picture -->

- **Discovery & skip cache:** 1,271 files / 17,107 test methods discovered in **20.3–25.0 ms** warm across 10 cores (`100%` parity); warm `bsqlite` cache hits skip `libpython` completely (**141.6x** faster than cold, `0.0 ms` exec).
- **Real OS kernel probes:** Persistent Seatbelt micro-child pool runs real macOS kernel probes at **~17–75 µs/probe** (**240x–581x** faster than `/usr/bin/sandbox-exec` + `python3`, `0` `python3` spawns, `100%` kernel `errno` parity); APFS `clonefile` clones take **0.46 ms/fixture**.
- **Pure-Blood `bpy` & `bpy-aot`:** Pure-Python runs load **zero CPython** (`libpython_loaded=false`, `7–10 MB` RSS); cached `bpy-aot` native binaries reach **13.4x–24.1x** over stock `python3` and **233.3x** over `bpy` on compute-heavy Python suites.
- **Deterministic chaos & live watch:** `time.sleep(5.0)` executes in **0.17 ms** virtual time; `1,000` `CrashFs` futures finish in **26 ms**; live FSEvents `btest watch` re-runs only affected modules in **22.6 ms** at **17 MB** RSS.
- **Zero false greens:** `1,271/1,271` monorepo modules (`22,494` outcomes), `50/50` `mutate-check`, and `12/12` `torture-check --all` (across `embed`, `bpy`, `aot`, `auto`, and `BTEST_OFF=1`). [All measurements](BENCHMARKS.md)

## Build & Verify

```sh
blood check && blood lint && blood test   # needs Blood 0.0.23 and a C compiler for shim.c
blood build --release -o btest            # builds the native release binary
./btest mutate-check                      # 50/50 mutation gauntlet (0 false greens)
./btest torture-check --all               # 12/12 adversarial Stage 1-3 torture suite
```

Run `btest --help` to list subcommands (`run`, `watch`, `discover`, `graph`, `verify-parity`, `mutate-check`, `torture-check`, `probe-darwin`, `sandbox-pool-bench`, `clone-bench`, `sig-check`).

[Architecture](DESIGN.md) · [Plan](PLAN.md) · [Status](STATUS.md) · [Benchmarks](BENCHMARKS.md)

## License

[MIT](LICENSE).
