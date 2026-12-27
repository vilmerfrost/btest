<picture>
  <source media="(prefers-color-scheme: dark)" srcset="logo/wordmark-dark.svg">
  <img src="logo/wordmark-light.svg" alt="btest" height="56">
</picture>

btest runs Python and Blood test suites in a single native [Blood](https://blood-lang.org) binary without spawning child `python3` processes, keeping real OS kernel probes (macOS Seatbelt, Linux namespaces/`bwrap`, `sigaction`) and copy-on-write fixtures intact. Set `BTEST_OFF=1` to fall back to stock `python3` at any time.

All execution stages (Stages 1–3 + Stage 4A/4B/4C) are live in Blood `0.0.25` (`0` lint findings, `56/56` Blood tests, `50/50` mutation detection, `21/21` adversarial torture checks):

- **Stage 1 (`--engine embed`):** Single embedded `libpython` with `VExec` in-process subprocess virtualization, persistent macOS Seatbelt micro-child pool (`~17–75 µs/probe`), APFS `clonefile` / Linux reflink CoW fixtures, parallel AST discovery, transitive `bsqlite` skip cache, and native `--blood-pkg` passthrough. Verified at **100% parity across 1,271 real modules (`22,494` test/subtest outcomes)** with **0 false greens, 0 false reds** and **3.8x** aggregate cold speedup (**141.6x** warm).
- **Stage 2 (`--engine bpy`, default via `--engine auto`):** Pure-Blood Python `.py` compiler, CPython `.pyc` `marshal` v4 decoder, zero-GC bytecode VM, and Blood-native stdlib (`unittest`/`mock`, `json`, `re`->`regex`, `sqlite3`->`bsqlite`, `os`/`pathlib`/`tempfile`/`io`, `hashlib`/`base64`/`collections`/`itertools`/`functools`/`dataclasses`/`datetime`). Runs pure-Python suites with **`libpython_loaded=false`**, `0` `python3` spawns, and **`9–10 MB` RSS** (`3.1x` batch / up to `8.1x` per-module speedup), falling back transparently to Stage 1 only on C extensions.
- **Stage 3 (`--engine aot` + `--chaos` / `--replay` + `btest watch`):**
  - **`bpy-aot` (`--engine aot`):** Lowers eligible pure-Python `unittest` suites directly from Python AST -> Blood source -> cached native ARM64/x86_64 binaries (`<cache-dir>/aot/<sha256>/`), running compute-heavy suites in **`2.8–11.7 ms`** at **`7–8 MB` RSS** (**`13.4x–31.3x`** faster than stock `python3`, **`233.3x`** faster than `bpy`) with clean fallback and **0 false greens**.
  - **Deterministic Multiverse Chaos Prover (`--chaos --chaos-runs N --replay 0x...`):** Virtual clock (`DetClock`: `time.sleep(5.0)` runs in **`0.17–0.25 ms`** wall time) + crash-injectable in-memory CoW filesystem (`CrashFs`) with automatic counterexample shrinking and 1-command deterministic `--replay`. Catches non-atomic Python state writers that pass `100%` under stock `python3`, while hardened temp+`flush`+`os.fsync`+`os.replace` Python survives **`1,000/1,000` chaos futures in `26–27 ms` (`0` violations)**.
  - **Speculative Live Gate (`btest watch`):** Uses Blood `pkg/watch` (macOS FSEvents / Linux `inotify`) at **`16–17 MB` RSS** to re-run ONLY transitively affected modules in **`22.6–27.1 ms`** on save, write atomic `watch_status.json`, and populate `btest-cache.sqlite` so subsequent `btest run` calls get an instant **`0.0 ms` exec** warm cache hit.
- **Stage 4A (E2B-Native `btest` + Pure-Blood `pytest` Engine + Pure-Blood Postgres Wire v3 `bpy_pg`):**
  - **E2B-Native Cloud Runner (`btest shard`, `btest cache pack|unpack|merge`, `btest doctor --e2b`):** Deterministic LPT balanced sharding (`GATE_SHARD=i/n`, `PARENT_GATE_UNITS`, `--timings`, **0 gaps, 0 duplicates**); SHA-256-sealed portable zero-host-path warm cache packs (`btest-cache.pack`, **`2,958 B`**) that wake up brand-new ephemeral sandboxes at **`0.00 ms` exec** while invalidating on any `.py`/`.sql`/`.json`/`.toml`/platform mutation and rejecting 1-byte tampering; cgroup v2/v1 vCPU & RAM auto-sizing with **`11.5 ms` / `2.7 MB` RSS** `btest doctor --e2b`.
  - **Pure-Blood `pytest` Engine (`btest pytest`):** Runs `pytest`-style suites (`conftest.py` hierarchies, `function`/`module`/`session` `@pytest.fixture` with `yield` teardown, `tmp_path`, `monkeypatch`, `capsys`, `caplog`, `@pytest.mark.parametrize`/`skip`/`skipif`/`xfail`/`asyncio`, `pytest.raises(match=...)`, `pytest.approx`, `async def`/`await`, `dotenv`) natively in pure Blood (**`libpython_loaded=false`**, **`8 MB` RSS**, **`15/15` defects caught**, **`47/47` parity** on real read-only `pytest` unit modules, up to **`10.9x`** cold / **`27.0x`** warm speedup vs stock `pytest`).
  - **Pure-Blood Postgres Wire v3 Client (`bpy_pg.blood`) + `--pg-pool`:** Implements Postgres Wire v3 (`StartupMessage`, RFC 5802 `SCRAM-SHA-256`, `MD5`, `Cleartext`, Simple & Extended Query `Parse`/`Bind`/`Describe`/`Execute`/`Sync`, `dict_row`, SQLSTATE error classes) directly over `std.sys.Net` backing `import psycopg`, plus `--pg-pool` fast `CREATE DATABASE ... TEMPLATE ...` / `DROP DATABASE` isolation and `.sql` migration cache invalidation at **`7 MB` RSS** (`libpython_loaded=false`, `0` `python3` spawns).
- **Stage 4B (Pure-Blood `selftests` Runner + Linux `bwrap_pool` + Pure-Blood `canary` Orchestrator):**
  - **Pure-Blood `selftests` Runner (`btest selftests`):** Multi-core atomic work-stealing Blood runner replacing Bash 3.2 FIFO loops (`132` real read-only `selftest-*` units discovered in **`7.46 ms` / `4.05 MB` RSS**, **`315.4x`** faster than Bash `--units`). Honors `# platform: darwin|linux`, `# ALONE`, `# QUIET`, `selftests.order`, `PARENT_GATE_UNITS`, `SELFTEST_EXCLUDE`, `SELFTEST_JOBS`, `SELFTEST_FAIL_FAST=1`, and `GATE_FIRST_SELFTESTS`; isolates per-unit `HOME`/`TMPDIR`/`GUARD_DENIAL_LOG` with APFS `clonefile` CoW; runs pure-Python & polyglot selftests in pure-Blood `bpy` (`libpython_loaded=false`) with direct OS execution for Bash scripts; and skips unchanged units via `bsqlite` in **`0.00 ms` exec** (`21.8x` warm).
  - **Linux `bwrap_pool` (`bwrap_pool.blood` + `shim.c`):** Canonical `BwrapPlan` mount-plan representation with deterministic SHA-256 keying (`plan_key_sha256`), overlapping-prefix separation (`/tmp/wt` vs `/tmp/wt2`), RO vs RW key separation, symlink escape rejection (`RC_SYMLINK_ESCAPE`), and persistent `fork`-before-`unshare(CLONE_NEWUSER|CLONE_NEWNS)` micro-workers on Linux (with live 1:1 `/usr/bin/bwrap` parity and clean Darwin-safe `RC_NON_LINUX` on macOS).
  - **Pure-Blood `btest canary` Orchestrator (`canary.blood`):** Native Blood 8-part canary driver (`links`, `fence`, `shellcheck`, `units`, `host-truth`, `candidate-smoke`, `compose`, `self-probe`; `canary --list` in **`3.78 ms` / `2.75 MB` RSS**) with strict `PARALLEL` -> `SERIAL` -> `QUIET` solo scheduling, pure-Blood `bpy` execution for `host-truth`, direct OS-tool invocation (`shellcheck`, `systemd-analyze`, `/usr/bin/bwrap`), and per-part `bsqlite` caching (**`0.00 ms` exec** warm, 1-file edit invalidates only the affected part).
- **Stage 4C (Real-Docker 269-Module Pure-Blood `bpy` + `bpy_pg` Expansion & Linux AppArmor/AOT Hardening):**
  - **`PYTHONPATH` + `src/`-Layout Auto-Discovery & Expanded `bpy_pg` (`psycopg` Wire v3):** Auto-discovers `<project-root>/src` via `pyproject.toml`, honors `PYTHONPATH`, adds full `psycopg.errors.*` SQLSTATE hierarchy (`CheckViolation`, `NotNullViolation`, `ForeignKeyViolation`, `InsufficientPrivilege`, `DeadlockDetected`, `SerializationFailure`, `LockNotAvailable`, etc.), `psycopg.adapt`, `psycopg.pq`, `conn.transaction()` savepoints, `psycopg.sql.join`/`Composed`, named `%(key)s` dict params, Postgres array/UUID OID decoding, `schema_migrations` seeding + `--pg-template-name` / `--pg-init-sql`, 128-bit `BigInt` hex masks (`0xFFFFFFFFFFFFFFFF`), and automatic `.so` C-extension fallback. Verified live against disposable Docker `pgvector:pg17` (120+ SQL migrations applied natively in pure Blood, **`16/269`** green modules / **`83`** green-module tests / **`379`** total passing tests with `libpython_loaded=false`, **`14.03 ms`** warm / **`246.4x`** on 13-module DB+non-DB batch, **`47/47`** exact 1:1 stock `pytest` parity on 8 real DB + non-DB modules).
  - **Linux `x86_64` AppArmor & Non-Interactive AOT Hardening:** `bwrap_pool` falls back to persistent `/usr/bin/bwrap` micro-workers on Ubuntu 24.04 AppArmor (`apparmor_restrict_unprivileged_userns=1`), and `bpy_aot` resolves `blood` across `BTEST_BLOOD_BIN`, `PATH`, `$HOME/.local/bin/blood`, and `$HOME/.blood/blood`.

## Slice 0 -> Stage 4C highlights

Measured on Apple Silicon macOS (Blood `0.0.23`–`0.0.25` release builds) against real Python repositories (strictly read-only) plus compute, chaos, E2B warm-cache, `pytest`, and Postgres Wire v3 benchmarks. Shorter bars are better. Each panel uses its own scale.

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
- **E2B-native runner, pure-Blood `pytest` & Postgres Wire v3:** `btest doctor --e2b` runs in **11.5 ms** at **2.7 MB** RSS (`libpython_loaded=false`); portable SHA-256 shard packs (`2,958 B`, 0 host paths) wake fresh ephemeral VMs at **0.00 ms exec**; pure-Blood `btest pytest` + `bpy_pg` (`SCRAM-SHA-256`, Extended Query, `--pg-pool`) runs at **7–8 MB** RSS with **0** `python3` spawns and **10.9x** single-module / **27.0x** warm speedup on real `pytest` modules.
- **Pure-Blood `selftests`, Linux `bwrap_pool` & `canary`:** Read-only `132`-unit `selftests --units` discovery finishes in **7.46 ms** at **4.05 MB** RSS (**315.4x** faster than Bash); warm `bsqlite` hits execute in **0.00 ms** for both `selftests` (**21.8x**) and 8-part `canary` (**11.3x**) with `libpython_loaded=false` and `BTEST_OFF=1` `0`-exec bypass verified across all 4 Stage 4 subcommands.
- **Zero false greens:** `1,271/1,271` monorepo modules (`22,494` outcomes), `47/47` real DB + non-DB `pytest` parity on Docker `pgvector:pg17`, `50/50` `mutate-check`, and `21/21` `torture-check --all` (Stages 1–3 + Stage 4A/4B/4C). [All measurements](BENCHMARKS.md)

## Build & Verify

```sh
blood check && blood lint && blood test   # needs Blood 0.0.25 and a C compiler for shim.c
blood build --release -o btest            # builds the native release binary
./btest doctor --e2b                      # <20 ms E2B / container cgroup & pure-Blood readiness check
./btest mutate-check                      # 50/50 mutation gauntlet (0 false greens)
./btest torture-check --all               # 21/21 adversarial Stage 1-4C torture suite
```

Run `btest --help` to list subcommands (`run`, `pytest`, `shard`, `selftests`, `canary`, `cache`, `doctor`, `watch`, `discover`, `graph`, `verify-parity`, `mutate-check`, `torture-check`, `probe-darwin`, `sandbox-pool-bench`, `clone-bench`, `sig-check`).

[Architecture](DESIGN.md) · [Plan](PLAN.md) · [Status](STATUS.md) · [Benchmarks](BENCHMARKS.md)

## License

[MIT](LICENSE).
