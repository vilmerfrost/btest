# CLAUDE.md — `btest`

1. **Rule #1 (`blood guide` first):** Run `blood guide`, `blood guide std`, `blood guide packages`, `blood guide ffi`, `blood guide list`, `blood show <symbol>`, and `blood map --hotspots` BEFORE writing Blood code. Never guess Rust or Zig syntax.
2. **Read repo conventions:** Follow [AGENTS.md](AGENTS.md) and `../bloodtools/skills/blood-engineering/SKILL.md`.
3. **Dogfood local `bloodtools` on `PATH`:** Actively use `bbrain` (run `bbrain index` first), `bcomp run -- ...` (compresses by default even in non-TTY shells; `--raw`/`--verbatim` for raw), `bsynth scan --repo . --json`, `bdiff-live`, and `bloodtools doctor` during development.
4. **Blood `0.0.25` laws:** Keep new or edited functions `<= 450` lines with minimal `needs` (convention; only `btest`'s torture suite checks it mechanically, at `<= 500` lines for `fn`/`pub fn` in its own top-level files); keep `provide { std.sys.Host }` in `main.blood` and tests only.
5. **`btest` specifics:** Unknown flags are silently ignored (verify against `btest --help`); `BTEST_OFF=1` falls back to stock runners (`run` -> `python3`, `pytest` -> stock `pytest`, `selftests` -> stock `bash`, exiting `78` if unavailable — never silent `0`); use `--strict-blood` / `--no-fallback` to forbid fallback and `--flake-check` / `--flake-strict` / `--flake-only` for flake detection.
6. **Shipping gate:** Pass `blood check && blood lint && blood test` (`0` lint findings), `./btest torture-check --all` (`30/30`), and `./btest mutate-check` (`50/50`). Zero PII/private paths; never touch `logo/` or `LICENSE`.
