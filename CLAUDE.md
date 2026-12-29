# CLAUDE.md — `btest`

1. **Rule #1 (`blood guide` first):** Run `blood guide`, `blood guide std`, `blood guide packages`, `blood guide ffi`, `blood guide list`, `blood show <symbol>`, and `blood map --hotspots` BEFORE writing Blood code. Never guess Rust or Zig syntax.
2. **Read repo conventions:** Follow [AGENTS.md](AGENTS.md) and `../bloodtools/skills/blood-engineering/SKILL.md`.
3. **Dogfood local `bloodtools` on `PATH`:** Actively use `bbrain` (run `bbrain index` first), `bcomp run -- ...` (compresses by default even in non-TTY shells; `--raw`/`--verbatim` for raw), `bsynth scan --repo . --json`, `bdiff-live`, and `bloodtools doctor` during development.
4. **Blood `0.0.26` laws:** Keep new or edited functions `<= 450` lines with minimal `needs` (convention; only `btest`'s torture suite checks it mechanically, at `<= 500` lines for `fn`/`pub fn` in its own top-level files); keep `provide { std.sys.Host }` in `main.blood` and tests only.
5. **`btest` specifics (`1.5.2`):** Unknown or repeated flags and missing modules exit `2` and are named (`btest COMMAND --help` lists the flags; the tables are in `cli.blood`); `BTEST_OFF=1` falls back to stock runners (`run` -> `python3`, `pytest` -> stock `pytest`, `selftests` -> stock `bash`, with inherited output and exit status, or `78` for missing runners, `shard` and `canary`); use `--strict-blood` / `--no-fallback` to forbid fallback and `--flake-check` / `--flake-strict` / `--flake-only` for flake detection.
6. **Shipping gate:** Pass `blood check && blood lint && blood test` (`0` lint findings), `./btest torture-check --all` (`35/35`, from a binary named `btest`), and `./btest mutate-check` (`50/50`). Zero PII/private paths; never touch `logo/` or `LICENSE`.
7. Send modules together with `btest test_a test_b --jobs auto --compact` or use `btest run --changed-from main --jobs auto --compact`. The default uses available CPUs after load. Explicit names skip unrelated module reads unless cache dependencies require them. Keep `-k` and `-x` in reruns and stock confirmation, and bypass pass caching for both.

Torture #32 covers four-way cold starts and upgrades, concurrent shared WAL writes, fixture and dynamic import invalidation, cold `--changed-from` selection, progress events and cache pack pruning. Preserve normal exits 4 and 5. Only an explicit comparison with no affected candidates may return 0 for an empty selection.

Torture #33 covers interpreter selection (`--python` > `BTEST_PYTHON` > `.venv` > `$VIRTUAL_ENV` > `python3`), stock confirmation of red files in `auto`, pytest `config`/`session` state, and pgvector, roles, row security and `psycopg` over TCP.

Torture #34 (`torture_cli.blood`) covers the contract for agents: every requested module runs by default, a missing module or an unknown, repeated or incomplete flag exits 2 and is named, every command has help, `(from cache)` is shown, red output is short but names every test, `rerun:` keeps every flag, and `ctypes` files fall back to `embed` with a notice. Details: [AGENTS.md](AGENTS.md).

Torture #35 (`torture_selection.blood`) checks the 120-test split, a defect in shard three, mixed results, shared setup, keyword expressions, cache isolation and parallel fail-fast. Keep one result per module. Only independent `unittest` methods may split. Use `--jobs 1` for order-dependent tests.
