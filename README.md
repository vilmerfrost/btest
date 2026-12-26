<picture>
  <source media="(prefers-color-scheme: dark)" srcset="logo/wordmark-dark.svg">
  <img src="logo/wordmark-light.svg" alt="btest" height="56">
</picture>

btest runs Python and Blood test suites in a single native [Blood](https://blood-lang.org) binary without spawning child `python3` processes, keeping real OS kernel probes (macOS Seatbelt, Linux namespaces/`bwrap`, `sigaction`) and copy-on-write fixtures intact. Set `BTEST_OFF=1` to fall back to stock `python3`.

Early work: parallel discovery, transitive `bsqlite` skip caching, dynamic `libpython` embedding, `VExec` in-process Python subprocess routing, macOS Seatbelt micro-probes, APFS `clonefile` fixtures, differential `--verify-parity` and `mutate-check` are in place (Slice 1 core, 100% parity across 432 real tests with 0 false greens). Multi-core module execution and in-process `git` routing are next, so keep stock `python3` installed.

## Slice 0 numbers

Measured on Apple Silicon macOS with a 640 KB release binary (Blood 0.0.23) against a 1,269-file, 17,041-test Python repository, strictly read-only. Shorter bars are better. Each panel uses its own scale.

<!-- picture -->
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/numbers-dark.svg">
  <img src="docs/numbers-light.svg" alt="50 macOS Seatbelt probes: btest 218 ms (4.3 ms/probe, 0 python3 spawned), sandbox-exec + python3 751 ms (15.0 ms/probe). Isolated fixture setup per fixture: btest 0.46 ms (APFS clonefile CoW), git init + bootstrap ~400 ms." width="760">
</picture>
<!-- end picture -->

Full repository scan, 17,058 test-method discovery, FNV-1a content hashing and import extraction ran in 20.3 ms warm across 10 cores with 100% module parity (`1269/1269` macOS, `1123/1123` Linux). Seatbelt probes were 3.4x faster with zero `python3` spawns and 100% kernel `EPERM`/allow parity; APFS `clonefile` clones took 23 ms for 50 fixtures. On differential execution parity, `btest` matched stock `python3` on 432 of 432 real tests (0 false greens, 0 false reds) and caught 25 of 25 deliberate defects in `btest mutate-check`, with warm `bsqlite` cache hits finishing a 48-test module in 93.7 ms (`21 MB` RSS) without booting `libpython`. [All measurements](BENCHMARKS.md)

## Build

```sh
blood check && blood test          # needs Blood 0.0.23 and a C compiler for shim.c
blood build --release -o btest     # builds the native binary
```

Run `btest --help` to list subcommands (`run`, `discover`, `graph`, `verify-parity`, `mutate-check`, `probe-darwin`, `clone-bench`, `sig-check`).

[Architecture](DESIGN.md) · [Plan](PLAN.md) · [Status](STATUS.md) · [Benchmarks](BENCHMARKS.md)

## License

[MIT](LICENSE).
