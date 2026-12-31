# AGENTS.md — `btest`

## Rule #1 — ALWAYS Run `blood guide` First
Before writing or editing Blood code, run:
- `blood guide` (core syntax, 5 laws, workflow)
- `blood guide std` (typed stdlib signatures)
- `blood guide packages`, `blood guide ffi`, `blood guide list` (all 16 compiler topics)
- `blood show <symbol>` and `blood map --hotspots` (inside this package) to inspect signatures and oversized functions before editing

Never guess Rust, Zig, or Go syntax.

## Engineering Skill
Read `../bloodtools/skills/blood-engineering/SKILL.md` (or [bloodtools.bloodpkgs.org/docs/](https://bloodtools.bloodpkgs.org/docs/)) for the full Blood `0.0.28` engineering laws and shipping gate.

## Blood `0.0.28` Hard Laws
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
- **Version:** `btest 2.0.0`. Keep `BTEST_VERSION` in `cli.blood` equal to `package.blood`. It is part of the cache key, so raise it when an engine can judge a test differently.
- **Key commands:**
  - `btest test_a test_b --jobs auto --compact` (send all modules in one call, never loop per module)
  - `btest run --changed-from main --jobs auto --compact`
  - `btest pytest tests/ -k "login and not slow" -x`
  - `btest run --lf --compact` after a red run, `btest run --bisect-order` when a test is red only in the suite
  - `btest affected --changed-from main --explain` (which tests a change needs, and why)
  - `btest pytest tests/ --postgres auto` (disposable PostgreSQL), `btest pg compare` (simulator against the real server)
  - `btest run --boat --compact` (Linux; one sandbox per shard)
  - `btest run --repo .`
  - `btest run --blood-pkg .`
  - `btest pytest tests/ --pg-pool --jobs 8 --compact`
  - `btest watch --repo . --once --json`
  - `btest doctor --e2b`
- **Interpreter:** `--python` > `BTEST_PYTHON` > repo `.venv` > cwd `.venv` > `$VIRTUAL_ENV` > `python3`, resolved once in `python_env.blood` and handed on as `BTEST_PYTHON`. Never resolve the symlink of a venv's `python`: that leaves the venv.
- **Red results in `auto`:** `run` confirms red VM modules in `embed` and replays the full sequence in ordered mode. With pytest in the venv, `stock_pytest.blood` repeats the entire ordered sequence or just the red files in an isolated run and its result counts. `--engine bpy|bpython` and `--strict-blood` stay pure.
- **Unsupported pytest or psycopg features:** return `VmErr.Unsupported` with a reason. Do not ignore a hook, option or argument that can change a result.
- **Postgres files:** `bpy_pg.blood` (wire client, pool, loopback server), `bpy_psycopg.blood` (the `psycopg` API), `pg_errors.blood` (SQLSTATE names), `pg_sim*.blood` (the loopback server's SQL, roles, pgvector and row security). After a simulator change run `btest pg compare`, which must report no difference, and add the case to `PG_CORPUS` in `pg_command.blood`.
- **Flag hygiene:** Unknown, repeated or incomplete flags, invalid `--repo` and `--blood-pkg` targets and missing modules exit `2` and are named. Keep exit `4` for missing pytest paths. Explicit modules disable automatic Blood package selection and conflict with `--blood-pkg`. The flag tables in `cli.blood` drive both `--help` and the check: add a new flag there first, or it is refused.
- **Supervision:** Child tests inherit `BTEST_ACTIVE_REPO` (canonical path) and incremented `BTEST_DEPTH`. Test commands refuse a return to any canonical ancestor (including A → B → A) or inherited depth 3 or higher with exit 76 before setup. `BTEST_ANCESTORS` holds hashes of earlier roots. `--allow-nested-self` permits one invocation. Keep internal workers at the same depth. `--module-timeout SECS` defaults to 120 and accepts whole seconds from 1 through 86400. Keep timeouts red and kill the process group. `--compact` and `--summary-only` report live progress and RSS every 15 seconds on stderr. `status --json` reads the latest sample. `--timeout 2m` bounds the run and exits 124. `BTEST_OFF=1` keeps the recursion check and drops the runner flags.
   For `run` and `pytest`, `--slowest N` (1..100) lists executed modules by descending duration on stderr after the summary, with seconds and engine. Skip cache hits. With this flag, `--json` uses a `slowest` array before compact filtering. Keep the single name in `--ledger` and default JSON. Torture #46 checks both commands and stock flag stripping.
- **Output contract:** `ran X of Y requested modules` and `tests: pass=N  fail=N  error=N  skip=N` stay as they are; other tools parse them. `--compact` adds `  elapsed=S.SSs  engine=NAME` as a line of its own, after them. Failure text goes to stderr.
- **File writes in `bpy`:** use `py_write_file` (`bpy_stdlib_io.blood`), not `std.sys.Fs.write`. The latter replaces the file, sets mode `0600` and flushes the disk; CPython does none of these.
- **Disposable servers (`pg_server.blood`, `boat.blood`):** a supervisor shell in its own session owns the server or the sandboxes and cleans up when its stdin ends. That also covers SIGKILL. Never move the cleanup into `btest` itself. Every process that `btest` starts gets `child_vars()`, because the DSN is in the scoped environment and not in the one of the OS.
- **`--boat` never guesses:** exit `0` needs a report of every shard, equal plans and matching totals. Anything else is exit `3`. `is_private_file` decides by name which files stay on this computer: extend it, never shorten it. No local variable goes to the sandbox.
- **Conflicts of flags:** `flag_conflict` in `cli.blood` holds them all. A new flag that changes order or selection belongs in `BISECT_EXCLUDES`, one that needs a local file or secret in `BOAT_EXCLUDES`.
- **Kill switch (`BTEST_OFF=1`):** Falls back to stock runners (`run` -> `python3`, `pytest` -> stock `pytest`, `selftests` -> stock `bash`) with inherited output and the real exit status. Missing runners, `shard` and `canary` exit `78`. It is read before any engine check. A flag that the stock runner lacks is dropped through the flag tables, never passed on.
- **Strict Blood & flake radar:** Use `--strict-blood` / `--no-fallback` to forbid engine fallback and `--flake-check` / `--flake-strict` / `--flake-only` for parallel-flake detection.
- **Mechanical size & torture gates:** Keep top-level `fn`/`pub fn` `<= 450` lines (torture check `#27` mechanically enforces `<= 500` lines for top-level `fn`/`pub fn`). Run `./btest torture-check --all` (`47/47`, from a binary named `btest`) and `./btest mutate-check` (`50/50`) after behavioral changes.
- Never touch `logo/` or `LICENSE`. Stay 100% public-repo safe: zero personal local paths, private IPs, private client/repo names, or secrets.

Torture #32 covers four-way cold starts and upgrades, concurrent shared WAL writes, fixture and dynamic import invalidation, cold `--changed-from` selection, progress events and cache pack pruning. Preserve normal exits 4 and 5. Only an explicit comparison with no affected candidates may return 0 for an empty selection.

Torture #33 (`torture_venv_pg.blood`) covers `.venv` detection, `--python`, the cache per environment, stock confirmation of a red file, attributes on `config` and `session`, conftest end hooks, pgvector order and values, settings, roles, row security and `psycopg` over TCP. Each part has a defect that must stay red.

Torture #34 (`torture_cli.blood`) checks nested runs through path aliases, depth, overrides, timeout reporting and descendant cleanup. It also covers the contract for agents: every requested module runs by default, a missing module or an unknown, repeated or incomplete flag exits 2 and is named, every command has help, `(from cache)` is shown, red output is short but names every test, `rerun:` keeps every flag, and `ctypes` files fall back to `embed` with a notice.

Torture #35 (`torture_selection.blood`) checks the 120-test split, a defect in shard three, mixed results, eleven files with shared state that must stay whole, keyword names and marks, modules that need their own process, symlinked tests and helpers, every import form, `BTEST_OFF=1` with `-k` and `-x`, cache isolation and parallel fail-fast. Keep one result per module. Only files that `shard_plan` proves independent may split: extend its allow list, never replace it with a list of known bad patterns.

`--jobs auto` is the load-aware default. Explicit counts bypass the load calculation. Keep the 500 MiB Python pool budget for explicit counts too. Direct module discovery must preserve platform exclusions for every spelling of a path (`canonical_module`), transitive cache keys and full comparison graphs. For `run` and `pytest`, `-k` and `-x` bypass the pass cache. Keep both in reruns and stock confirmation. A keyword matches inside one name (directory, file, class, test, mark or function attribute), as in pytest. `vexec.select_source()` (`_SELECT_SOURCE` in `vexec.blood`, shared by `embed_zygote.blood`) selects for `embed`, `keyword_names` in `bpy_pytest.blood` for `bpy`: change both together. Reject malformed expressions and duplicate fail-fast aliases with exit 2. A keyword selection with no tests exits 5.

Torture #36 (`torture_zygote.blood`) covers the warm CPython `os.fork()` zygote pool (`embed_zygote.blood`) and smart `--engine auto` routing (`engine.blood`): 16-module process isolation, Python and raw C `os._exit(0)` exiting 1, hostile modules (`KeyboardInterrupt`, own `BaseException`, `os.killpg`, a fork that outlives its test, 3 MB and binary output, a name that btest preloads), `-x` races, no process or scratch directory left after SIGINT, SIGTERM, SIGHUP or SIGKILL, speedup over cold spawns, and routing by code and not by comments or strings. Rules for this pool: nothing may block on `btest` or on the end of a result pipe; every task gets one answer, also a dropped one; no exception may leave the child branch of the fork.

Torture #37 (`torture_time_scale.blood`) covers `--time-scale 1..1000` (`time_scale.blood`): sleeps in a test and its Python child, 11 broken time tests that must stay red, the 1x pass for red, uncertain and missing modules, `-x`, the refusal with `--chaos`, VM clocks, the user's `sitecustomize.py`, a nested `btest`, cache isolation, flag checks and `BTEST_OFF=1`. A dilated green is final only when nothing in the test can tell the clocks apart: when you find another source of real time, add it to the `hazard` calls of the shim, never to an ignore list. The 1x pass uses the same engines as a normal run. `bpy` never waits: put every new clock of the VM on `vm_wall_ns` or `skipped_ns` in `bpy_chaos.blood`.

Torture #38 (`torture_v154.blood`, `shard_protocol.blood`) covers universal `--shard K/M`, repeatable `--timings` (JSON file or `*.json` directory ignoring `.gitkeep`, 3 JSON shapes, duplicate-key exit 2, `st_size` fallback when omitted, `20.0` selftest fallback), `--shard-skip` retry invariance (LPT on full list first; exit 2 on `pytest` or duplicate/unknown/wrong-shard/non-bare names), and `--shard-protocol <step>` exact SHA-256 plan digests, empty shards, `unit-done`, `LIVE-FAIL`, `root-parallel`, `[UTC] selftests PASS/FAIL`, and `memory-shard` lines across `run`, `selftests`, and `pytest`, plus the plan line of `shard`. It also checks names outside ASCII (`push_ascii_json` must write what Python's `json.dumps` writes), huge shard totals, weights that are not finite, `STEP` with spaces, repeated paths and selftest lines that appear while the run is live.

Torture #39 (`torture_v154.blood`, `embed_zygote.blood`) covers safe child `[sys.executable, script.py | -c]` zygote interception (`--child-zygote`, `BTEST_NO_CHILD_ZYGOTE=1` kill switch): `>= 3x` speedup on 60 child calls, real OS child PID/signal/timeout/exit-code/atexit parity, and all 6 mandatory bypass rules with `0` false greens. It runs about 60 programs both forked and started (`close_fds=False` forces a start) and compares bytes and exit codes; `vexec_inproc >= 40` proves that the fork was used. Rules for this code: `_cz_classify` sends everything that is not proven equal to the real `Popen`; `_cz_reset_process` goes back to the state saved in the first lines of the zygote, so nothing may run before those lines; a failed reset must `execve` the real interpreter, never exit; and keep every object of the parent alive in the child (`gc.freeze`, `_CZ_KEEP`), or its temporary directories are deleted.

Torture #40 (`torture_v154.blood`, `sharding.blood`, `vexec.blood`) covers opt-in `--split-tests` and `--split-threshold`: default auto-splitting stays unchanged, `setUpModule`/`tearDownModule` modules and `setUpClass`/`tearDownClass`/`addClassCleanup`/`_class_cleanups` classes stay whole while sibling fixture-free classes split across isolated OS processes, `rerun:` preserves `--split-tests`, and `BTEST_OFF=1` drops it cleanly. Red modules with shared class or module state must stay red, a test list that differs between processes is an error (`plan_sig`), and a split pass has its own cache key.

Torture #41 (`torture_v155.blood`, `discover.blood`, `agent_output.blood`, `main.blood`) covers nested `**/tests` discovery when no top-level `tests/` directory exists (skipping `.git`, `node_modules`, `.venv`, `target`, `dist`, `build`, `__pycache__`, and dot-dirs), clean exit `0` on empty repos for `graph` and `discover`, bounded default `btest graph --json` output (`--verbose` for full edges, `--module` filter), and bounded non-verbose huge failure tracebacks/JSON details while preserving the full output contract.

Torture #42 (`torture_v156.blood`) checks literal dotted and hyphenated Python paths, sibling imports, `--python` before the path, selection, cache invalidation, reruns and stock fallback. Keep file labels distinct from import names. Preserve the original filename in the graph and use the shared loader in every CPython unittest runner. Discover both `test_*.py` and `*_test.py` recursively.

Torture #43 (`torture_v157.blood`) checks `--in-order` and multiple explicit targets with `--jobs 1` or `-j 1`. Keep CLI order and one interpreter across modules or node IDs. Bypass the pass cache, disable splitting, and rerun the full sequence on fallback or failure. A load-based choice of one worker keeps normal isolation.

Torture #44 (`torture_v158.blood`) checks VM results, standard library fallback, parallel module execution, nested discovery, dependency edits, cache separation, skip counts and CLI output. Keep `run` and `pytest` totals intact with `--json --compact`. Only failing modules belong in the stdout results array. Keep `--ledger` complete.

Torture #45 (`torture_v160.blood`) covers the v1.6.0 features. `--lf` runs exactly the recorded tests, and `--ff` only changes the order. `--bisect-order` names one culprit, two that only fail together, an import and a database row. `affected` agrees with `--changed-from`. A disposable PostgreSQL is gone after SIGKILL. `pg compare` finds a planted difference and shrinks it. A stand-in for the `boat` CLI plants eight faults (no machine, closed port, lost connection before and after the start, missing end, crash, other plan, false totals): each must exit `3` and leave no sandbox. Without a PostgreSQL installation the server part reports itself as skipped. The same suite checks the uploaded archive for private paths, stages timing directories and requires a wrong `EPERM` assertion on a bad descriptor to fail in both `bpy` and `auto`.

Torture #46 (`torture_v170.blood`) reuses the #45 fixtures. Preserve JUnit failure and error details even after properties, scoped `affected`, empty-history exit 5 for `--lf-only`, no execution under `--plan`, prelaunch `--max-modules`, comparisons and live supervision. Keep all new orchestration in Blood. The 500 MiB Python pool budget includes all descendants. Test #46 checks a 150 MiB forked reader and verifies that the worker and its child die on timeout and RSS refusal even when they ignore SIGTERM. Keep ordered runs in CLI order. Use the same `--repo` and `--cache-dir` for `status` as the active run. Never send local variables to Boat. Use `--pg-env` to name an additional DSN variable locally. Check both flag orders and keep the stock kill switch free of btest flags.

Torture #47 (`torture_v200.blood`) covers the shared admission limit, 70% automatic RSS throttle, 1536 MiB Blood package default, seed replay, stress batches, cold and warm timings, Vitest and Blood discovery, signature diffs, reachable helper changes and migrated PostgreSQL clones. Keep the 500 MiB Python and Vitest default. Use `--explain-jobs` or `--plan` to check overrides. Freeze last-failed selection across repeats, bypass the pass cache and print one seeded replay command. Hash exact dependency bytes for pass keys. Reserve symbol filtering for revision comparisons and track continued strings. Build call edges from the bytes used by both worktree and revision graphs. Compare full normalized diagnostics. Read Vitest file reports before stdout and clean up on every return. Limit database workers to eight only for automatic jobs. Only report successful template cleanup after the supervisor exits. Keep `BTEST_OFF=1` free of runner flags.
