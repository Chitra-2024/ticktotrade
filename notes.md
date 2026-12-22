# TickToTrade: measured results

Machine: my Windows laptop, 8 hardware threads. 1,000,000 operations (80% new orders, 20% cancels),
fixed random seed, 100,000 warm-up operations not measured. Each setting run 3 times; numbers are medians.
Timer: std::chrono::steady_clock (100 ns resolution on Windows), so p50/p99 are coarse.

## Optimization ladder (single-threaded order book)

| Step | Change | Throughput (ops/s) | p99 (ns) | p99.9 (ns) | max |
|---|---|---|---|---|---|
| 0 | std::map levels, std::list queues, unordered_map id index | 5.42 M | 500 | 1400 | 1.5-1.8 ms |
| 1 | Flat array indexed by price tick, cached best bid/ask | 5.72 M (+5%) | 500 | 1400 | 1.5-1.9 ms |
| 2 | Preallocated pool, index-linked queues, array id lookup (no allocation) | 13.09 M (2.4x vs step 0) | 200 | 300 | 0.07-0.13 ms |
| 6 | Step 2 + -O3 -march=native -flto | 13.01 M (no change) | 200 | 300 | 0.11 ms |

Correctness check: all books produce identical trades (625306 trades, 15945817 qty, identical checksum
of the trade sequence), plus a pipeline check that a listener's rebuilt book equals the exchange's book.
ASan, UBSan and TSan runs were clean.

## Pipeline: exchange thread -> queue -> trader thread (578,545 messages, 1 message per microsecond)

Latency = scheduled send time -> trader's book updated (measured from the schedule, to avoid
coordinated omission).

| Handoff | p50 | p99 | p99.9 | max |
|---|---|---|---|---|
| mutex + deque | 13,000 ns | 2.2 ms | 3.1 ms | 3.5 ms |
| lock-free SPSC ring buffer | 100 ns | 4.2 ms | 5.5 ms | 5.9 ms |
| SPSC + threads pinned to cores 2 and 4 | 300 ns | 12.4 ms | 16.7 ms | 17.2 ms |

## Findings

1. The tree was not the bottleneck. Replacing std::map with a flat array gave about 5%. Removing
   allocation (std::list nodes and unordered_map) gave 2.3x on top. Lesson: measure before optimizing;
   my first guess was wrong.
2. Removing allocation also cut tail latency: p99.9 went from 1400 ns to 300 ns and the worst case
   from ~1.5 ms to ~0.1 ms.
3. The lock-free queue improved the median about 130x (13 us -> 100 ns), but millisecond tails remain
   for every variant. That is operating-system scheduling stalls on a shared laptop, which no data
   structure removes. This is why trading firms use isolated cores, kernel bypass and colocation.
4. Thread pinning did not help on Windows (worse tail in this run). A pinned thread cannot be moved
   away from a busy core.
5. Compiler flags (-O3, -march=native, LTO) gave nothing measurable on the pool book.

## Limits and honest notes

- Windows steady_clock has 100 ns resolution, so sub-100 ns values show as 0. The live demo uses
  rdtsc (CPU cycle counter), calibrated against steady_clock at startup.
- Single run for the pipeline test; tails vary a lot from run to run on a laptop.
- Flat and pool books support a fixed price range and (pool) a fixed maximum order id and pool size.
- Order flow is synthetic, not real market data.
- Ladder steps 4 (zero-copy parse) and 7 (hot-path hygiene) are implemented in the demo but not
  benchmarked separately.