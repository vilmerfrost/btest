# btest Status

- **Toolchain:** Blood `0.0.23` (`#d1b78d0b`)
- **Binary size:** `640 KB` release native Apple Silicon (`arm64`) binary
- **Unit tests:** `5/5` passing (`blood check` + `blood test` green)

## Milestones

| Milestone | Status | Notes |
|---|---|---|
| Repo bootstrap & 3-stage architecture | Done | Standalone Blood repo + `DESIGN.md` / `BENCHMARKS.md` |
| **Slice 0:** Native Blood discovery + read-only `verify-parity` + Darwin Seatbelt micro-probe + APFS `clonefile` + `sigaction` | **Done** | **100% module parity** on 1,269-module / 17,041-test suite (`darwin` & `linux`), `84 ms` warm scan, **3.4x** faster native Darwin Seatbelt probes (0 `python3` spawned), **0.46 ms** APFS CoW clones |
| **Slice 1A (Mac-Only Gate in Blood):** Persistent Seatbelt micro-child pool (`~20 µs/probe`) + per-unit AST skip cache + embedded `libpython` + `VExec` + APFS `clonefile` fixtures | Next | Target: entire `darwin` gate in `~3–8 s` cold / `<1 s` incremental, `~150–250 MB` RAM, `0` false greens |
| **Slice 1B (Full Suite & Linux Parity):** Expand to all 1,269+ portable modules on macOS + Linux `x86_64` (`bwrap`/namespace micro-probes + `FICLONE` + `blood test` passthrough) | Planned | Target: zero `python3` subprocesses, `0` false greens |
| **Slice 2 (Stage 2):** `bpy` pure-Blood `.pyc` bytecode VM (`MemFs` + `bsqlite`) | Planned | Transparent fallback to Stage 1 for C extensions |
| **Slice 3 (Stage 3):** `bpy-aot` + `--chaos` deterministic prover + watch-mode live gate | Planned | Target: `~1–2 s` cold / `0 ms` warm |
