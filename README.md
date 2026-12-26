<picture>
  <source media="(prefers-color-scheme: dark)" srcset="logo/wordmark-dark.svg">
  <img src="logo/wordmark-light.svg" alt="btest" height="56">
</picture>

btest runs Python and Blood test suites in a single native [Blood](https://blood-lang.org) binary without spawning child `python3` processes, keeping real OS kernel probes (macOS Seatbelt, Linux namespaces/`bwrap`, `sigaction`) and copy-on-write fixtures intact. Set `BTEST_OFF=1` to fall back to stock `python3`.

Early work: discovery, parity checks, macOS Seatbelt micro-probes, APFS `clonefile` fixtures and `sigaction` hashing are in place (Slice 0). The embedded `libpython` zero-spawn runner is next, so keep stock `python3` installed.

## Slice 0 numbers

Measured on Apple Silicon macOS with a 640 KB release binary (Blood 0.0.23) against a 1,269-file, 17,041-test Python repository, strictly read-only. Shorter bars are better. Each panel uses its own scale.

<!-- picture -->
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/numbers-dark.svg">
  <img src="docs/numbers-light.svg" alt="50 macOS Seatbelt probes: btest 218 ms (4.3 ms/probe, 0 python3 spawned), sandbox-exec + python3 751 ms (15.0 ms/probe). Isolated fixture setup per fixture: btest 0.46 ms (APFS clonefile CoW), git init + bootstrap ~400 ms." width="760">
</picture>
<!-- end picture -->

Full repository scan, 17,041 test-method discovery and FNV-1a content hashing ran in 84 ms warm (219 ms cold, single-threaded) with 100% module parity on macOS (`1269/1269`) and Linux manifest filtering (`1123/1123`, 84 ms). Seatbelt probes were 3.4x faster with zero `python3` spawns and 100% kernel `EPERM`/allow parity; APFS `clonefile` clones took 23 ms for 50 fixtures. End-to-end zero-subprocess test execution is pending Slice 1. [All measurements](BENCHMARKS.md)

## Build

```sh
blood check && blood test          # needs Blood 0.0.23 and a C compiler for shim.c
blood build --release -o btest     # builds a ~640 KB native binary
```

Run `btest --help` to list the Slice 0 subcommands (`discover`, `verify-parity`, `probe-darwin`, `clone-bench`, `sig-check`).

[Architecture](DESIGN.md) · [Plan](PLAN.md) · [Status](STATUS.md) · [Benchmarks](BENCHMARKS.md)

## License

[MIT](LICENSE).
