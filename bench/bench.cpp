#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>
#include "flat_order_book.hpp"
#include "order_book.hpp"

struct Op {
    bool     is_cancel;
    Order    order;
    uint64_t cancel_id;
};

struct Result {
    uint64_t trades;
    uint64_t qty;
    uint64_t checksum;   // fingerprint of the exact sequence of trades
};

static int64_t percentile(const std::vector<int64_t>& sorted, double p) {
    size_t idx = static_cast<size_t>(p / 100.0 * (sorted.size() - 1));
    return sorted[idx];
}

template <typename Book>
Result run(const char* name, Book& book, const std::vector<Op>& ops, size_t warmup) {
    using clock = std::chrono::steady_clock;
    std::vector<int64_t> lat;
    lat.reserve(ops.size() - warmup);
    Result r{0, 0, 1469598103934665603ULL};

    auto wall0 = clock::now();
    for (size_t i = 0; i < ops.size(); ++i) {
        const Op& op = ops[i];
        std::vector<Trade> trades;

        auto t0 = clock::now();
        if (op.is_cancel) {
            book.cancel(op.cancel_id);
        } else {
            trades = book.submit(op.order);
        }
        auto t1 = clock::now();

        if (i >= warmup) {
            lat.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        }
        r.trades += trades.size();
        for (const Trade& t : trades) {
            r.qty += t.qty;
            r.checksum = (r.checksum ^ (t.maker_id * 1000003ULL +
                                        static_cast<uint64_t>(t.price) * 31ULL +
                                        static_cast<uint64_t>(t.qty))) * 1099511628211ULL;
        }
    }
    auto wall1 = clock::now();

    std::sort(lat.begin(), lat.end());
    double secs = std::chrono::duration<double>(wall1 - wall0).count();
    std::cout << "== " << name << " ==\n";
    std::cout << "wall time: " << secs << " s   throughput: "
              << static_cast<uint64_t>(ops.size() / secs) << " ops/s\n";
    std::cout << "trades: " << r.trades << "   traded qty: " << r.qty << "\n";
    std::cout << "latency ns   p50: " << percentile(lat, 50.0)
              << "   p99: "   << percentile(lat, 99.0)
              << "   p99.9: " << percentile(lat, 99.9)
              << "   max: "   << lat.back() << "\n\n";
    return r;
}

int main() {
    const size_t N      = 1'000'000;
    const size_t WARMUP = 100'000;

    // Generate all fake events BEFORE timing starts (fixed seed = same data every run)
    std::mt19937_64 rng(12345);
    std::uniform_int_distribution<int>     pct(0, 99);
    std::uniform_int_distribution<int64_t> price_off(-30, 30);
    std::uniform_int_distribution<int64_t> qty_d(1, 100);

    std::vector<Op> ops;
    ops.reserve(N);
    uint64_t next_id = 1;
    for (size_t i = 0; i < N; ++i) {
        Op op{};
        if (next_id > 1 && pct(rng) < 20) {
            op.is_cancel = true;
            std::uniform_int_distribution<uint64_t> pick(1, next_id - 1);
            op.cancel_id = pick(rng);
        } else {
            op.is_cancel = false;
            Side side = (pct(rng) < 50) ? Side::Buy : Side::Sell;
            op.order = Order{next_id++, side, 10000 + price_off(rng), qty_d(rng)};
        }
        ops.push_back(op);
    }

    OrderBook map_book;
    Result a = run("std::map book (baseline)", map_book, ops, WARMUP);

    FlatOrderBook flat_book(9900, 10100);
    Result b = run("flat array book (step 1)", flat_book, ops, WARMUP);

    bool same = (a.trades == b.trades) && (a.qty == b.qty) && (a.checksum == b.checksum);
    std::cout << (same ? "CORRECTNESS: OK (identical trades)\n"
                       : "CORRECTNESS: MISMATCH - the flat book has a bug\n");
    return same ? 0 : 1;
}