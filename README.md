# traceforge

[![CI](https://github.com/vishals-3/traceforge/actions/workflows/ci.yml/badge.svg)](https://github.com/vishals-3/traceforge/actions/workflows/ci.yml)

A Gorilla-compressed time-series database core in header-only C++17 — the
storage layer underneath Prometheus / InfluxDB-style metrics systems, built
from the algorithms:

- **Gorilla compression** (Facebook): delta-of-delta timestamps in 0/7/9/12/32-bit
  classes, XOR values with leading/trailing-zero window reuse
- **Label inverted index**: series selection by label equality intersection
- **Chunk sealing** at N points; out-of-order inserts sorted within the head
  chunk, writes into sealed ranges rejected instead of corrupting history
- **Queries**: range scan, count/sum/min/max/avg, counter `rate()` with reset
  handling, bucketed downsampling (rollups)
- **Retention** by dropping sealed chunks; **binary persistence** save/load

## Measured (this machine, 1M points, 100 series)

| workload | appends/s | sealed bytes/pt (raw = 16) |
|---|---|---|
| smooth sine gauges | ~1.36M | 6.72 |
| random 2-decimal values | ~1.65M | 7.45 |

Full-range aggregate over 100 series × 10k points: ~165 ms (decode-bound).
Gorilla's published ~1.37 bytes/pt assumes regular scrape intervals and
slowly-changing values; these workloads are deliberately less friendly
(full-precision doubles), hence the higher numbers — reported as measured.

## Build / test

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
./build/test_tsdb && ./build/bench
```

## Honest limits

Single-threaded, in-memory index, no WAL (persistence is whole-DB snapshot),
no regex label matchers, no histogram/sketch types, equality selectors only.
See ARCHITECTURE.md.
