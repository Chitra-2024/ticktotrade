# TickToTrade

A miniature electronic-trading stack in C++20, built to measure where the microseconds go.
An exchange simulator publishes binary market data over UDP, a trading engine keeps its own order book,
slices a large parent order with a TWAP algorithm, passes every order through pre-trade risk checks,
and sends it back over TCP. Every stage is timestamped, and the order book was optimized one change
at a time with a measured result for each step.

## Architecture

    exchange thread                                     trader thread
    ----------------                                    -----------------------------------------------
    order flow generator                                UDP receive -> sequence check -> parse (zero-copy)
    matching engine (pool order book) --UDP market data--> apply to own order book (pool order book)
    TCP order server  <------------- TCP orders / fills -- TWAP algo -> pre-trade risk -> order gateway
                                                        timestamps at every stage (rdtsc)

## Build and run

    g++ -std=c++20 -O2 -pthread -Iinclude app/demo.cpp -o demo -lws2_32     (Windows; drop -lws2_32 on Linux)
    demo.exe                  normal run: TWAP slices a 3000-share buy
    demo.exe --bad            deliberately bad orders: risk checks reject them, kill switch trips
    demo.exe --drop 50        drops every 50th UDP datagram: feed handler reports sequence gaps
    g++ -std=c++20 -O2 -Iinclude src/order_book.cpp src/flat_order_book.cpp bench/bench.cpp -o bench
    CMake build is also provided (see CMakeLists.txt).

## Results (Windows laptop, 8 hardware threads)

### Order book optimization ladder (1M operations, medians of 3 runs)

| Step | Change | ops/s | p99 (ns) | p99.9 (ns) | max |
|---|---|---|---|---|---|
| 0 | std::map levels, std::list queues, unordered_map index | 5.42 M | 500 | 1400 | 1.5-1.8 ms |
| 1 | Flat array by price tick, cached best bid/ask | 5.72 M | 500 | 1400 | 1.5-1.9 ms |
| 2 | Preallocated pool, no allocation | 13.09 M | 200 | 300 | 0.07-0.13 ms |
| 6 | Step 2 + -O3 -march=native -flto | 13.01 M | 200 | 300 | 0.11 ms |

All books are checked against each other: identical trades (count, quantity and a checksum of the exact
sequence). The flat array alone gave about 5%; removing allocation gave 2.3x on top. The tree was not
the bottleneck, allocation was.

### Thread handoff (578,545 messages at 1 per microsecond; latency measured from the scheduled send time)

| Handoff | p50 | p99 | p99.9 | max |
|---|---|---|---|---|
| mutex + deque | 13,000 ns | 2.2 ms | 3.1 ms | 3.5 ms |
| lock-free SPSC ring buffer | 100 ns | 4.2 ms | 5.5 ms | 5.9 ms |
| SPSC, threads pinned to cores | 300 ns | 12.4 ms | 16.7 ms | 17.2 ms |

The lock-free queue improved the median about 130x. The millisecond tails are operating-system
scheduling stalls on a shared laptop and no queue design removes them. Pinning did not help here.

### Live demo (239,094 market-data messages in 10 s)

| Measurement | p50 | p99 | p99.9 |
|---|---|---|---|
| Feed handler (datagram in hand -> book updated) | 56 ns | 837 ns | 1.9 us |
| UDP loopback transit | 5.7 us | 183 us | 6.5 ms |
| Tick-to-trade (datagram in -> order sent), 9 samples | 41 us | - | - |

Tick-to-trade stage medians: parse 29 ns, book update 27 ns, decision 168 ns, risk 303 ns,
TCP send 40.5 us. The system call dominates; this is why real low-latency firms use kernel bypass.
Execution quality: parent BUY 3000 filled 100% at an average within +1.4 ticks of the interval VWAP.

## Design decisions

- Prices are int64 ticks, never doubles: exact comparison, and usable as array indexes.
- Price-time priority: each price level is a FIFO queue; levels are sorted by price.
- Pool order book: orders live in one preallocated array linked by indices, free list for reuse,
  order-id lookup is an array index. No allocation on the hot path.
- SPSC ring buffer: one producer, one consumer, so no lock is needed. Release/acquire ordering publishes
  each slot. Head and tail sit on separate 64-byte cache lines to avoid false sharing.
- UDP for market data (a stale tick is worthless, retransmitting would add delay), TCP for orders
  (must not be lost or reordered). TCP_NODELAY so small orders are not held back by Nagle's algorithm.
- Sequence numbers on every market-data message detect loss.
- Latency is measured with CPU cycle counters (rdtsc, calibrated against steady_clock) because
  steady_clock ticks in 100 ns steps on Windows. Benchmark latency is measured from the scheduled
  send time so that stalls are not hidden (coordinated omission).
- Pre-trade risk: order size cap, price band around mid, max position, orders per second, kill switch.
  Cheap compares only; no allocation, no locks. The kill switch also trips on a feed gap.

## Testing

- Unit tests for the order book (add, cancel, exact and partial fills, FIFO, multi-level sweep).
- Differential test: map, flat and pool books must produce identical trades over 1M random operations.
- Replay check: the trader's book rebuilt from the market-data stream must equal the exchange's book.
- ASan, UBSan and TSan runs were clean.

## Limitations

- Feed gaps are detected and trading is halted, but there is no snapshot recovery yet.
- Orders are immediate-or-cancel; the algorithm only buys; one parent order at a time.
- Fixed price range, fixed maximum order id and pool size.
- Binary protocol assumes the same byte order on both ends.
- UDP unicast on loopback, not multicast. Synthetic order flow, not real market data.
- The zero-copy parse casts received bytes to a struct; production code would use memcpy or a packed struct.
- Not run on a cloud VM and no CI/Docker setup yet.

## Files

| File | Purpose |
|---|---|
| include/order_book.hpp, src/order_book.cpp | Baseline order book (std::map) |
| include/flat_order_book.hpp, src/flat_order_book.cpp | Flat-array order book |
| include/pool_order_book.hpp | Allocation-free order book (used by the demo) |
| include/messages.hpp | Market-data message format and apply() |
| include/spsc_queue.hpp, mutex_queue.hpp | Queues for the handoff benchmark |
| include/net.hpp, wire.hpp | Sockets and the order-entry protocol |
| include/risk.hpp | Pre-trade risk checks and kill switch |
| include/clock.hpp, affinity.hpp | Timing and thread pinning |
| bench/bench.cpp, bench/pipeline.cpp | Order-book and handoff benchmarks |
| app/demo.cpp | Exchange simulator plus trading engine |