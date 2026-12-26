# btest — Master Execution Plan (Slice 0 -> Stage 3)

> **Purpose:** Self-contained, agent-executable build plan for `btest` so any fresh session in `/Users/vilmerfrost/Projects/blood/btest` can pick up the next slice immediately with zero missing context.
>
> **Companion docs:** [DESIGN.md](DESIGN.md) · [STATUS.md](STATUS.md) · [BENCHMARKS.md](BENCHMARKS.md)

---

## Non-Negotiable Rules (Every Slice)
1. **Zero false greens:** Differential parity (`--verify-parity`) against stock `python3` MUST report `0` false greens (every test failing under CPython MUST fail under `btest`, verified with deliberate bug-injection mutations).
2. **Real OS kernels for security boundaries:** Darwin Seatbelt (`sandbox_init`), Linux namespaces/`bwrap`, `sigaction`, `chflags`, `libproc`, `sysctl` always execute real kernel syscalls from native Blood micro-children — never mocked.
3. **Read-only on target repos during R&D:** `btest --repo <PATH>` must NEVER mutate `<PATH>`; all test writes happen in isolated APFS `clonefile` / reflink temp dirs.
4. **Instant kill switch:** `BTEST_OFF=1` always falls back to stock Python execution.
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

## Slice 1 — Stage 1: Zero-Subprocess Execution Engine (NEXT)
**Goal:** Run real Python `unittest` suites from `btest` with **ZERO `python3` subprocesses spawned**, `10x–30x` lower CPU/RAM/wall time, and `0` false greens across 50 -> 300 -> 1,000+ test modules.

### 1.1 Parallel Discovery + AST-Exact Content-Addressed Cache (`graph.blood`)
- Parallelize `discover.blood` across CPU cores (`fork`/`join` in `std.tasks`) -> cut full discovery from `84 ms` to **`<20 ms`**.
- Add `bsqlite` (`pkg/bsqlite`) cache keyed by:
  - `hash(test_file_bytes + transitive_imported_local_py_bytes + referenced_fixture_bytes + env_contract + os_kernel_version)`.
- Build lightweight local Python import resolver (`import foo`, `from bar import baz`, `sys.path.insert` repo dirs) in Blood so editing 1 production `.py` file invalidates ONLY tests that transitively depend on it.
- Emit exact skip proofs (`cached_pass`, `cache_key`, `invalidated_by`).

### 1.2 Single In-Process Embedded `libpython` (`py_embed.blood` + `py_embed_shim.c`)
- Link `libpython` **once** inside `btest` (macOS: `python3-config --includes --ldflags --embed`; Linux: `libpython3.x.so`) via `package.blood` FFI link flags.
- Boot the CPython runtime **once per `btest` process** (or 1 per OS worker thread using Python 3.13+/3.14+ PEP 684 subinterpreters — zero `posix_spawn`, zero macOS AMFI storms).
- Execute discovered `unittest.TestCase` classes/methods in-process with:
  - Per-module `PATH` mutation check before/after import and run,
  - Direct Blood `sigaction_hash()` check before/after each module (`SIGTERM`/`SIGHUP` leak detection),
  - `NetworkDisabled` socket audit hook parity,
  - Live failure streaming (`LIVE-FAIL <step> <test_id>` + detail block) and exact JSON ledger output (`DOD_LEDGER_DETAIL` compatible).

### 1.3 `VExec` — In-Process Subprocess Virtualizer (`vexec.blood`)
- Install a clean Python-side `subprocess.Popen` / `subprocess.run` interceptor inside the embedded runtime that routes calls back to Blood `VExec`:
  - **Python CLI invocations** (`[sys.executable, script, ...]`, `[repo/bin/*, ...]`, `[python3, -c, code]`): executed **in-process** in `~0.3 ms` with isolated `sys.argv`, `os.environ` snapshot, `cwd`, `stdin`/`stdout`/`stderr` buffers, and `SystemExit` returncode capture.
  - **`git` read/write invocations:** routed to native in-process git (`pkg/git` or fast libgit/bgit library) where safe, falling back cleanly on exotic flags.
  - **OS kernel-boundary calls** (`/usr/bin/sandbox-exec`, `bwrap`, explicit `execve`/signal tests): routed directly to Blood's `0.4 ms` native micro-child probes (`kernel_probe.blood`) where applicable, or real OS `posix_spawn` when testing true binary boundaries.
- Add explicit opt-out allowlist for commands that genuinely require a real child PID (e.g. `os.fork()` / `setsid()` daemon detachment tests).

### 1.4 APFS `clonefile` / Linux `FICLONE` Fixture Pool (`cow_fixture.blood`)
- Pre-bake one golden isolated `$HOME` + initialized git repo template per run; hand every test a `0.5 ms` CoW clone instead of running `git init` + bootstrap hundreds of times.

### 1.5 Slice 1 Verification & Exit Gate
- `btest run --repo <TARGET> --verify-parity` runs a 50-module batch -> 300-module batch -> full 1,269-module suite side-by-side against stock `python3`:
  - **`0` false greens** across the entire suite.
  - **Mutation test:** inject 20–50 deliberate defects (broken guard, leaked signal, wrong exit code, failing assertion) -> `btest` catches **100%**.
  - Record exact wall time, CPU seconds, peak RSS, and subprocess spawn count (`0` `python3` spawns!) in `BENCHMARKS.md`.
- Build & test on Linux `x86_64` as well (adding `clone(CLONE_NEWUSER|CLONE_NEWNS)` / `bwrap` native micro-probe in `shim.c`).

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
- Within `~200–500 ms` of a file save, incrementally recompiles changed functions, runs affected tests at ~0.5% CPU, and caches exact-tree-hash verification receipts — turning `parent-run` / light-gate calls into **`0 ms` cache hits** (or immediate failure capsules before commit).
