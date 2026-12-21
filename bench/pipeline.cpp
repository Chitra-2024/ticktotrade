// Pipeline benchmark: an "exchange" thread publishes market-data messages at a fixed rate,
// a "trader" thread receives them and updates its own copy of the order book.
// We measure end-to-end latency: scheduled send time -> book updated.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include "affinity.hpp"
#include "messages.hpp"
#include "mutex_queue.hpp"
#include "pool_order_book.hpp"
#include "spsc_queue.hpp"

static constexpr int64_t MIN_PRICE = 9900;
static constexpr int64_t MAX_PRICE = 10100;

static inline int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Run random orders through a real matching book and record what the exchange would publish.
static std::vector<Msg> generate_messages(size_t n_ops, PoolOrderBook& exchange) {
    std::mt19937_64 rng(12345);
    std::uniform_int_distribution<int>     pct(0, 99);
    std::uniform_int_distribution<int64_t> price_off(-30, 30);
    std::uniform_int_distribution<int64_t> qty_d(1, 100);

    std::vector<Msg> msgs;
    msgs.reserve(n_ops * 2);
    uint64_t seq = 1, next_id = 1;
    for (size_t i = 0; i < n_ops; ++i) {
        if (next_id > 1 && pct(rng) < 20) {
            std::uniform_int_distribution<uint64_t> pick(1, next_id - 1);
            const uint64_t id = pick(rng);
            if (exchange.cancel(id)) {
                msgs.push_back(Msg{seq++, 0, id, 0, 0, MsgType::Cancel, Side::Buy});
            }
        } else {
            const Side side = (pct(rng) < 50) ? Side::Buy : Side::Sell;
            const Order o{next_id++, side, 10000 + price_off(rng), qty_d(rng)};
            int64_t remaining = o.qty;
            exchange.submit(o, [&](const Trade& t) {
                msgs.push_back(Msg{seq++, 0, t.maker_id, t.price, t.qty, MsgType::Trade, o.side});
                remaining -= t.qty;
            });
            if (remaining > 0) {
                msgs.push_back(Msg{seq++, 0, o.id, o.price, remaining, MsgType::Add, o.side});
            }
        }
    }
    return msgs;
}

static bool same_book(const PoolOrderBook& a, const PoolOrderBook& b) {
    int64_t pa = 0, pb = 0;
    const bool a_bid = a.best_bid(pa), b_bid = b.best_bid(pb);
    if (a_bid != b_bid || (a_bid && pa != pb)) return false;
    const bool a_ask = a.best_ask(pa), b_ask = b.best_ask(pb);
    if (a_ask != b_ask || (a_ask && pa != pb)) return false;
    for (int64_t p = MIN_PRICE; p <= MAX_PRICE; ++p) {
        if (a.qty_at(Side::Buy, p) != b.qty_at(Side::Buy, p)) return false;
        if (a.qty_at(Side::Sell, p) != b.qty_at(Side::Sell, p)) return false;
    }
    return true;
}

static int64_t percentile(const std::vector<int64_t>& sorted, double p) {
    return sorted[static_cast<size_t>(p / 100.0 * (sorted.size() - 1))];
}

template <typename Queue>
void run_pipeline(const char* name, const std::vector<Msg>& msgs, size_t n_ops,
                  int64_t interval_ns, bool pin, unsigned prod_cpu, unsigned cons_cpu,
                  const PoolOrderBook& exchange) {
    const size_t total  = msgs.size();
    const size_t warmup = std::min<size_t>(100000, total / 10);

    Queue q;
    PoolOrderBook client(MIN_PRICE, MAX_PRICE, n_ops, n_ops);
    std::vector<int64_t> lat;
    lat.reserve(total - warmup);

    std::thread consumer([&] {
        if (pin) pin_thread(cons_cpu);
        Msg m{};
        size_t got = 0;
        while (got < total) {
            if (!q.pop(m)) continue;                       // nothing yet: keep polling
            apply(client, m);
            const int64_t done = now_ns();
            if (got >= warmup) lat.push_back(done - m.send_ts);
            ++got;
        }
    });
    std::thread producer([&] {
        if (pin) pin_thread(prod_cpu);
        const int64_t start = now_ns() + 2'000'000;        // begin 2 ms from now
        for (size_t i = 0; i < total; ++i) {
            const int64_t due = start + static_cast<int64_t>(i) * interval_ns;
            while (now_ns() < due) {}                      // busy-wait for the scheduled time
            Msg m = msgs[i];
            m.send_ts = due;                               // latency counts from the SCHEDULED time
            while (!q.push(m)) {}
        }
    });
    producer.join();
    consumer.join();

    std::sort(lat.begin(), lat.end());
    std::cout << "== " << name << " ==\n";
    std::cout << "messages: " << total << "   interval: " << interval_ns << " ns\n";
    std::cout << "latency ns   p50: " << percentile(lat, 50.0)
              << "   p99: "   << percentile(lat, 99.0)
              << "   p99.9: " << percentile(lat, 99.9)
              << "   max: "   << lat.back() << "\n";
    std::cout << (same_book(client, exchange) ? "book check: OK (trader's book == exchange's book)\n\n"
                                              : "book check: MISMATCH\n\n");
}

int main(int argc, char** argv) {
    const size_t  n_ops       = (argc > 1) ? static_cast<size_t>(std::stoull(argv[1])) : 500'000;
    const int64_t interval_ns = (argc > 2) ? std::stoll(argv[2]) : 1000;   // 1000 ns = 1M msgs/s

    const unsigned hw = std::thread::hardware_concurrency();
    const unsigned prod_cpu = (hw >= 6) ? 2 : (hw >= 4 ? 1 : 0);
    const unsigned cons_cpu = (hw >= 6) ? 4 : (hw >= 4 ? 3 : 1);
    std::cout << "hardware threads: " << hw << "   pin: producer->cpu " << prod_cpu
              << ", consumer->cpu " << cons_cpu << "\n\n";

    PoolOrderBook exchange(MIN_PRICE, MAX_PRICE, n_ops, n_ops);
    const std::vector<Msg> msgs = generate_messages(n_ops, exchange);

    run_pipeline<MutexQueue<Msg>>("handoff: mutex + deque queue", msgs, n_ops, interval_ns,
                                  false, prod_cpu, cons_cpu, exchange);
    run_pipeline<SpscQueue<Msg, 65536>>("step 3: lock-free SPSC ring buffer", msgs, n_ops, interval_ns,
                                        false, prod_cpu, cons_cpu, exchange);
    run_pipeline<SpscQueue<Msg, 65536>>("step 5: SPSC + threads pinned to cores", msgs, n_ops, interval_ns,
                                        true, prod_cpu, cons_cpu, exchange);
    return 0;
}