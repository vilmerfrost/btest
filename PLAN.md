# btest — Master Execution Plan (Slice 0 -> Stage 3)

> **Purpose:** Self-contained, agent-executable build plan for `btest` so any fresh session in this repository's root can pick up the next slice immediately with zero missing context.
>
> **Companion docs:** [DESIGN.md](DESIGN.md) · [STATUS.md](STATUS.md) · [BENCHMARKS.md](BENCHMARKS.md)

---

## Non-Negotiable Rules (Every Slice)
1. **Zero false greens:** Differential parity (`--verify-parity`) against stock `python3` MUST report `0` false greens (every test failing under CPython MUST fail under `btest`, verified with deliberate bug-injection mutations).
2. **Real OS kernels for security boundaries:** Darwin Seatbelt (`sandbox_init`), Linux namespaces/`bwrap`, `sigaction`, `chflags`, `libproc`, `sysctl` always execute real kernel syscalls from native Blood micro-children — never mocked.
3. **Read-only on target repos during R&D:** `btest --repo <PATH>` must NEVER mutate `<PATH>`; all test writes happen in isolated APFS `clonefile` / reflink temp dirs.
4. **Instant kill switch:** `BTEST_OFF=1` preserves stock output and exit status for `run`, `pytest` and `selftests`. Missing runners, `shard` and `canary` exit `78`.
5. **Public-repo hygiene:** Keep this repo free of private client names, private hostnames, secrets, or machine-specific paths.

---

## Slice 0 — Bootstrap, Native Discovery & OS Kernel Primitives (DONE — `7e2b61e`)
- [x] Standalone Blood `0.0.23` binary (`640 KB` arm64 release) with `shim.c` FFI.
- [x] `btest discover --repo PATH [--platform darwin|linux] [--json]`: scans 1,269 files / 17,041 test methods + FNV-1a content hashes in `84 ms` warm (single-threaded).
- [x] `btest verify-parity --repo PATH`: `100%` module parity on `darwin` (`1,269/1,269`) and `linux` (`1,123/1,123`).
- [x] `btest probe-darwin`: real macOS kernel `sandbox_init` micro-child (`4.3 ms/probe`, 0 `python3` spawned, `3.4x` faster than `/usr/bin/sandbox-exec` + `python3`, `100%` `EPERM`/allow parity).
- [x] `btest clone-bench`: APFS `clonefile` CoW directory clones in `0.46 ms/clone`.
- [x] `btest sig-check`: direct kernel `sigaction()` hash for `SIGTERM`/`SIGHUP`.

---

## Slice 1A — Mac-Only Gate in Blood (`darwin` Milestone — NEXT)
**Goal:** Run an entire macOS-only test gate (Seatbelt sandbox tests, host-truth suites, Darwin kernel/Mach-O/launchd probes, system-runtime checks, and selftests) inside **one native Blood binary** with **zero `python3` subprocess storms**, **`~3–8 s` cold / `<1 s` incremental**, **`~150–250 MB` peak RAM** (no macOS memory-pressure throttling), and **`0` false greens** vs stock `python3`.

### 1A.1 Persistent Seatbelt Micro-Child Pool (`sandbox_pool.blood` + `shim.c`)
- Extend `shim.c` with a persistent **Seatbelt Profile Multiplexer**: for each unique `(profile_sha256, params_hash)`, fork **one** tiny ~300 KB Blood micro-child, apply `sandbox_init_with_parameters()` **once** against the real macOS kernel, and accept probe requests over a Unix socketpair (`OPEN_W`, `OPEN_R`, `UNLINK`, `RENAME`, `MKDIR`, `TCP_CONNECT`, `UNIX_CONNECT`, `EXEC_PROBE`).
- Turns repeated per-path `sandbox-exec` + `python3` loops (~40–60 ms + 40 MB RAM per probe) into **`~0.02 ms` (20 µs) per probe** inside the **real macOS Seatbelt kernel**, zero mocking.
- Benchmark live against real Seatbelt test suites and verify `100%` `EPERM`/allow parity.

