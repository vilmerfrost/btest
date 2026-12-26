# btest Status

- **Toolchain:** Blood `0.0.23` (`#d1b78d0b`) + `bsqlite 0.1.0`
- **Unit tests:** `8/8` passing (`blood check` + `blood test` green)
- **Mutation suite:** `25/25` deliberate defects caught, `5/5` controls passing, **0 false greens**, **0 `python3` spawns** (`btest mutate-check`)

## Milestones

| Milestone | Status | Notes |
|---|---|---|
| Repo bootstrap & 3-stage architecture | Done | Standalone Blood repo + `DESIGN.md` / `BENCHMARKS.md` / `PLAN.md` |
| **Slice 0:** Native Blood discovery + read-only `verify-parity` + Darwin Seatbelt micro-probe + APFS `clonefile` + `sigaction` | **Done** | **100% module parity** on 1,269-module suite (`darwin` & `linux`), **3.4x** faster native Darwin Seatbelt probes (0 `python3` spawned), **0.46 ms** APFS CoW clones |
| **Slice 1 (Stage 1 Core):** Parallel discovery (`20.3 ms` on 10 cores) + `bsqlite` transitive import skip cache (`graph.blood`) + dynamic `dlopen` embedded `libpython` (`shim.c` + `py_embed.blood`) + thread-safe `VExec` in-process subprocess router (`vexec.blood`) + APFS/Linux CoW `FixturePool` (`cow_fixture.blood`) + `btest run --verify-parity` + `btest mutate-check` + `BTEST_OFF=1` | **Done (100% parity)** | **432/432** real tests verified against stock `python3` with **0 false greens, 0 false reds**; **25/25** mutations caught; **1.4x** cold / **42x** warm on CLI-heavy module (`93.7 ms`, `21 MB` RSS, `libpython` skipped on warm hits) |
| **Slice 1.6 (Cold Speedup):** Multi-core module execution + `-I` `VExec` + in-process `pkg/git` routing + Linux `x86_64` verification | Next | Cut multi-module cold wall time from 1-core serial to 10x–30x speedup |
| **Slice 2 (Stage 2):** `bpy` pure-Blood `.pyc` bytecode VM (`MemFs` + `bsqlite`) | Planned | Transparent fallback to Stage 1 for C extensions |
| **Slice 3 (Stage 3):** `bpy-aot` + `--chaos` deterministic prover + watch-mode live gate | Planned | Target: `~1–2 s` cold / `0 ms` warm |
