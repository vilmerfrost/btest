<picture>
  <source media="(prefers-color-scheme: dark)" srcset="logo/wordmark-dark.svg">
  <img src="logo/wordmark-light.svg" alt="btest" height="56">
</picture>

btest runs Python, Vitest and Blood test suites with a native [Blood](https://blood-lang.org) runner and supervised workers, keeping real OS kernel probes (macOS Seatbelt, Linux namespaces/`bwrap`, `sigaction`) and copy-on-write fixtures intact. With `BTEST_OFF=1`, `run`, `pytest` and `selftests` pass through stdout, stderr and the exit status of stock Python, pytest and Bash respectively. Flags that only btest knows are left out. For `run`, `-x` becomes the `-f` of `unittest`; `unittest` has no equal of `-k`, so all tests of the selected modules run and a notice says so. An unavailable runner, `shard` or `canary` exits `78`.

### Quick start

Use `btest` instead of `python3 -m unittest` and `pytest`:

```sh
btest test_a test_b --jobs auto --compact           # pass all modules in one call, never loop per module
btest --python .venv/bin/python sub/my-tool.test.py
btest run --repo . --module sub/tool.test.py -k keep
btest pytest sub/tool.test.py -x
btest run --changed-from main --jobs auto --compact
btest pytest tests/ -k 'login and (valid or expired)' -x
btest pytest tests/test_login.py::test_ok
btest pytest tests/ --lf                            # only the tests that failed last time
btest run --help                                    # each command has its own help page
```

`run` checks every requested name before starting. If one name does not exist, no test runs and the exit code is `2`. The message lists close matches or names the nearest available module. Directories in `PYTHONPATH` count for imports and for `--module`.

Pass standalone files such as `sub/tool.test.py` or `my-tool.py` explicitly. `run` loads their `unittest` cases from the file and keeps the path in cache keys and rerun commands. An empty unittest suite exits `5` even with `BTEST_OFF=1` for these paths. Use `pytest` for function tests. Stock pytest uses importlib mode for these paths unless you select another import mode. For a node ID passed to `run`, the error includes a `btest pytest` command with the original arguments.

### Reproduce a failure that depends on test order

```sh
btest pytest test_z_first.py::test_sets_state test_a_second.py::test_needs_prior_state --in-order
btest run test_z_first test_a_second --jobs 1
```

`--in-order` runs the targets from left to right in one interpreter. It implies one worker. Repeating it or combining it with `--jobs 4`, any other count above one, or `--shard` exits `2`. `--in-order` disables `--split-tests`. Multiple explicit targets with `--jobs 1` or `-j 1` get the same behavior unless you request sharding or splitting. Automatic worker selection keeps its usual isolation even when only one CPU is free.

Ordered runs bypass the per-file pass cache and keep the full sequence in `rerun:`. Use `auto`, `bpy` or `embed`. A fallback or stock confirmation repeats the sequence in one interpreter. `BTEST_OFF=1` drops the btest flags and forwards the targets in order. Ordered runs use real time so a retry cannot replay only part of the sequence. Some stock pytest versions combine identical node IDs. If a repeat has no separate result, btest reports the missing execution as an error.

### Repeat failures and find order bugs

```sh
btest run --lf --compact                       # only the tests that failed last time
btest pytest tests --ff                        # everything, files that failed last time first
btest --python .venv/bin/python pytest tests --bisect-order
```

`run` and `pytest` record the failed tests of each file next to the pass cache, one set per repository path. `--lf` (`--last-failed`) runs those tests only. If nothing is recorded, or none of the recorded files is selected, all selected tests run and a notice says so. If a recorded name is gone from the source, the whole file runs. `--ff` (`--failed-first`) runs everything and starts with the files that failed.

`--bisect-order` runs the suite in order in one process. When a test is red there but green alone, it searches for the earlier tests that make it fail and prints the shortest sequence with a rerun command. Each probe forks from the same clean, warm interpreter, so 128 tests need about a dozen short runs. It finds one culprit or a set that only fails together, also when an import is the cause. With `--postgres`, each probe starts with an empty database. The exit code is `1` when a test is red. The report says if it also fails alone, or if it is `UNSTABLE`: red once and green in the same order afterwards. Exit code `2` means that there is no verdict.

### Which tests does a change need?

```sh
btest affected --changed-from main --explain
btest affected --json
```

`btest affected` lists the test files that `--changed-from` would run. Use `--files-only` for paths or `--run` for pytest with a default cap of 50 files. Override it with `--max-modules N`. JSON includes the conservative `closure` and a list ranked by test edits, fixtures, direct imports, indirect imports and conservative matches. Markdown, TypeScript and Vue changes no longer force a full Python run. `--explain` adds the reason for each: the changed function, the import path to it, the fixture in `conftest.py`, or the data file that the test names. If a change forces the full selection, it names the file that did.

### Test-suite weeding (`btest weed`)

```sh
btest weed --repo . --json
btest weed --repo . --slow-ms 2000 --timings timings.json --fail-on-findings
```

`btest weed` statically scans Python (`test_*.py`, `*_test.py`), JS/TS (`*.test.*`, `*.spec.*`), and Blood (`*.blood` `test "..."` blocks) test files (skipping `.git`, `node_modules`, `.venv`, `target`, `dist`, `build`, `__pycache__`) and flags four high-signal test-hygiene defects with exact `file`, `line`, `test_name`, `kind`, and `reason`:

- `zero_assertion`: test executes with zero observable assertions (skips `@pytest.mark.skip`/`xfail` and explicit stubs).
- `tautological`: blatant tautologies such as `assert True`, `assert 1 == 1`, `assert x == x`, `expect(true).toBe(true)`, or `assert true`.
- `mock_mirror`: test configures mocks (`MagicMock`, `mock.patch`, `vi.fn().mockReturnValue`, `jest.fn().mockReturnValue`) and only asserts mock calls or canned return values without asserting real SUT state.
- `slow_low_signal`: correlates module timings from the `btest` SQLite cache or `--timings` (`>= --slow-ms`, default `2000` ms) with low assertion density or hygiene findings.

Pass `--fail-on-findings` to exit `1` when any finding is reported (default exit `0`; exit `2` on invalid flags, `--slow-ms 0`, or missing `--repo`/`--timings`).

### Disposable PostgreSQL

```sh
btest pytest tests --postgres auto
btest run --postgres docker --pg-env MY_DSN
btest pg compare                               # built-in SQL
btest pg compare tests/sql --postgres auto --repro diff.sql
```

`--postgres auto` starts an empty PostgreSQL server for one run. It uses a local `initdb` (`BTEST_PG_BIN`, `PATH`, then known directories) or else Docker (`BTEST_PG_IMAGE`). `local` and `docker` force one of them. A local server listens only on a Unix socket in a private directory. The first start creates a template in the cache directory; later starts take about 0.1 s. The DSN reaches the tests in `TEST_POSTGRES_DSN`, or in the variable that `--pg-env` names, and in the same variables as `--pg-dsn`. `--pg-env` also works with `--pg-dsn`. The server and its files go away at the end of the run, also after Ctrl-C or SIGKILL. If no server can start, no test runs and the exit code is `2`.

`btest pg compare` runs each `.sql` file on the loopback simulator and on a real server, statement by statement. It compares column names and types, typed values, row order, command tags, SQLSTATE and the transaction state. For the first difference of a file it drops statements and rows until the shortest repro is left; `--repro PATH` saves it. The exit code is `0` when all agree, `1` for a difference and `5` when there is no SQL file. With `--pg-dsn` it creates a database `btest_cmp_*` on that server and drops it again. It refuses statements that reach beyond that database, such as `ALTER SYSTEM`, and roles that exist already. A statement that one side cannot run is reported as not compared.

### Linux runs from any computer

```sh
btest run --boat --compact
btest pytest tests --boat --boat-shards 4 --boat-btest ./btest-linux
```

`--boat` runs the tests on Linux x86-64, one Boat sandbox per shard (`--boat-shards`, default 2), and merges the reports. It needs the `boat` CLI (`PATH`, `~/.ascii/bin/boat` or `BTEST_BOAT_BIN`). `--from NAME` selects the snapshot. The snapshot needs the same `btest` version, or pass a Linux binary with `--boat-btest`.

- **Source files** come from Git's list of tracked and untracked files. Ignored untracked files stay local. btest withholds private names even when tracked. These include `.env*`, `*.pem`, `*.key`, `*.p12`, `*.pfx`, `*.gpg`, `*.asc`, SSH keys and `credentials.json`. It also withholds every path containing a `.ssh`, `.aws`, `.gnupg`, `.kube` or `.docker` component at any depth, ignoring case and accepting both slash styles. It checks names only and forwards no local environment variables.
- **Timing inputs** are uploaded separately, even when ignored by Git. With `--boat --timings DIR`, btest takes the directory's immediate `*.json` files in name order. It skips `.gitkeep` and rejects private timing files before creating a sandbox.
- **The sandboxes always go away,** also after Ctrl-C or SIGKILL. btest deletes them by the label of the run and checks that none is left.
- **No false pass.** Exit code `0` needs a complete report of every shard, the same test plan everywhere and matching totals. A lost connection, a missing report or a crash gives exit code `3`: no verdict. Only a command that Boat refuses before it starts is sent again.

### Plan and compare runs

```sh
btest run --plan --json --jobs auto
btest pytest tests --max-modules 100 --timeout 5m --wait-for-load 10s
btest run --no-cache --ledger before.json
btest run --against-file before.json --json
btest pytest tests --baseline main
btest merge-ledgers --ledger shard1.json --ledger shard2.json
btest --lf-only
btest status --repo . --json
```

Use `run` for unittest modules or a Blood package and `pytest` for pytest paths and quoted node IDs. Use `run --vitest` for Vitest projects. `--plan` previews selected modules, interpreter, initial engine, fixtures, estimates and job limits. It does not execute tests. `--max-modules` returns 2 above the cap. Jobs start longest first using timings or a file size estimate. Explicit serial and ordered runs keep their order. Python and Vitest default to 500 MiB. Blood packages default to 1536 MiB. Pass `--max-pool-rss-mb auto` to scale the pool cap automatically to host RAM (clamped to `[500, 16384]` MiB; `BTEST_OFF=1` strips it cleanly). Automatic scheduling limits database pools to eight workers. Explicit `--jobs` bypasses that limit. The memory budget and serial execution rules still apply. Use `--explain-jobs` to see the budget. `--max-pool-rss-mb` also limits admission to one worker per 32 MiB with a minimum of one. The supervisor samples the full descendant tree every 50 ms for automatic pools with multiple slots and every 250 ms for a single slot or an explicit job count. Automatic pools start with up to two concurrent modules and use the measured footprint to admit additional work. At 70% of the limit, automatic admission pauses additional concurrent work until pressure falls. It sums RSS across workers, forked tests and their children. On a pool overrun or total timeout it stops descendant groups and individual processes, then checks again. It protects the runner’s own group. A detected aggregate overrun stops the run with exit 3. VM replies also carry peak RSS. An individual worker over budget produces an error. Sampling can miss a short spike between checks. `status` reads the latest sample from `.btest-status/` inside the cache directory. Heartbeats there cannot invalidate a run that uses an in-repo cache.

### Repeat runs and compare failures

```sh
btest run --repeat 20 --seed 40 --until-fail
btest pytest tests --stress --jobs auto --repeat 10 --json
btest run --bench --warmup 2 --repeat 10 --json
btest run --no-cache --ledger after.json
btest diff-runs before.json after.json --json
```

`--repeat` accepts 1 through 1000. Iterations bypass the pass cache. With `--lf` or `--lf-only`, every iteration uses the failure list from the start of the series. A green first iteration cannot clear that selection. The first seed defaults to zero. Each iteration increments it modulo 2⁶⁴. Children receive `BTEST_SEED`, its low 32 bits in `PYTHONHASHSEED`, and the one-based `BTEST_ITERATION`. A red iteration makes the series red. The first failure prints its iteration and seed. One `rerun:` command replays the series from the initial seed, including the default `--seed 0`. `--until-fail` stops at that failure. An explicit `--ledger` retains the last completed iteration.

`--stress` runs concurrent module batches and waits for each batch before starting the next. It defaults to ten iterations. The receipt counts passing and failing iterations and lists modules seen both green and red. `--bench` starts with a fresh btest cache, holds the seed fixed and measures one cold run. It discards up to 1000 warmups and measures five warm runs by default. `--repeat` changes the warm sample count. Each phase reports min, median (p50), p95 and max microseconds. The RSS estimate adds sampled descendant peaks to the runner's process high-water mark. Short spikes can fall between samples.

`diff-runs` reads two complete ledgers. It matches case IDs and compares status and the full diagnostic, including assertion values, exception messages and multiline diffs. It ignores traceback locations, memory addresses and temporary paths. `bpy` includes the source line for a failed assertion. It lists `new_failures`, `fixed`, `persisting` and `signature_changed`. Only a passing case confirms a fix. Missing and skipped cases appear in `unobserved`.

### Project runners and migrated databases

```sh
btest discover --vitest --repo .
btest discover --polyglot --repo . --json
btest run --vitest --changed-from main --compact --slowest 5
btest discover --blood-pkg .
btest run --blood-pkg . --explain-jobs
btest pytest tests --postgres auto --pg-template-sql schema.sql --jobs 4 --json
```

Vitest runs the project's `node_modules/.bin/vitest` and reads its [JSON reporter](https://vitest.dev/guide/reporters). btest passes `--outputFile` and reads the temporary report before cleanup. If the file is absent or empty, it reads JSON from stdout. `btest discover --polyglot` lists all active suites in a repository (Python, Vitest/Jest/Playwright, Blood, Go, Rust, Shell). `btest run --vitest --changed-from REF` and `btest affected` trace Vue SFC (`<script>`, `<script setup>`, `<script src>`), TypeScript/JavaScript/JSON imports, `import.meta.glob`, `tsconfig.json` (`extends`, `baseUrl`, multi-target `paths`), Vite/Vitest aliases, and workspace packages (`@scope/pkg`), and fall back conservatively to all tests in the affected package when configs (`vitest.config.*`, `vite.config.*`, `tsconfig*.json`, `package.json`), setup files, deleted sources, or unimported assets change. Go cross-package imports (including nested `go.mod`) and Rust inline `#[cfg(test)]` / workspace crates are also traced. Explicit Python modules still take precedence over automatic Blood package detection.

`--pg-template-sql` takes one SQL file and requires a disposable server. btest hashes the SQL and server version, migrates `btest_tpl_<hash prefix>` once per server and clones it for pytest workers or isolated files. The VM and stock pytest both point `TEST_POSTGRES_DSN` or the `--pg-env` alias at the active clone. Unittest uses one serial clone per shard. The JSON result includes `pg_template`, `template_hash`, `cloned_dbs`, `cleaned_up` and `elapsed_ms` after the supervisor exits. The supervisor still owns cleanup if btest dies.

The pass cache hashes the exact bytes of each imported file, including comments and docstrings. The CPython fork pool uses `-B` to avoid writing timestamp-based bytecode that could hide a same-second edit. For `--changed-from` and `affected`, the dependency graph uses `bsafe.index` call edges from the same source bytes. It keeps conservative identifier references, module-level code, fixture roots and dynamic access. `affected --explain` also explains skipped imports when only comments or unreachable symbols changed.

`btest --lf` means `btest run --lf`. Use `--lf-only` for exit 5 when no recorded files match. A unittest subtest reruns its enclosing method. Quote node IDs with spaces or brackets. `-k` still applies.

Use a full uncached ledger for comparisons. Compact JSON omits passing modules. `--baseline REF` runs the old code in a temporary local clone. Only use trusted commits. `--against-file` reads an existing ledger. Both compare case IDs, preserve the current verdict and list new and pre-existing failures, fixes, additions, omissions, skips and status changes. `merge-ledgers` requires disjoint files from the same repo, platform and change reference. It rejects duplicate modules. Stock pytest uses JUnit XML internally. A failure or error takes precedence over properties and skips. The JSON ledger keeps each diagnostic and phase, module and slowest timings.

Use `--explain-cache` to see reuse decisions on stderr. A directory compatibility hint can send a pytest file directly to stock pytest in auto mode. The hint includes interpreter and fixture dependency identities and cannot prove a pass. A second graph scan checks for edits before pass cache writes. The local PostgreSQL fixture exports libpq socket settings and a DSN in `TEST_POSTGRES_DSN`. Set `--pg-env NAME` for another local consumer such as bcloud. Keep the value out of logs.

### Nested runs, timeouts and progress

Child tests inherit `BTEST_ACTIVE_REPO` (canonical path) and incremented `BTEST_DEPTH`. Test commands refuse a return to any canonical ancestor (including A → B → A) or inherited depth 3 or higher with exit 76 before setup. `BTEST_ANCESTORS` holds hashes of earlier roots. `--allow-nested-self` permits one invocation. Keep internal workers at the same depth. `--module-timeout SECS` defaults to 120 and accepts whole seconds from 1 through 86400. Keep timeouts red and kill the process group. `--compact` and `--summary-only` report live progress and RSS every 15 seconds on stderr. `status --json` reads the latest sample. `--timeout 2m` bounds the run and exits 124. `BTEST_OFF=1` keeps the recursion check and drops the runner flags.

```sh
btest run --module-timeout 30 --compact test_login test_cart
btest pytest tests/ --module-timeout 300
```

The watchdog uses real elapsed time even with `--time-scale`. A timeout is a module error and exits 1. An isolated worker can be replaced so other tests continue. An ordered session cannot resume after its interpreter dies. Ordered stock pytest writes JUnit results at session end, so an interrupted session reports the timed-out file and marks the other results unconfirmed. A split module has one budget per running part. A Blood package and a bisection probe each run as one unit. Stock runners under `BTEST_OFF=1` own their time limits and output.

A compact heartbeat looks like `[1/2] pass=1 fail=0 active=1 elapsed=15.0s slowest=test_cart rss=32768KiB`. Counts refer to completed modules, including cached results. The oldest active worker supplies the name, capped at 96 printable bytes. Stdout, ledgers and `--progress-jsonl` keep their existing formats.

### Worker count and discovery

The default `--jobs auto` subtracts the one-minute load average from the online CPU count and rounds down. It keeps at least one worker and respects container and memory limits. Ten CPUs at load 1.5 leave eight workers. At load 8 they leave two. Use `--jobs N` for a positive upper bound. The pool memory budget still applies. The automatic database pool limit is eight. `--wait-for-load 5s` bounds the wait for a free CPU.

Explicit module names go directly to their files. Missing names trigger a directory lookup for suggestions. `run`, `discover` and `graph` find `test_*.py` and `*_test.py` recursively under `tests/`. Without that directory they search nested `**/tests` directories (skipping `.git`, `node_modules`, `.venv`, `target`, `dist`, `build`, `__pycache__`, and dot-directories) through depth 16. Discovery warns on stderr when it skips a deeper directory. Empty `discover` and `graph` exit `0`. Empty `run` exits `5`. `btest graph --json` bounds per-module dependency lists by default (`deps_truncated: true` when trimmed, keeping exact `dep_count` and `cache_key`); pass `--verbose`/`-v` for full edges or `--module NAME` to inspect specific modules. The dependency graph indexes filenames and reads reachable Python sources and runtime inputs. Dynamic imports and subprocesses still require the full source digest. Full runs and `--changed-from` retain complete discovery.

With spare workers, `run` in `embed` or `auto` can divide 24 or more independent, ordinary `unittest.TestCase` methods among up to four workers. A file splits only if btest can prove from its source that no test sees another test's state. It must import nothing but `unittest` and a short list of standard modules that hold no process state (`PURE_MODULES` in `sharding.blood`). Fixtures, module or class state, other base classes, repeated names, assignments to imported modules, `open`, `type(self)`, `subTest` and non-ASCII names all keep the file in one worker. So does a repository file that replaces one of those modules. Each worker imports the module. Very short tests can finish sooner with `--jobs 1`. Results, failures and progress merge into one module.

For large integration or subprocess-heavy `unittest` modules, pass opt-in `--split-tests` to `btest run`. Add `--split-threshold SEC` and `--timings` together to split only slow modules; the threshold without both exits `2`. The rules:

- A module stays whole if it has `setUpModule`, `tearDownModule`, module cleanups, a suite class of its own, or a function that changes a module global.
- A class stays whole if it (or a base class, also from another file) has `setUpClass`, `tearDownClass` or class cleanups, or if a method changes a class attribute or a list, dict or set of the class.
- All other `TestCase` methods run in separate OS processes and merge back into one module result.
- Every process must see the same test list. If test names are random, the module is red with a reason, because tests could get lost.
- A pass from a split run is cached apart from normal runs. Files, databases and other state outside the process are not checked.

Inside the warm `embed` zygote pool, `subprocess` calls of `[sys.executable, script.py | -c code]` fork from the test process instead of starting a new interpreter. This is **on by default** in `embed`; single isolated modules use the pool too, and `--child-zygote` remains accepted. Turn it off with `BTEST_NO_CHILD_ZYGOTE=1`, `--no-vexec` or `--strict-blood`; `--time-scale` above `1` and `BTEST_OFF=1` do not use it. The child gets a real PID, and the state of a fresh interpreter: modules, `builtins`, signals, warnings, streams, `sys.path`. It ends like one too: threads are joined, its own `atexit` handlers run, open files are written. Nothing of the parent (mocks, `atexit` handlers, temporary directories, buffered files) reaches it.

btest uses the real `Popen` whenever it cannot prove that the result is the same:

- Another executable path (also a symlink or venv of the same Python), or a wrapper such as `env`, `timeout`, `sandbox-exec` or `bwrap`.
- Any interpreter flag except `-B`, `-u` and `-c`, also combined ones such as `-IB`.
- Any `PYTHON*` variable except `PYTHONDONTWRITEBYTECODE` and `PYTHONUNBUFFERED`, or a changed locale or loader variable.
- `preexec_fn`, `pass_fds`, `close_fds=False`, `start_new_session`, `process_group`, `umask`, `user`, `group`, `shell=True`, a file as stream, or a terminal.
- A parent with threads, a running event loop, an exception in flight, a patched `os` or `builtins`, or a third-party C extension such as numpy.

Limits: a forked child has the hash seed of its parent. btest runs the second identical command for real, so a test that compares two runs sees two seeds, but a comparison between different commands does not. Process listings show the command line of the pool. A module that inspects the call stack at import can see the fork; use the kill switch for such a test.

### Universal sharding and CI shard protocol

`run`, `selftests`, `pytest`, and `shard` all support deterministic LPT `--shard K/M` (`1 <= K <= M`), repeatable `--timings PATH` (accepting a JSON file or directory of `*.json`, ignoring `.gitkeep`, rejecting duplicate keys with exit `2`, auto-detecting `modules`/`tests`, `units`, and flat `{"name": seconds}` shapes, and falling back to file size `st_size` when omitted or `20.0` for unlisted selftest units), and opt-in `--shard-protocol STEP`. `run` and `selftests` also support `--shard-skip CSV` (comma-separated distinct bare item names from the current shard; LPT runs on the full item list first so `plan=<sha256>`, `total=<sum>`, and `items=<mine>` stay byte-identical across retries, with `skipped=...` appended).

The plan digest is `sha256` of Python's `json.dumps(sorted([name, count]), separators=(",", ":"))`, also for names outside ASCII. `STEP` must be one word without spaces. Weights must be finite and not negative. One timings file can hold both `modules` and `units`. An empty shard prints `gate-shard: STEP K/M empty` and exits `0`; without `--shard-protocol` an empty shard exits `5` (`0` for `selftests`). `selftests` prints each result line when the unit ends, so the log of a killed job shows what to pass to `--shard-skip`.

```sh
btest run --repo . --shard 1/4 --timings timings/ --shard-protocol unit --split-tests --jobs auto
btest selftests config/evals --shard 2/4 --timings st.json --shard-skip selftest-fast --shard-protocol evals
btest pytest tests/ --shard 1/2 --shard-protocol mem
```

An explicit module selects Python even in a Blood package with no `tests/` directory. Run `btest run --blood-pkg .` separately to test the Blood package.

| Engine | Python | Use it for | Limits |
|---|---|---|---|
| `auto` (default of `run`) | as below | everyday runs | plain Python runs in `bpy`; when the resolved target Python is `3.12` (matching `bpython` 3.12.12), vetted stdlib-gap modules pre-route to `bpython` (on Python 3.13+ or 3.11 and older, `auto` keeps target-version parity and avoids `bpython` unless `--engine bpython` or `--strict-blood` is explicitly requested). Modules that use processes, threads, `asyncio`, signals, `datetime.now()`, kernel APIs or heavy stdlib, and filtered or sharded modules, go straight to warm-zygote `embed`. Text in comments and strings does not count. Unsupported `bpy` files fall back to `embed` with a notice. Red Blood-engine results are confirmed in CPython (or venv pytest) before reporting, and plain `def test_*` failures are never overwritten by a 0-test unittest run. Without a CPython, `run` uses `bpython` or `bpy`; under `--strict-blood`, uses `bpython` (else `bpy`) with zero CPython spawns |
| `bpython` | 3.12, VM in Blood | whole standard library, `conftest.py` | no native `ctypes` calls, no C extensions |
| `embed` | your own CPython | any version, any package | Ordered targets share a single worker. Isolated runs use a warm `os.fork()` zygote pool even for one module (each in its own process and process group, ~0.3 ms CoW fork). A crash, a `BaseException`, `os.killpg` or a leftover process of one module cannot change or delay another. Ctrl-C, SIGTERM, SIGHUP and SIGKILL of `btest` end every test process. Without fork, or with a thread running before it, separate workers run the modules and a notice says so |
| `bpy` | small Python 3 VM | isolated Blood workers | a subset of the standard library |
| `aot` | native code | heavy computation in simple `unittest` files | else `bpy` |

These two lines on stdout are a contract. Scripts can parse them:

```text
btest run (...) — ran 2 of 2 requested modules (executed=2, cached=0)
  tests: pass=3  fail=0  error=0  skip=0
```

The second line ends with `(from cache)` when nothing had to run, and with `(1 of 2 from cache)` when a part came from the cache. Results of another `btest` version are never reused. `--compact` adds a third line with the wall time and the engine: `  elapsed=0.42s  engine=embed`.

Failures go to stderr. Tests with the same root cause share one block with a count, runner frames are hidden, huge tracebacks and failure details are bounded cleanly while keeping top frames and trailing exceptions, and a list of all failed tests comes last. `--compact` prints one line per cause (file, line, exception, test names) and a `rerun:` command that keeps your other flags. `--summary-only` prints the result lines and the failed test names. `--verbose` adds full untouched tracebacks and full JSON details.

`run` and `pytest` group skip reasons from executed tests, for example `skipped: "offline" x2`. Cached results keep separate pass and skip counts. A fully skipped module also reports `skip` in cached progress events. `--json --compact` keeps all totals and only failing modules in `results`. Use `--ledger PATH` for the full results alongside compact stdout.

Use `btest run --slowest 3` or `btest pytest tests/ --slowest 2 --json` to see which modules took the most time. Choose a whole number from 1 to 100. After the summary, stderr lists up to that many executed modules, longest first, with seconds and engine. Cache hits do not count. Equal times keep result order.

With `--slowest N --json`, stdout uses a `slowest` array of `module`, `seconds`, `duration_us` and `engine` values. It includes passing modules even with `--compact` and is empty if all results came from cache. `slowest_us` gives the first entry’s duration in microseconds, or zero for an empty list. Without the flag, `slowest` remains a single name. Files written with `--ledger` always keep the single name.

| Exit code | Meaning |
|---:|---|
| `0` | all tests passed |
| `1` | a test failed |
| `2` | invalid flag or value, including a missing `--repo` or `--blood-pkg` directory, or unknown module |
| `3` | pool memory limit exceeded or incomplete Boat shard report |
| `4` | missing pytest test path or invalid collection target |
| `5` | no tests collected |
| `76` | recursion or nesting depth refused |
| `78` | no stock runner for `BTEST_OFF=1` |
| `124` | total run exceeded `--timeout` |

`BTEST_BPY_MAX_STEPS` sets the step limit of the `bpy` engine per file or per shared ordered VM (`0`: no limit). Tests in `bpy` write files as CPython does: in place, through symlinks, with the normal file mode and the same error classes. `os.chmod` and `os.fchmod` change the real mode there and need no fallback to `embed`. The VM preserves the system error number on exceptions from these calls. A bad descriptor gives `errno.EBADF`. Both `errno.EPERM` and `errno.EACCES` raise `PermissionError` with their original numbers.

### Virtual time dilation (`--time-scale`)

`run` and `pytest` accept `--time-scale N` (`1..1000`, default `1` = off). It shortens `time.sleep(...)` in CPython and `bpython` tests and in their Python children, and writes nothing to the repository.

- **One virtual clock.** `time.*`, `time.clock_gettime`, `datetime.now()`, `utcnow()` and `date.today()` move on by the skipped time. A test and its Python children share the clock. Sleeps that overlap do not add up. Sleeps stay `>= 2 ms`, so child processes get to start.
- **Red or uncertain means 1x.** Some things keep real time: threads, background processes, sockets, SQLite, native extensions, file times, signal timers and subprocess timeouts that would have expired. A module that uses one of them and also skips time runs again at `1x`, like every red module, and that result counts. The summary says how many. Such modules gain no speed.
- **Clean.** The shim is a scratch `sitecustomize.py` that also runs your own `sitecustomize.py` and keeps your `PYTHONPATH`. It is removed at the end and on a signal. Dilated passes never enter the cache. Only the flag turns dilation on: a nested `btest` and `BTEST_OFF=1` see real time.
- `bpy` needs no flag: it never waits, its `sleep` only moves its own clock. `--chaos` has a virtual clock too and refuses `--time-scale` with exit 2.
- **Limit.** The list above is what `btest` can detect. For a result that must hold at release, run without the flag.

### Python test selection

Both `run` and `pytest` accept `-k EXPR` and `-x` (alias `--exitfirst`). Keywords follow pytest: each one is a case-insensitive substring of a single name. The names are the directories below the root, the file, the classes, the test with its parameter ID, its marks and its function attributes. A keyword never spans two names, so `Case.test_a` and `unit/test_x` match nothing. `not slow` leaves out tests marked `slow` on the test, class or module. Quote expressions containing spaces. Parentheses group terms. Precedence is `not`, then `and`, then `or`. Invalid expressions and characters that pytest refuses exit `2`. An empty expression also exits `2`, although pytest then runs everything. No matches exit `5`.

`-x` stops a failing file and closes the work queue. Workers already running finish their current work. Both flags bypass the pass cache and stay in the rerun command. Use `auto`, `embed`, `bpy` or `bpython`. For pytest, `auto` uses `bpy` (and `bpython` on Python 3.12 targets for stdlib-gap modules) with these flags and passes the same selection to stock pytest or CPython on fallback or confirmation. For unordered unittest runs, `auto` routes stdlib-gap modules to `bpython` on Python 3.12 targets (confirming red results in CPython and continuing remaining modules if a bpython-only red is overturned under `-x`), uses `embed` for other modules, or uses `bpy` under `--strict-blood`.

`btest pytest tests`, `btest shard` and `btest run --engine bpython` collect functions and methods starting with `test`, inherited methods, nested `Test*` classes and `unittest.TestCase` subclasses of any name. Plain test classes with custom constructors are excluded. Module and class hooks, fixture teardown, subtests, unexpected successes and failing cleanups affect the exit status. A new collection version invalidates older cached results. Empty modules cannot produce cached passes.

For example, select one test with `btest pytest FILE.py::LoginTests::testLogin` or `btest pytest FILE.py::testLogin`. Paths are relative to `--repo` when supplied, otherwise to the process working directory. The `run` command rejects node IDs with exit `2`, as does `btest pytest` for individual parameter IDs. Missing pytest test paths exit `4`. Ordinary empty selections exit `5`. Use `BTEST_GATE_UNITS` for the comma-separated shard and selftest filter.

`btest run --no-cache` and `btest pytest --no-cache` skip pass lookups and writes, and also skip writing `runtime_witness_v1` rows to `witnesses.sqlite`. Set `BTEST_NO_WITNESS=1` to skip writing `runtime_witness_v1` rows to `witnesses.sqlite` while keeping pass caching enabled. You can run with an unwritable cache directory. A failing test still invalidates an earlier pass if the database exists and is writable. Cache errors include the path.

Torture check #31 uses stock pytest, Python 3 and bpython to compare failing fixtures, passing controls, node IDs, relative paths and bypass behavior. It checks which engine ran and validates error details and warm cache counts. The virtual clock, watch and doctor checks allow five seconds of wall time to detect hangs. Their measured timings and the AOT speedup are diagnostic. The AOT check requires correct cold and warm outcomes, binary reuse and detection of a deliberate defect.

The full gate scans through 16 directory levels. Runtime inputs include CSV, HTML, XML, TXT, Markdown, Blood, service and template files, plus extensionless text scripts up to 8 MiB in the tested repository’s `bin`, `ci`, `lib` and `src` directories, and in the `bin`, `hooks`, `evals` and `lib` subdirectories of `config`. The graph follows symlinks to files and directories, but never to a file named `.env*`. It skips generated directories. If the test file cannot be read or symlinked directories hold 20,000 files or more, btest runs the module and stores no result. Every form of `import` counts, also inside parentheses, after `;`, on continued lines and relative. Full-gate selftests and Python modules that use subprocesses, dynamic imports, `runpy`, `pkgutil`, `exec` or a quoted `.py` path also depend on a sorted repository source digest, so changes to unimported Python helpers invalidate them.

### Worktrees and affected tests

```sh
btest pytest tests --cache-shared --json
btest run --repo . --changed-from main --cache-shared --progress-jsonl events.jsonl
btest shard --shard 1/4 --changed-from main --progress-jsonl - --ledger report.json
btest cache pack --cache-shared --out first.pack
btest cache merge --out warm.pack --max-age-days 7 first.pack second.pack
btest cache unpack --cache-shared --in warm.pack
```

With `--cache-shared`, worktrees use one `btest-cache.sqlite` under `$XDG_CACHE_HOME/btest/<id>` or `$HOME/.cache/btest/<id>`. The ID hashes Git's absolute common directory. `--cache-dir` overrides the location. WAL setup and cache operations retry contention with jittered sleeps for up to 5000 ms per operation. If the cache stays busy, test runners warn and continue uncached. Rows keep distinct module and content key pairs. The new table starts cold when upgrading from older rows that combined skips and passes. Unchanged tests with the same environment, engine and platform can report zero execution time. Discovery and hashing still take time.

An explicit `--repo` directory can itself end in `.py`. For Python suites, `run`, `pytest` and `shard` accept `--changed-from REF`. The selection uses the merge base with HEAD plus staged, unstaged and untracked paths. It compares transitive imports and function hashes even on a cold machine. Tests that use subprocesses or dynamic Python imports or read Python sources and full-gate selftests conservatively depend on all source files. Any non-Python change or global runtime change, including `conftest.py`, requirements files, locks and project configuration, runs the full requested selection. When a pytest path is inside the working directory and has no project marker, that directory is the project root. The graph follows helpers imported by ancestor `conftest.py` files and references such as `a.b.g()`. `pytest_plugins` triggers a full source digest. Runtime inputs include CSV, HTML, XML, TXT, J2, Jinja, Jinja2, TMPL, TSV, JSONL, JS, CSS, GraphQL and proto files. Pytest keys include `--no-conftest`, pool and rollback modes, and a SHA-256 digest of the DSN. Files named `.env*` are never read for hashing. A failed Git comparison exits 2. A valid comparison that removes every candidate exits 0 and reports `changed_from`, `impacted_count: 0` and `fallback_full: false`. Missing paths and originally empty suites retain their usual errors.

Use `--progress-jsonl FILE` for one event per completed module or selftest. Each line has `module`, `status` (pass, fail, skip or error), `duration_us` and `cached`. A file starts fresh per invocation. Use `-` for events alone on stdout and `--ledger PATH` for the summary. Cache merge keeps the newest UTC `passed_at_ns` per module and content key. Omit `--max-age-days` to keep entries of any age. Older packs with monotonic timestamps can expire immediately when pruning is enabled.

### Virtual environments

`run`, `pytest`, `shard` and `watch` pick the interpreter in this order: `--python PATH`, `BTEST_PYTHON`, `<repo>/.venv/bin/python`, `<cwd>/.venv/bin/python`, `$VIRTUAL_ENV/bin/python`, then `python3` from `PATH`. A path that is not executable exits `2`. `--python` also works before the command: `btest --python PATH pytest tests`.

```sh
btest pytest --cache-shared --changed-from main --compact   # finds .venv by itself
btest pytest --python ../other-env/bin/python tests
```

Imports come from the selected environment. The cache key holds its Python version, installed packages and loose modules, but no absolute path, so worktrees with equal environments share warm results. When that environment has pytest, `btest pytest` defaults to `--engine auto`; otherwise it defaults to `--engine bpy`. In `auto`, a file that is red in a Blood engine runs again with the environment's own pytest, and that result counts. `--engine bpy`, `--engine bpython` and `--strict-blood` never do this. A green result from a Blood engine is not checked again.

`btest run --jobs N` runs independent VM modules in up to N workers. In `auto`, `embed` confirms a red VM result when CPython is available. An ordered run repeats the entire sequence. The VM uses C3 method resolution and enforces abstract methods through empty subclasses of `abc.ABCMeta`. Custom metaclass hooks request fallback. The VM rounds ties to even and groups numeric digits with `,` or `_`. Floating-point `round` requests fallback for `ndigits` outside `-15..11`. Missing standard library modules and unknown standard library attributes request fallback. Local source lookup checks all search paths before listing native extensions.

### pytest objects and Postgres

`request.config`, `request.session` and `request.node` keep any attribute that a hook, fixture or test sets on them. `request.getfixturevalue`, `request.addfinalizer`, `pytestconfig`, `pytest_addoption`, `pytest_configure`, `pytest_sessionstart`, `pytest_sessionfinish` and `pytest_unconfigure` work in the Blood engines. Ordered targets share the config, session and session fixtures. Other runs create a session per file. Ordered `bpy` targets need the same conftest chain. `auto` can retry the sequence with stock pytest when the chains differ. `--engine bpy` refuses hooks that can change which tests run, such as `pytest_runtest_setup`, and refuses `fixture(params=...)`.

`--pg-dsn` takes a URL, a conninfo string or the name of a set variable. The active DSN reaches tests as the `pg_url` fixture and as `TEST_POSTGRES_URL`, `DATABASE_URL` and the `PG*` variables. `--pg-pool` without `--pg-dsn` uses `TEST_POSTGRES_URL`, never `DATABASE_URL`. Processes that need the same migrated template take turns, and a template whose migrations failed is built again.

In `--engine bpy`, `import psycopg` is a Postgres Wire v3 client in Blood. It covers `connect`, cursors, transactions, `psycopg.sql`, `Json`/`Jsonb`, typed `%s` binding, multiple result sets and the `psycopg.errors` classes, with SCRAM-SHA-256, MD5 or trust login over TCP or a Unix socket. TLS (`sslmode=require` and stricter), `COPY`, server-side cursors and `class_row` are not supported and stop the file with a reason.

The loopback Postgres server in `btest`'s own tests also knows `CREATE EXTENSION vector`, `vector(N)` columns, `<->`, `<=>`, `<#>` and `<+>`, roles, `GRANT`/`REVOKE`, `SET LOCAL ROLE`, `set_config`/`current_setting`, and row security with permissive and restrictive policies. It enforces foreign keys. It stores rows in `bsqlite` and is a test server, not PostgreSQL; `btest pg compare` shows where the two differ. Known differences: `DROP TABLE` of a referenced table works (PostgreSQL: `2BP01`), `avg` and `sum` do not return `numeric`, `numeric(p,s)` columns do not pad the scale, and `version()` differs. Other limits: roles belong to one database, and policies with subqueries, column privileges, arrays and functions return SQLSTATE `0A000`.

`btest` `2.0.1` uses Blood `0.0.30`. The following stage measurements come from earlier releases.

- **Stage 1 (`--engine embed`):** Supervised CPython with `VExec` in-process subprocess virtualization, persistent macOS Seatbelt micro-child pool (`~17–75 µs/probe`), APFS `clonefile` / Linux reflink CoW fixtures, parallel AST discovery, transitive `bsqlite` skip cache, and native `--blood-pkg` passthrough. Verified at **100% parity across 1,271 real modules (`22,494` test/subtest outcomes)** with **0 false greens, 0 false reds** and **3.8x** aggregate cold speedup (**141.6x** warm).
- **Stage 2 (`--engine bpy`, default via `--engine auto`):** Pure-Blood Python `.py` compiler, CPython `.pyc` `marshal` v4 decoder, zero-GC bytecode VM, and Blood-native stdlib (`unittest`/`mock`, `json`, `re`->`regex`, `sqlite3`->`bsqlite`, `os`/`pathlib`/`tempfile`/`io`, `hashlib`/`base64`/`collections`/`itertools`/`functools`/`dataclasses`/`datetime`). Runs pure-Python suites with **`libpython_loaded=false`**, `0` `python3` spawns, and **`9–10 MB` RSS** (`3.1x` batch / up to `8.1x` per-module speedup), falling back transparently to Stage 1 only on C extensions.
- **Stage 3 (`--engine aot` + `--chaos` / `--replay` + `btest watch`):**
  - **`bpy-aot` (`--engine aot`):** Lowers eligible pure-Python `unittest` suites directly from Python AST -> Blood source -> cached native ARM64/x86_64 binaries (`<cache-dir>/aot/<sha256>/`), running compute-heavy suites in **`2.8–11.7 ms`** at **`7–8 MB` RSS** (**`13.4x–31.3x`** faster than stock `python3`, **`233.3x`** faster than `bpy`) with clean fallback and **0 false greens**.
  - **Deterministic Multiverse Chaos Prover (`--chaos --chaos-runs N --replay 0x...`):** Virtual clock (`DetClock`: `time.sleep(5.0)` runs in **`0.17–0.25 ms`** wall time) + crash-injectable in-memory CoW filesystem (`CrashFs`) with automatic counterexample shrinking and 1-command deterministic `--replay`. Catches non-atomic Python state writers that pass `100%` under stock `python3`, while hardened temp+`flush`+`os.fsync`+`os.replace` Python survives **`1,000/1,000` chaos futures in `26–27 ms` (`0` violations)**.
  - **Speculative Live Gate (`btest watch`):** Uses Blood `pkg/watch` (macOS FSEvents / Linux `inotify`) at **`16–17 MB` RSS** to re-run modules with changed cache inputs in **`22.6–27.1 ms`** on save, write atomic `watch_status.json`, and populate `btest-cache.sqlite` so subsequent `btest run` calls get an instant **`0.0 ms` exec** warm cache hit.
- **Stage 4A (E2B-Native `btest` + Pure-Blood `pytest` Engine + Pure-Blood Postgres Wire v3 `bpy_pg`):**
  - **E2B-Native Cloud Runner (`btest shard`, `btest cache pack|unpack|merge`, `btest doctor --e2b`):** Deterministic LPT balanced sharding (`GATE_SHARD=i/n`, `BTEST_GATE_UNITS`, `--timings`, **0 gaps, 0 duplicates**); SHA-256-sealed portable zero-host-path warm cache packs (`btest-cache.pack`, **`2,958 B`**) that wake up brand-new ephemeral sandboxes at **`0.00 ms` exec** while invalidating on any `.py`/`.sql`/`.json`/`.toml`/platform mutation and rejecting 1-byte tampering; cgroup v2/v1 vCPU & RAM auto-sizing with **`11.5 ms` / `2.7 MB` RSS** `btest doctor --e2b`.
  - **Pure-Blood `pytest` Engine (`btest pytest`):** Runs `pytest`-style suites (`conftest.py` hierarchies, `function`/`module`/`session` `@pytest.fixture` with `yield` teardown, `tmp_path`, `monkeypatch`, `capsys`, `caplog`, `@pytest.mark.parametrize`/`skip`/`skipif`/`xfail`/`asyncio`, `pytest.raises(match=...)`, `pytest.approx`, `async def`/`await`, `dotenv`) natively in pure Blood (**`libpython_loaded=false`**, **`8 MB` RSS**, **`15/15` defects caught**, **`47/47` parity** on real read-only `pytest` unit modules, up to **`10.9x`** cold / **`27.0x`** warm speedup vs stock `pytest`).
  - **Pure-Blood Postgres Wire v3 Client (`bpy_pg.blood`) + `--pg-pool`:** Implements Postgres Wire v3 (`StartupMessage`, RFC 5802 `SCRAM-SHA-256`, `MD5`, `Cleartext`, Simple & Extended Query `Parse`/`Bind`/`Describe`/`Execute`/`Sync`, `dict_row`, SQLSTATE error classes) directly over `std.sys.Net` backing `import psycopg`, plus `--pg-pool` fast `CREATE DATABASE ... TEMPLATE ...` / `DROP DATABASE` isolation and `.sql` migration cache invalidation at **`7 MB` RSS** (`libpython_loaded=false`, `0` `python3` spawns).
- **Stage 4B (Pure-Blood `selftests` Runner + Linux `bwrap_pool` + Pure-Blood `canary` Orchestrator):**
  - **Pure-Blood `selftests` Runner (`btest selftests`):** Multi-core atomic work-stealing Blood runner replacing Bash 3.2 FIFO loops (`132` real read-only `selftest-*` units discovered in **`7.46 ms` / `4.05 MB` RSS**, **`315.4x`** faster than Bash `--units`). Honors `# platform: darwin|linux`, `# ALONE`, `# QUIET`, `selftests.order`, `BTEST_GATE_UNITS`, `SELFTEST_EXCLUDE`, `SELFTEST_JOBS`, `SELFTEST_FAIL_FAST=1`, and `GATE_FIRST_SELFTESTS`; isolates per-unit `HOME`/`TMPDIR`/`GUARD_DENIAL_LOG` with APFS `clonefile` CoW; runs pure-Python & polyglot selftests in pure-Blood `bpy` (`libpython_loaded=false`) with direct OS execution for Bash scripts; and skips unchanged units via `bsqlite` in **`0.00 ms` exec** (`21.8x` warm).
  - **Linux `bwrap_pool` (`bwrap_pool.blood` + `shim.c`):** Canonical `BwrapPlan` mount-plan representation with deterministic SHA-256 keying (`plan_key_sha256`), overlapping-prefix separation (`/tmp/wt` vs `/tmp/wt2`), RO vs RW key separation, symlink escape rejection (`RC_SYMLINK_ESCAPE`), and persistent `fork`-before-`unshare(CLONE_NEWUSER|CLONE_NEWNS)` micro-workers on Linux (with live 1:1 `/usr/bin/bwrap` parity and clean Darwin-safe `RC_NON_LINUX` on macOS).
  - **Pure-Blood `btest canary` Orchestrator (`canary.blood`):** Native Blood 8-part canary driver (`links`, `fence`, `shellcheck`, `units`, `host-truth`, `candidate-smoke`, `compose`, `self-probe`; `canary --list` in **`3.78 ms` / `2.75 MB` RSS**) with strict `PARALLEL` -> `SERIAL` -> `QUIET` solo scheduling, pure-Blood `bpy` execution for `host-truth`, direct OS-tool invocation (`shellcheck`, `systemd-analyze`, `/usr/bin/bwrap`), and per-part `bsqlite` caching (**`0.00 ms` exec** warm, 1-file edit invalidates only the affected part).
- **Stage 4C (Real-Docker 269-Module Pure-Blood `bpy` + `bpy_pg` Expansion & Linux AppArmor/AOT Hardening):**
  - **`PYTHONPATH` + `src/`-Layout Auto-Discovery & Expanded `bpy_pg` (`psycopg` Wire v3):** Auto-discovers `<project-root>/src` via `pyproject.toml`, honors `PYTHONPATH`, adds full `psycopg.errors.*` SQLSTATE hierarchy (`CheckViolation`, `NotNullViolation`, `ForeignKeyViolation`, `InsufficientPrivilege`, `DeadlockDetected`, `SerializationFailure`, `LockNotAvailable`, etc.), `psycopg.adapt`, `psycopg.pq`, `conn.transaction()` savepoints, `psycopg.sql.join`/`Composed`, named `%(key)s` dict params, Postgres array/UUID OID decoding, `schema_migrations` seeding + `--pg-template-name` / `--pg-init-sql`, 128-bit `BigInt` hex masks (`0xFFFFFFFFFFFFFFFF`), and automatic `.so` C-extension fallback. Verified live against disposable Docker `pgvector:pg17` (120+ SQL migrations applied natively in pure Blood, **`16/269`** green modules / **`83`** green-module tests / **`379`** total passing tests with `libpython_loaded=false`, **`14.03 ms`** warm / **`246.4x`** on 13-module DB+non-DB batch, **`47/47`** exact 1:1 stock `pytest` parity on 8 real DB + non-DB modules).
  - **Linux `x86_64` AppArmor & Non-Interactive AOT Hardening:** `bwrap_pool` falls back to persistent `/usr/bin/bwrap` micro-workers on Ubuntu 24.04 AppArmor (`apparmor_restrict_unprivileged_userns=1`), and `bpy_aot` resolves `blood` across `BTEST_BLOOD_BIN`, `PATH`, `$HOME/.local/bin/blood`, and `$HOME/.blood/blood`.
- **Stage 5 (Pure-Blood `subprocess`, `cryptography`, Backtracking Regex, `httpx`/`urllib`/`http`, POSIX `fcntl`/`os` FD/`threading`/`tomllib`/`socket` & Full `conftest.py`):**
  - **5 Pure-Blood Pillars (`libpython_loaded=false`, `0` CPython loaded):** In-process isolated child `bpy` VM for Python/CLI `subprocess.run`/`Popen` (`0` `python3` spawns) + real OS binary execution via `std.sys.Process`; pure-Blood `cryptography` (`Fernet`+TTL, `MultiFernet`, `AESGCM`, `ChaCha20Poly1305`, `PBKDF2HMAC`, `HMAC`, `HKDF`, `Ed25519`, `zlib`/`zstd`); bounded pure-Blood backtracking regex fallback (`bpy_re_bt.blood`) for lookaheads, lookbehinds, and backreferences; pure-Blood `httpx` (`Client`/`AsyncClient`/`MockTransport`/`Headers`/`URL`), `urllib.request`, `http.client`, `http.server` (zero-deadlock in-VM loopback dispatch), and `sys.implementation`; plus real POSIX `os.open`/`fdopen`/`pipe`/`dup`/`fstat`/`scandir`, `fcntl.flock`/`lockf`, loopback TCP/UDP `socket.socket`, `threading`/`concurrent.futures`, TOML 1.0 `tomllib`, `logging`, `pydantic`, Python 3.10 `match`/`case`, recursive `argparse`, and Postgres `DATE`/`TIMESTAMPTZ` decoding.
- **Stage 6 (Cold-Build OOM Fix, Turbo Cold Docker Postgres Engine & Pure-Blood Coverage Expansion):**
  - **Cold-Build Hygiene:** Refactored all 23 monolithic functions (`1,774L` -> `<=459L`, enforced by Torture `#27`), cutting 100% cold `blood build --release -o ./btest` from a `41.7 GiB` OOM-kill (`2m48s`) down to **`27.92 s`** at **`3.12 GiB` `ru_maxrss` / `2.90 GiB` peak footprint** (`>13.4x` RSS reduction).
  - **Turbo Cold Docker Postgres (`--pg-tx-rollback` + Migration-Hashed Warm Templates + Parallel `--jobs N`):** Wraps each test on a pre-migrated worker DB in an outer `BEGIN;`, rewrites `commit()`/`rollback()`/`transaction()` to `SAVEPOINT`s, resets with a single `ROLLBACK;` + `RESET ALL` in RAM, and automatically falls back to an isolated `CREATE DATABASE ... TEMPLATE` clone on `autocommit=True`/DDL/multi-conn/role-switched RLS tests (`0` false greens). Hashes `migrations/*.sql` (+ `--pg-init-sql`) into `btest_tpl_<sha256_12>` to skip re-migrating unchanged schemas while invalidating on any 1-byte `.sql` edit, keeps pre-authenticated SCRAM-SHA-256 connections open per worker, and executes modules in parallel across `--jobs N`. Against unmodified Docker `pgvector/pgvector:pg17` (zero PG fork, `libpython_loaded=false`, `0` `python3` spawns): **`10.0x–12.4x`** faster cold on default disk PG17 (**`0.832 s` / `0.671 s`** vs **`8.332 s`** stock `pytest -n 0`, **`4.19x–5.20x`** vs `-n 8`) and **`13.4x–18.5x`** faster cold on stock `tmpfs` PG17 (**`0.362 s` / `0.263 s`** vs **`4.857 s`** stock `pytest -n 0`, **`7.55x–10.4x`** vs `-n 8`, **`8.2 MB`** footprint) on a 160-test real PG17 SQL suite.
  - **Expanded Pure-Blood `bpy` Coverage (`bpy_ast_plist.blood`):** Adds pure-Blood `ast`, XML `plistlib`, `html.parser.HTMLParser`, `decimal.Decimal`, `queue.Queue`/`LifoQueue`, `DictKeys` set views, `ExitStack` inheritance, `sys.meta_path`, and thread-safe OS FD/PG pooling — pushing real read-only full-`conftest.py` pure-Blood green modules from `47/269` (`585` tests) to **`58/270` (`761/761` tests**, exact 1:1 parity vs stock `pytest`, **`14.15 s`** cold warm-template / **`41 ms`** warm cached on `tmpfs` PG17, `libpython_loaded=false`).
- **Stage 7B (5-Tier Engine Ladder + Persistent `bpython --btest-worker` Pool + Pure-Blood `bpy_pg` Unix-Socket Bridge + Agent Superpowers):**
  - **5-Tier Engine Ladder & Persistent `bpython` Pool (`bpython_worker.blood`, `engine.blood`):** Adds `--engine bpython`, `--no-fallback` / `--strict-blood`, and `--bpython-bin` auto-discovery (`--engine auto` routes Tier 0 `bsqlite` warm cache -> Tier 1 `bpy-aot` -> Tier 2 persistent `bpython --btest-worker` multi-core JSONL pool -> Tier 3 `bpy` -> Tier 4 `embed` only when `--no-fallback` is unset). Runs `100/100` isolated modules in **`1.04 s`** with `0` leaks, `libpython_loaded=false`, and `0` `python3` spawns.
  - **Pure-Blood `bpy_pg` Unix-Socket RPC Bridge (`pg_bridge.blood`) + Zero-Repo-Write Pure-Python Shims (`bpython_shims_pkg.blood`, `bpython_shims_harness.blood`):** Exposes a per-worker `AF_UNIX` bridge (`BTEST_PG_BRIDGE`) backed by live pre-authenticated `btest.pg.PgConn` in `BEGIN`/`SAVEPOINT`/`ROLLBACK` Turbo mode with concurrent per-connection stream handlers, exact Postgres `SQLSTATE` -> `psycopg.errors.*` propagation, and automatic isolated-clone fallback. Injects pure-Python shims (`psycopg`/`psycopg_pool`, `cryptography` AES-GCM/Fernet/PBKDF2, `pydantic`, `dotenv`, `httpx`, full `conftest.py` `pytest` harness) from a content-hashed cache directory with zero target-repo writes — pushing real read-only full-`conftest.py` pure-Blood Docker `pgvector:pg17` green modules from `58/270` to **`238/270` (`88.1%`, `4.1x` jump)** with `libpython_loaded=false`, `0` `python3` spawns, and **`636/636`** (`0` false greens / `0` false reds) parity on a 40-module real DB+unit+crypto+pydantic benchmark (**`1,069x`** warm cache speedup).
  - Flake radar ignores single-line and multiline triple-quoted Python fixtures in every rule. It still checks code around triple-quoted strings. The port rule also skips lines that begin with quoted examples.
  - **Agent-First Superpowers (`fn_hash.blood`, `agent_output.blood`, `flake_radar.blood`):** Symbol-level change selection with whole-file SHA-256 pass keys, `--compact` zero-noise agent failure output (strips internal frames, one line per cause with `xN` for duplicates, then a rerun command with every original flag — **`89.4%` / `9.4x`** smaller on 12 distinct failures, **`>97%`** on duplicate failures); and `< 50 ms` static `--flake-check` / `--flake-strict` / `--flake-only` parallel-flake radar (`1,304` files scanned in `56.6 ms`, `270` files in `5.4 ms`, detecting hardcoded `/tmp` I/O paths, hardcoded ports, unguarded `os.chdir`, and module-global mutable caches; `--flake-only` runs only the static scan and exits immediately without executing tests).

## Slice 0 -> Stage 7B highlights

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
- **Pure-Blood `selftests`, Linux `bwrap_pool` & `canary`:** Read-only `132`-unit `selftests --units` discovery finishes in **7.46 ms** at **4.05 MB** RSS (**315.4x** faster than Bash); warm `bsqlite` hits execute in **0.00 ms** for both `selftests` (**21.8x**) and 8-part `canary` (**11.3x**) with `libpython_loaded=false` and `BTEST_OFF=1` stock output and exit status for `pytest` and `selftests`, with exit `78` for `shard` and `canary`.
- **Turbo cold Docker Postgres (`--pg-tx-rollback` + `--jobs N`):** Transparent `BEGIN`/`SAVEPOINT`/`ROLLBACK` isolation + migration-hashed persistent warm templates + pre-authenticated TCP workers run a 160-test real unmodified `pgvector/pgvector:pg17` SQL suite **`10.0x–12.4x`** faster cold on disk PG17 (`0.671 s` vs `8.332 s` stock `pytest -n 0`) and **`13.4x–18.5x`** faster cold on stock `tmpfs` PG17 (`0.263 s` vs `4.857 s` `-n 0` / `10.4x` vs `-n 8`, `8.2 MB` footprint, `libpython_loaded=false`).
- **Zero false greens:** `1,271/1,271` monorepo modules (`22,494` outcomes), **`238/270` (`88.1%`)** real Docker `pgvector:pg17` full-`conftest.py` pure-Blood `bpython` + `bpy_pg` green modules (`636/636` 1:1 stock `pytest` parity on 40-module real DB+unit+crypto+pydantic slice, `libpython_loaded=false`, `0` `python3` spawns, `1,069x` warm speedup), `50/50` `mutate-check`, and `45/45` `torture-check --all` in the earlier release. The current gate has 48 checks. [All measurements](BENCHMARKS.md)

## Build & Verify

On Linux x86-64, use `blood build --release --opt s -o btest` for the
13 MiB RSS target. In standalone runs of the fixtures from torture checks
22–24 (`pytest --engine bpy --no-cache --json`), this build stayed below
13 MiB across 30 runs. The default release build exceeded that target.
The full torture suite also needs `pytest` on PATH and `bpython` on PATH
or in `BTEST_BPYTHON_BIN`, with its `stdlib` directory beside the binary.

```sh
blood check && blood lint && blood test   # needs Blood 0.0.30 and a C compiler for shim.c
blood build --release -o btest            # builds the native release binary (22.5 s cold, 2.59 GiB peak footprint)
./btest doctor --e2b                      # <10 ms E2B / container cgroup & pure-Blood readiness check
./btest mutate-check                      # 50/50 mutation gauntlet (0 false greens)
./btest torture-check --all               # 48/48 adversarial torture suite
```

Run `btest --help` for engines, exit codes and environment variables, and `btest COMMAND --help` for the flags of one command (`run`, `pytest`, `shard`, `selftests`, `canary`, `cache`, `doctor`, `watch`, `discover`, `graph`, `affected`, `status`, `diff-runs`, `merge-ledgers`, `pg`, `verify-parity`, `mutate-check`, `torture-check`, `probe-darwin`, `sandbox-pool-bench`, `clone-bench`, `sig-check`).

`--platform` defaults to `linux` on Linux and `darwin` on macOS. An explicit value selects the platform rules and appears in the run ledger. In `bpy`, `sys.platform`, `platform.system()` and `platform.machine()` always describe the host running the tests.

[Architecture](DESIGN.md) · [Plan](PLAN.md) · [Status](STATUS.md) · [Benchmarks](BENCHMARKS.md)

## Local telemetry

`btelemetry` 0.4.0 appends a local JSON line with the tool, a known command
name, project directory name, elapsed time, peak RSS, stdout bytes written
by the CLI, estimated tokens and exit status. It records no arguments or
output content and sends nothing over the network.
Output written directly by a child to inherited descriptors is outside the count.

The log defaults to `$XDG_CACHE_HOME/bloodtools/telemetry.jsonl` or
`~/.cache/bloodtools/telemetry.jsonl`. Set `BLOODTOOLS_TELEMETRY_FILE` to
choose a file. Set `BLOODTOOLS_TELEMETRY=0` or `BLOODTOOLS_NO_TELEMETRY=1`
to disable recording, including in sensitive project directories.

## License

[MIT](LICENSE).