### 1A.2 Parallel Discovery + Per-Unit AST-Exact Skip Cache (`graph.blood`) — DONE
- [x] Parallelized `discover.blood` across CPU cores (`scope`/`fork`/`Task.join` in `std.tasks.PoolTasks`) -> full 1,269-file discovery in **`20.3 ms` warm**.
- [x] Added `pkg/bsqlite` cache (`graph.blood`) keyed per test module: `hash(test_file_bytes + transitive_imported_local_py_bytes + env_contract + os_kernel_fingerprint)`.
- [x] Editing 1 helper file invalidates ONLY the tests that transitively depend on it; warm hits skip booting `libpython` entirely (`93.7 ms` total / `21 MB` RSS).

### 1A.3 Single Embedded `libpython` + `VExec` Subprocess Virtualizer (`py_embed.blood`, `vexec.blood`) — CORE DONE
- [x] The embedded worker dynamically loads `libpython` **once** via `dlopen(..., RTLD_NOW | RTLD_GLOBAL)` (zero hardcoded machine paths) and executes discovered `unittest` modules in-process with:
  - per-module `PATH` mutation guard,
  - direct Blood `sigaction_hash()` check before/after each unit (`SIGTERM`/`SIGHUP` leak detection),
  - `NetworkDisabled` socket guard (`--no-network`),
  - full `subTest` / `expectedFailure` / `unexpectedSuccess` / `wasSuccessful()` parity,
  - live failure streaming (`LIVE-FAIL <step> <test_id>`) and JSON ledger output (`--ledger`).
- [x] Intercepts synchronous `subprocess.run` / `check_output` / `check_call` / `call` in `VExec` for `[sys.executable, -c/script/-m]` and `PATH`-resolved Python shebang CLIs with thread-safety & stdlib-mutation bailouts -> **0 false greens, 0 false reds**.
- [ ] Next: route `/usr/bin/sandbox-exec` probes into `sandbox_pool.blood` (1A.1), broaden `VExec` to `-I` isolated mode + in-process `pkg/git`, and add warm `/usr/bin/python3` worker + multi-core module execution.

### 1A.4 APFS `clonefile` Golden Fixture Pool + Native Darwin Kernel Probes (`cow_fixture.blood`) — PARTIAL
- [x] Pre-bakes one golden isolated `$HOME` template per run and hands each test a **`0.46 ms` APFS `clonefile` CoW copy** (`cow_fixture.blood`, exposed via `BTEST_COW_HOME` and `--isolate-home`).
- [ ] Next: pre-baked git repo + worktree template and Darwin-specific `sysctl`/`proc_pidpath`/`LOCAL_PEERCRED`/`kqueue`/`pkg/binfmt` probes.

### 1A.5 Slice 1A Verification & Exit Gate — CORE VERIFIED
- [x] `btest mutate-check`: 25 deliberate defects + 5 clean controls -> **25/25 caught (100%)**, **0 false greens**, `14` in-process `VExec` calls, **0 `python3` spawns**.
- [x] `btest run --repo <TARGET> --limit 20 --verify-parity`: **432/432 real tests** verified against stock `python3` -> **0 false greens, 0 false reds**; `BTEST_OFF=1` verified.
- [ ] Next: add `--darwin-only` filter + scale `--verify-parity` across the full Mac-only gate and 300 -> 1,269 modules.

---

## Slice 1B — Full Suite Expansion & Linux Kernel Parity
**Goal:** Extend the proven Slice 1A engine to run the **entire 1,000+ module portable suite** on macOS and Linux `x86_64` with `0` false greens.

- [ ] Scale `btest run --repo <TARGET> --verify-parity` across 50 -> 300 -> all 1,269+ modules (`0` false greens + 50-bug mutation suite).
- [x] Added Linux `unshare(CLONE_NEWUSER|CLONE_NEWNS)` + `mount(MS_RDONLY)` micro-probe (`btest_linux_ns_probe`) and Linux `FICLONE` reflink copy in `shim.c` (pending live Linux `x86_64` host build/verification).
- [ ] Add native `blood test` passthrough so Blood packages run under the exact same binary and ledger.

