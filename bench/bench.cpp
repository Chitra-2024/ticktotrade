#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>
#include "order_book.hpp"

// One fake "event": either a new order or a cancel request.
struct Op {
    bool     is_cancel;
    Order    order;      // used when is_cancel == false
    uint64_t cancel_id;  // used when is_cancel == true
};

static int64_t percentile(const std::vector<int64_t>& sorted, double p) {
    size_t idx = static_cast<size_t>(p / 100.0 * (sorted.size() - 1));
    return sorted[idx];
}

int main() {
    const size_t N      = 1'000'000;  // total operations
    const size_t WARMUP = 100'000;    // not measured

    // ---- Step A: generate all fake events BEFORE timing starts ----
    std::mt19937_64 rng(12345);                       // fixed seed = same data every run
    std::uniform_int_distribution<int>     pct(0, 99);
    std::uniform_int_distribution<int64_t> price_off(-30, 30);
    std::uniform_int_distribution<int64_t> qty_d(1, 100);

    std::vector<Op> ops;
    ops.reserve(N);
    uint64_t next_id = 1;
    for (size_t i = 0; i < N; ++i) {
        Op op{};
        if (next_id > 1 && pct(rng) < 20) {           // 20% cancels
            op.is_cancel = true;
            std::uniform_int_distribution<uint64_t> pick(1, next_id - 1);
            op.cancel_id = pick(rng);
        } else {                                      // 80% new orders
            op.is_cancel = false;
            Side side = (pct(rng) < 50) ? Side::Buy : Side::Sell;
            op.order = Order{next_id++, side, 10000 + price_off(rng), qty_d(rng)};
        }
        ops.push_back(op);
    }

    // ---- Step B: run them through the book, timing each one ----
    using clock = std::chrono::steady_clock;
    OrderBook book;
    std::vector<int64_t> lat;                         // latency of each op, in nanoseconds
    lat.reserve(N - WARMUP);
    uint64_t trade_count = 0, traded_qty = 0;

    auto wall0 = clock::now();
    for (size_t i = 0; i < N; ++i) {
        const Op& op = ops[i];
        std::vector<Trade> trades;

        auto t0 = clock::now();
        if (op.is_cancel) {
            book.cancel(op.cancel_id);
        } else {
            trades = book.submit(op.order);
        }
        auto t1 = clock::now();

        if (i >= WARMUP) {
            lat.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        }
        trade_count += trades.size();
        for (const Trade& t : trades) traded_qty += t.qty;
    }
    auto wall1 = clock::now();

    // ---- Step C: report ----
    std::sort(lat.begin(), lat.end());
    double secs = std::chrono::duration<double>(wall1 - wall0).count();

    std::cout << "ops: " << N << "  (warmup " << WARMUP << " not measured)\n";
    std::cout << "wall time: " << secs << " s   throughput: "
              << static_cast<uint64_t>(N / secs) << " ops/s\n";
    std::cout << "trades: " << trade_count << "   traded qty: " << traded_qty << "\n";
    std::cout << "latency ns   p50: " << percentile(lat, 50.0)
              << "   p99: "   << percentile(lat, 99.0)
              << "   p99.9: " << percentile(lat, 99.9)
              << "   max: "   << lat.back() << "\n";
    return 0;
}