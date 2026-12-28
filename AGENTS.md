# AGENTS.md — `btest`

## Rule #1 — ALWAYS Run `blood guide` First
Before writing or editing Blood code, run:
- `blood guide` (core syntax, 5 laws, workflow)
- `blood guide std` (typed stdlib signatures)
- `blood guide packages`, `blood guide ffi`, `blood guide list` (all 16 compiler topics)
- `blood show <symbol>` and `blood map --hotspots` (inside this package) to inspect signatures and oversized functions before editing

Never guess Rust, Zig, or Go syntax.

## Engineering Skill
Read `../bloodtools/skills/blood-engineering/SKILL.md` (or [bloodtools.bloodpkgs.org/docs/](https://bloodtools.bloodpkgs.org/docs/)) for the full Blood `0.0.25` engineering laws and shipping gate.

## Blood `0.0.25` Hard Laws
- Keep new or edited functions `<= 450` lines with minimal `needs` (convention; only `btest`'s torture suite checks it mechanically, at `<= 500` lines for `fn`/`pub fn` in its own top-level files; prevents cold `--release` OOM).
- Keep `provide { std.sys.Host }` strictly in `main.blood` and `test` blocks — never inside exported library functions.
- Run `blood check && blood lint && blood test` (`0` lint findings) after edits (both auto-sync disk).

## Dogfood Local `bloodtools` (Already on `PATH`)
- `bbrain index --db /tmp/btest.bbrain.db --repo . --json` then `bbrain query --db /tmp/btest.bbrain.db "<symbol or concept>" --json` for `< 5 ms` navigation (`bbrain` expands `~/` via `$HOME` and auto-creates parent directories)
- `bcomp run -- blood test` to compress verbose test/build output without dropping errors (compresses by default even in non-TTY agent shells; use `--raw` / `--verbatim` for raw output; `--boundary tool-result` still supported)
- `bcomp pack --repo . --task "<short task>" --json` (supports `.blood`, `.c`, `.h`, `.cpp`, `.vue`, `.bicep`, etc.)
- `bsynth scan --repo . --json` for `< 100 ms` race/lock/crash hazard checks before commit
- `bdiff-live claim-check --files <paths> --repo . --json` when checking parallel worktrees
- `bloodtools doctor` to verify toolchain and installed suite health

## Repo-Specific Notes (`btest`)
- **Key commands:**
  - `btest run --repo .`
  - `btest run --blood-pkg .`
  - `btest pytest tests/ --pg-pool --jobs 8 --compact`
  - `btest watch --repo . --once --json`
  - `btest doctor --e2b`
- **Interpreter:** `--python` > `BTEST_PYTHON` > repo `.venv` > cwd `.venv` > `$VIRTUAL_ENV` > `python3`, resolved once in `python_env.blood` and handed on as `BTEST_PYTHON`. Never resolve the symlink of a venv's `python`: that leaves the venv.
- **Red results in `auto`:** with pytest in the venv, `stock_pytest.blood` runs red files again and its result counts. `--engine bpy|bpython` and `--strict-blood` stay pure.
- **Unsupported pytest or psycopg features:** return `VmErr.Unsupported` with a reason. Do not ignore a hook, option or argument that can change a result.
- **Postgres files:** `bpy_pg.blood` (wire client, pool, loopback server), `bpy_psycopg.blood` (the `psycopg` API), `pg_errors.blood` (SQLSTATE names), `pg_sim*.blood` (the loopback server's SQL, roles, pgvector and row security). Compare simulator changes with a real PostgreSQL before you trust them.
- **Flag hygiene:** Unknown flags are silently ignored — always verify flag spelling against `btest --help`.
- **Kill switch (`BTEST_OFF=1`):** Falls back to stock runners (`run` -> `python3`, `pytest` -> stock `pytest`, `selftests` -> stock `bash`) with inherited output and the real exit status. Missing runners, `shard` and `canary` exit `78`.
- **Strict Blood & flake radar:** Use `--strict-blood` / `--no-fallback` to forbid engine fallback and `--flake-check` / `--flake-strict` / `--flake-only` for parallel-flake detection.
- **Mechanical size & torture gates:** Keep top-level `fn`/`pub fn` `<= 450` lines (torture check `#27` mechanically enforces `<= 500` lines for top-level `fn`/`pub fn`). Run `./btest torture-check --all` (`33/33`, from a binary named `btest`) and `./btest mutate-check` (`50/50`) after behavioral changes.
- Never touch `logo/` or `LICENSE`. Stay 100% public-repo safe: zero personal local paths, private IPs, private client/repo names, or secrets.

Torture #32 covers four-way cold starts and upgrades, concurrent shared WAL writes, fixture and dynamic import invalidation, cold `--changed-from` selection, progress events and cache pack pruning. Preserve normal exits 4 and 5. Only an explicit comparison with no affected candidates may return 0 for an empty selection.

Torture #33 (`torture_venv_pg.blood`) covers `.venv` detection, `--python`, the cache per environment, stock confirmation of a red file, attributes on `config` and `session`, conftest end hooks, pgvector order and values, settings, roles, row security and `psycopg` over TCP. Each part has a defect that must stay red.