---

## Slice 2 — Stage 2: `bpy` Pure-Blood Python Bytecode VM
**Goal:** Execute pure-Python production code and tests **natively in Blood with ZERO CPython loaded** (~30 MB RAM, 30x–50x faster), seamlessly handing off only C-extension modules (e.g. `psycopg`) to Stage 1 (`_meta.handoff` pattern).

### 2.1 `.pyc` Loader & Core Bytecode VM (`src/bpy/`)
- Parse CPython `.pyc` code objects (`marshal` reader in Blood).
- Implement core object model (`None`, `bool`, `int`, `float`, `str`, `bytes`, `list`, `tuple`, `dict`, `set`, functions, classes, exceptions, generators, context managers).
- Implement ~120 core CPython opcodes in Blood with zero-GC ownership discipline.

### 2.2 Blood-Native Python Stdlib Backends (`src/bpy/stdlib_*.blood`)
- Map hot Python stdlib modules directly onto Blood first-party packages:
  - `sqlite3` -> `pkg/bsqlite`
  - `json` -> `std.json`
  - `re` -> `pkg/regex`
  - `os` / `pathlib` / `tempfile` / `shutil` -> Blood **`provide { std.sys.MemFs }`** (zero-disk in-memory filesystem for pure tests!)
  - `subprocess` -> `btest` `VExec`
  - `unittest` -> native Blood assertion + subtest runner
  - `http` / `urllib` -> Blood `pkg/http` with compile-time `NetworkDisabled` enforcement.

### 2.3 Continuous Differential Parity Gate
- `btest --engine=bpy --verify-parity` compares `bpy` against Stage 1 / stock CPython per module.
- Promote modules automatically from Stage 1 -> `bpy` once they hit 100% parity; any unsupported C-extension import cleanly hands off to Stage 1.

---

## Slice 3 — Stage 3: `bpy-aot` + Deterministic Multiverse Chaos (`--chaos`) + `0 ms` Live Gate
**Goal:** Stop interpreting Python altogether — compile Python AOT into native machine code via Blood's `0.2 s` incremental compiler, turn every existing Python test into a 10,000-future race/crash prover, and eliminate gate wait time completely.

### 3.1 AOT Compilation (`Python -> Blood IR -> Native ARM64/x86_64`)
- Lower typed/inferred `bpy` bytecode into Blood source/IR cached per function hash, leveraging Blood's incremental compiler (`0.2 s` single-function rebuild).
- Target: full 1,269-module cold run in **`~1–2 s` / `<30 MB` RAM**; 1-line edit verified in **`<250 ms`**.

### 3.2 Deterministic Multiverse Prover (`btest --chaos --replay <seed>`)
- Because Python code executes on Blood's algebraic effects (`provide { MemFs, DetClock, DetNet, FaultInjector }`) and `Tasks.Deterministic`:
  - **`time.sleep(N)` -> `0.000 ms` virtual clock advance** (eliminates flaky timeout/TTL tests).
  - Automatic fault injection at every `rename`/`fsync`/`open`/`flock` boundary + deterministic thread/lock schedule permutation across 10,000 simulated futures **on unmodified Python tests**.
  - Automatic failure shrinking (`std.tape`) emitting a minimal 1-command replay seed (`btest --replay 0x...`).

### 3.3 Continuous Speculative Watch-Mode Live Gate (`btest watch`)
- Silent `pkg/watch` (FSEvents / inotify) Blood daemon watches active worktrees.
- Within `~200–500 ms` of a file save, incrementally recompiles changed functions, runs affected tests at ~0.5% CPU, and caches exact-tree-hash verification receipts — turning `gate runner` / light-gate calls into **`0 ms` cache hits** (or immediate failure capsules before commit).
