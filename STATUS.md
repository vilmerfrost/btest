# btest Status

- **Toolchain:** Blood `0.0.23` (`#d1b78d0b`) + `bsqlite 0.1.0`
- **Unit tests:** `18/18` passing (`blood check` + `blood test` green, including all 4 adversarial torture unit tests)
- **Mutation suite:** `27/27` deliberate defects caught (including Seatbelt `.sb` loosening & `-I` isolated mode), `7/7` controls passing, **0 false greens**, `16` `VExec` in-proc, `6` `sandbox_pool` hits, **0 `python3` spawns** (`btest mutate-check`)
- **Adversarial torture suite (`btest torture-check`):** `4/4` PASS — **0** order-dependent state-bleed flips across 12 orders (`96` runs), **0** Seatbelt pool leaks (fork-before-sandbox, prefix `wt`/`wt2`, APFS firmlink, `execve`, symlink + `O_NOFOLLOW` 1:1 parity), **0** stale `bsqlite` passes on `.json`/`.toml`/`.sh`/`.sql` mutations (`0` `.py` edits) & env/toggle flips, **0** POSIX `fcntl.lockf`/`flock`/`F_SETLK` FD collisions (`1:1` with stock `python3`)
- **Full Mac-only gate parity:** `85/85` Mac-only modules (`666/666` tests) verified via `--darwin-only --verify-parity` -> **0 false greens, 0 false reds**, **3.3x** cold speedup (`283.6 s` vs `941.0 s` stock `python3`), `352` `sandbox_pool` hits, `113` `VExec` in-proc calls

## Milestones

| Milestone | Status | Notes |
|---|---|---|
| Repo bootstrap & 3-stage architecture | Done | Standalone Blood repo + `DESIGN.md` / `BENCHMARKS.md` / `PLAN.md` |
| **Slice 0:** Native Blood discovery + read-only `verify-parity` + Darwin Seatbelt micro-probe + APFS `clonefile` + `sigaction` | **Done** | **100% module parity** on 1,269-module suite (`darwin` & `linux`), **3.4x** faster native Darwin Seatbelt probes (0 `python3` spawned), **0.46 ms** APFS CoW clones |
| **Slice 1A (Mac-Only Gate in Blood):** Persistent Seatbelt pool (`sandbox_pool.blood`) wired into `VExec` + `-I` isolated mode + multi-core `--jobs N` dynamic work-stealing (`btest _worker`) + `--darwin-only` / `--include-selftests` + Seatbelt `.sb` loosening mutation check + `bsqlite` skip cache + CoW `FixturePool` | **Done (100% parity)** | **666/666** Mac-only tests (`85` modules) + Seatbelt selftest verified against stock `python3` with **0 false greens, 0 false reds**; **27/27** mutations caught; **3.3x** cold speedup on full Mac-only gate (**3.5x–6.1x** on Seatbelt-heavy suites, **9x–42x** warm with `libpython` skipped) |
| **Slice 1B (Full Suite & Linux Parity):** Adversarial torture suite + 1,269-module portable parity + Linux `x86_64` verification + native `blood test` passthrough | Next | Zero state bleed, zero Seatbelt pool leak, zero stale cache pass, zero POSIX lock hazard |
| **Slice 2 (Stage 2):** `bpy` pure-Blood `.pyc` bytecode VM (`MemFs` + `bsqlite`) | Planned | Transparent fallback to Stage 1 for C extensions |
| **Slice 3 (Stage 3):** `bpy-aot` + `--chaos` deterministic prover + watch-mode live gate | Planned | Target: `~1–2 s` cold / `0 ms` warm |
