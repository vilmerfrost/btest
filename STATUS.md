# btest Status

- **Toolchain:** Blood `0.0.23` (`#d1b78d0b`)
- **Primary dev host:** macOS Apple Silicon (`arm64`), cross-target Linux `x86_64`

## Milestones

| Milestone | Status | Notes |
|---|---|---|
| Repo bootstrap & architecture | Done | Standalone Blood package initialized (`blood check` + `blood test` green) |
| **Slice 0:** Parallel AST discovery (`<50 ms`) + native Blood Darwin Seatbelt micro-probe | Next | Target: 100% discovery parity & 100% `EPERM`/`0` parity at >20x speed |
| **Slice 1 (Stage 1):** Embedded `libpython` + `VExec` + `clonefile` + AST skip cache | Planned | Target: zero `python3` subprocesses, 0 false greens |
| **Slice 2 (Stage 2):** `bpy` pure-Blood `.pyc` bytecode VM (`MemFs` + `bsqlite`) | Planned | Transparent fallback to Stage 1 for C extensions |
| **Slice 3 (Stage 3):** `bpy-aot` + `--chaos` deterministic prover + watch-mode live gate | Planned | Target: `~1–2 s` cold / `0 ms` warm |
