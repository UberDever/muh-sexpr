# Parser benchmark history

The same `BenchmarkStress` harness ran on the original checkout and each
successive parser feature. The final working tree was subsequently recorded
as `5e0781a` with the measured production code.
Each revision was compiled once with Go 1.27.4 on Linux/amd64, Intel Xeon
Platinum 8573C. Each supported case ran in eight separate processes with
`-cpu=1` and 150 ms of target time per case. The runner rotated revision order
between rounds. These are elapsed-time medians on this machine.

| Column | Revision | Format |
| --- | --- | --- |
| Initial | `ef4ea44` | Groups, sized elements, braced and framed chunks |
| Symbols | `19c6c97` | Bare symbols and compact muh-json fields |
| Sigils | `23c9449` | Tagged groups and chunks |
| Revised | `5e0781a` | Braces in symbols, spelling-aware chunks, colon-prefixed muh-json scalars |

## Findings

- Traversing the same 283,033 bytes took **13.6% longer** from Symbols to Sigils
  (benchstat p=0.003), then **11.6% less time** from Sigils to Revised
  (p=0.010). Revised was **11.1% slower** than Initial (p=0.001).
- Tree construction went from **237,536 to 269,008 allocated bytes** per
  document when sigils arrived, at the same **1,550 allocations**. Revised
  retained that increase. The cursor used **72 bytes in two allocations**
  throughout. Skipping the sized records allocated zero bytes on all revisions.
- For 1,024 small muh-json records the wire sizes were **71,084 → 59,820 →
  60,845 → 61,869 bytes**. Revised encoded them **9.2% faster** than Initial
  (p=0.038). The higher median decode time for this fixture was inconclusive
  (p=0.083). Deeply nested muh-json did show a decode slowdown of **17.5%**
  (p=0.005).
- On Revised, scanning the 8 MiB payload took about **0.37 ms** with a single
  quote sentinel and **12.25 ms** with repeated near-matches for a multibyte
  sentinel. The sized case took **49 ns**. It locates the payload by length
  and returns a borrowed slice; it does not traverse its bytes.

## Timing by case

All values below are **microseconds per operation**. A dash means the revision
does not support that wire spelling. Fixed-wire cases hold input bytes constant.
Feature cases also hold bytes constant within each row. The muh-json cases hold
Go values constant and use each revision's actual encoder and decoder.

| Workload | Initial | Symbols | Sigils | Revised |
| --- | ---: | ---: | ---: | ---: |
| CoreEncode | 39.181 | 43.904 | 46.846 | 43.745 |
| Feature/Braces/Mixed/Cursor | 73.532 | 79.05 | 90.552 | — |
| Feature/Braces/Mixed/SkipSized | 9.116 | 10.562 | 11.146 | — |
| Feature/Braces/Mixed/Tree | 228.113 | 263.668 | 275.73 | — |
| Feature/Braces/Scan8MiB | 8,907.017 | 8,744.257 | 9,949.975 | — |
| Feature/Sigils/Mixed/Cursor | — | — | 90.212 | 83.365 |
| Feature/Sigils/Mixed/SkipSized | — | — | 11.385 | 10.673 |
| Feature/Sigils/Mixed/Tree | — | — | 260.972 | 257.873 |
| Feature/Symbols/Mixed/Cursor | — | 80.037 | 89.666 | 82.319 |
| Feature/Symbols/Mixed/SkipSized | — | 10.627 | 11.412 | 10.249 |
| Feature/Symbols/Mixed/Tree | — | 253.135 | 255.276 | 242.1 |
| Feature/Symbols/Scan8MiB | — | 17,068.187 | 16,732.852 | 14,050.93 |
| FixedWire/Mixed/Cursor | 79.401 | 87.838 | 99.804 | 88.213 |
| FixedWire/Mixed/SkipSized | 10.2 | 10.385 | 11.203 | 10.178 |
| FixedWire/Mixed/Tree | 241.327 | 257.375 | 274.817 | 247.264 |
| FixedWire/Scan8MiB/MultiByteSentinel | 12,196.698 | 12,942.168 | 13,145.948 | 12,249.952 |
| FixedWire/Scan8MiB/Sentinel | 367.713 | 402.53 | 408.357 | 372.425 |
| FixedWire/Scan8MiB/Sized | 0.048 | 0.053 | 0.057 | 0.049 |
| MuhJSON/Nested/Decode | 45.299 | 51.597 | 53.689 | 53.208 |
| MuhJSON/Nested/Encode | 29.049 | 33.026 | 32.291 | 30.614 |
| MuhJSON/Records/Decode | 1,131.81 | 1,284.225 | 1,397.899 | 1,303.802 |
| MuhJSON/Records/Encode | 804.557 | 887.091 | 853.671 | 730.682 |
| MuhJSON/Text/Decode | 289.211 | 322.164 | 316.573 | 304.877 |
| MuhJSON/Text/Encode | 346.904 | 367.233 | 369.82 | 346.724 |
| Reject/MissingSentinel | 30.587 | 30.166 | 32.514 | 32.218 |
| Reject/TruncatedSized | 0.29 | 0.318 | 0.309 | 0.308 |

## Replaying a comparison

Use `scripts/bench-revisions.sh` with two or more refs and a fresh output
directory. `WORKTREE` includes local changes. Each output file is benchstat
input with time, allocated bytes, allocation count, and wire size. The runner
copies the current harness onto every revision; run it from the commit that
introduced this suite to reproduce this fixture version.

```sh
COUNT=8 BENCHTIME=150ms scripts/bench-revisions.sh /tmp/muh-history ef4ea44 19c6c97 23c9449 5e0781a
benchstat initial=/tmp/muh-history/01.txt revised=/tmp/muh-history/04.txt
benchstat sigils=/tmp/muh-history/03.txt revised=/tmp/muh-history/04.txt
```

[Raw samples and pairwise benchstat comparisons](benchmark-samples.zip)
