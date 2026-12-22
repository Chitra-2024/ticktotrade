// TickToTrade live demo: an exchange simulator and a trading engine talking over real sockets.
//   exchange thread --UDP market data--> trader thread (feed handler -> book -> TWAP -> risk)
//   exchange thread <--TCP orders/fills-- trader thread
#include "net.hpp"   // must come first (winsock2.h has to be included before windows.h)
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <random>
#include <string_view>
#include <thread>
#include <vector>
#include "affinity.hpp"
#include "clock.hpp"
#include "messages.hpp"
#include "pool_order_book.hpp"
#include "risk.hpp"
#include "wire.hpp"

namespace {

constexpr int64_t  MIN_PRICE = 9900;
constexpr int64_t  MAX_PRICE = 10100;
constexpr uint16_t MD_PORT   = 41001;   // UDP market data
constexpr uint16_t OE_PORT   = 41002;   // TCP order entry
constexpr int64_t  MAX_SPREAD_TICKS = 3;

struct Config {
    double  seconds        = 10.0;
    int64_t orders_per_sec = 20000;
    int     drop_every     = 0;        // 0 = never drop; N = silently drop every Nth datagram
    bool    inject_bad     = false;    // send deliberately bad orders to show the risk checks
    bool    pin            = false;    // pin the two threads to separate cores
    int64_t parent_qty     = 3000;
    int     slices         = 10;
};

std::atomic<bool> g_flow_done{false};
std::atomic<bool> g_trader_done{false};
const int64_t g_t0 = now_ns();
double elapsed_s() { return static_cast<double>(now_ns() - g_t0) / 1e9; }

void pick_cpus(unsigned& a, unsigned& b) {
    const unsigned hw = std::thread::hardware_concurrency();
    a = (hw >= 6) ? 2 : (hw >= 4 ? 1 : 0);
    b = (hw >= 6) ? 4 : (hw >= 4 ? 3 : 1);
}

// ------------------------------------------------------------------------------------
// Exchange simulator
// ------------------------------------------------------------------------------------
void exchange_thread(const Config& cfg, sock_t md_send, sock_t listener) {
    unsigned cpu_a = 0, cpu_b = 0;
    pick_cpus(cpu_a, cpu_b);
    if (cfg.pin) pin_thread(cpu_a);

    sock_t oe = tcp_accept(listener);              // wait for the trader to connect
    set_nonblocking(oe);
    const sockaddr_in md_addr = loopback_addr(MD_PORT);

    const size_t n_ops = static_cast<size_t>(cfg.seconds * static_cast<double>(cfg.orders_per_sec));
    PoolOrderBook book(MIN_PRICE, MAX_PRICE, n_ops + 1000, n_ops + 1000);

    uint64_t seq = 1, next_id = 1, datagrams = 0, dropped = 0, client_orders = 0;

    // Publish one market-data message over UDP (optionally "losing" some on purpose).
    auto publish = [&](Msg m) {
        m.seq     = seq++;
        m.send_ts = now_ns();
        ++datagrams;
        if (cfg.drop_every > 0 && datagrams % static_cast<uint64_t>(cfg.drop_every) == 0) {
            ++dropped;
            return;
        }
        sendto(md_send, reinterpret_cast<const char*>(&m), sizeof(m), 0,
               reinterpret_cast<const sockaddr*>(&md_addr), sizeof(md_addr));
    };

    auto send_report = [&](uint8_t type, uint8_t side, uint32_t cid, int64_t price, int64_t qty, int64_t leaves) {
        ExecReport r;
        std::memset(&r, 0, sizeof(r));
        r.type = type; r.side = side; r.client_id = cid; r.price = price; r.qty = qty; r.leaves = leaves;
        tcp_send_all(oe, &r, sizeof(r));
    };

    // An order from the trader: match it immediately, report fills, cancel any leftover (IOC).
    auto handle_order = [&](const NewOrderMsg& o) {
        ++client_orders;
        const uint64_t id = next_id++;
        const Side side = (o.side == 0) ? Side::Buy : Side::Sell;
        send_report(REPORT_ACK, o.side, o.client_id, o.price, o.qty, o.qty);
        int64_t filled = 0;
        book.submit(Order{id, side, o.price, o.qty}, [&](const Trade& t) {
            filled += t.qty;
            send_report(REPORT_FILL, o.side, o.client_id, t.price, t.qty, o.qty - filled);
            publish(Msg{0, 0, t.maker_id, t.price, t.qty, MsgType::Trade, side});
        });
        if (o.qty - filled > 0) book.cancel(id);   // immediate-or-cancel: unfilled part disappears
        send_report(REPORT_DONE, o.side, o.client_id, o.price, filled, o.qty - filled);
    };

    char rbuf[256];
    size_t rlen = 0;
    auto poll_tcp = [&]() {
        const int n = static_cast<int>(recv(oe, rbuf + rlen, static_cast<int>(sizeof(rbuf) - rlen), 0));
        if (n > 0) rlen += static_cast<size_t>(n);
        while (rlen >= sizeof(NewOrderMsg)) {      // TCP is a byte stream: cut it into messages
            NewOrderMsg o;
            std::memcpy(&o, rbuf, sizeof(o));
            std::memmove(rbuf, rbuf + sizeof(o), rlen - sizeof(o));
            rlen -= sizeof(o);
            if (o.type == OE_NEW_ORDER) handle_order(o);
        }
    };

    // Background order flow from "other market participants": a price that drifts slowly,
    // mostly passive limit orders around it, some aggressive ones that trade, some cancels.
    std::mt19937_64 rng(12345);
    std::uniform_int_distribution<int>     pct(0, 99);
    std::uniform_int_distribution<int64_t> off_d(0, 9);
    std::uniform_int_distribution<int64_t> qty_d(10, 200);
    int64_t mid = 10000;

    const int64_t interval_ns = 1'000'000'000LL / cfg.orders_per_sec;
    const int64_t start = now_ns() + 500'000'000;   // give the trader half a second to get ready
    for (size_t i = 0; i < n_ops; ++i) {
        const int64_t due = start + static_cast<int64_t>(i) * interval_ns;
        while (now_ns() < due) poll_tcp();          // wait for our slot, serving the trader meanwhile

        if (pct(rng) < 1) {                         // the "true" price drifts by one tick now and then
            mid += (pct(rng) < 50) ? 1 : -1;
            mid = std::min<int64_t>(10050, std::max<int64_t>(9950, mid));
        }
        if (next_id > 1 && pct(rng) < 15) {
            std::uniform_int_distribution<uint64_t> pick(1, next_id - 1);
            const uint64_t id = pick(rng);
            if (book.cancel(id)) publish(Msg{0, 0, id, 0, 0, MsgType::Cancel, Side::Buy});
        } else {
            const Side side = (pct(rng) < 50) ? Side::Buy : Side::Sell;
            const bool aggressive = pct(rng) < 15;
            const int64_t off = std::min(off_d(rng), off_d(rng));   // more orders near the touch
            int64_t price;
            if (side == Side::Buy) price = aggressive ? mid + 1 + off / 3 : mid - 1 - off;
            else                    price = aggressive ? mid - 1 - off / 3 : mid + 1 + off;
            const Order o{next_id++, side, price, qty_d(rng)};
            int64_t remaining = o.qty;
            book.submit(o, [&](const Trade& t) {
                publish(Msg{0, 0, t.maker_id, t.price, t.qty, MsgType::Trade, o.side});
                remaining -= t.qty;
            });
            if (remaining > 0) publish(Msg{0, 0, o.id, o.price, remaining, MsgType::Add, o.side});
        }
    }
    g_flow_done.store(true);
    while (!g_trader_done.load()) poll_tcp();       // keep serving until the trader is finished

    std::printf("[exchange] background orders: %zu   datagrams published: %llu (deliberately dropped: %llu)   trader orders: %llu\n",
                n_ops, static_cast<unsigned long long>(datagrams),
                static_cast<unsigned long long>(dropped), static_cast<unsigned long long>(client_orders));
    net_close(oe);
}

// ------------------------------------------------------------------------------------
// Trader: feed handler -> book -> TWAP algo -> risk -> order gateway
// ------------------------------------------------------------------------------------
enum class OrdState { PendingNew, Acked, PartiallyFilled, Filled, Cancelled, Rejected };

const char* state_name(OrdState s) {
    switch (s) {
        case OrdState::PendingNew:      return "PendingNew";
        case OrdState::Acked:           return "Acked";
        case OrdState::PartiallyFilled: return "PartiallyFilled";
        case OrdState::Filled:          return "Filled";
        case OrdState::Cancelled:       return "Cancelled(rest)";
        case OrdState::Rejected:        return "Rejected";
    }
    return "?";
}

struct Child {
    int64_t  price    = 0;
    int64_t  qty      = 0;
    int64_t  filled   = 0;
    int64_t  notional = 0;
    OrdState st       = OrdState::PendingNew;
};

struct Stamps {        // timestamps (CPU ticks) along the tick-to-trade path
    uint64_t wire_in = 0, parsed = 0, book = 0, decision = 0, risk = 0, wire_out = 0;
};

enum class Phase { Warmup, Running, Finished };

void print_dist(const char* name, std::vector<double> v) {
    if (v.empty()) { std::printf("  %-30s (no samples)\n", name); return; }
    std::sort(v.begin(), v.end());
    auto at = [&](double p) { return v[static_cast<size_t>(p / 100.0 * static_cast<double>(v.size() - 1))]; };
    std::printf("  %-30s n=%-8zu p50 %7.0f   p99 %8.0f   p99.9 %8.0f   max %9.0f  ns\n",
                name, v.size(), at(50), at(99), at(99.9), v.back());
}

double median_of(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

void trader_thread(const Config& cfg, sock_t md_recv) {
    unsigned cpu_a = 0, cpu_b = 0;
    pick_cpus(cpu_a, cpu_b);
    if (cfg.pin) pin_thread(cpu_b);

    sock_t oe = tcp_connect(OE_PORT);
    if (oe == BAD_SOCK) { std::printf("[trader] could not connect to the exchange\n"); g_trader_done.store(true); return; }
    set_nonblocking(oe);

    const size_t cap = static_cast<size_t>(cfg.seconds * static_cast<double>(cfg.orders_per_sec)) + 1000;
    PoolOrderBook book(MIN_PRICE, MAX_PRICE, cap, cap);
    RiskGate risk(RiskConfig{cfg.parent_qty, 10, cfg.parent_qty, 20});

    // Everything below is allocated up front: nothing on the hot path allocates.
    std::vector<uint64_t> feed_ticks;   feed_ticks.reserve(cap * 2);
    std::vector<int64_t>  transit_ns;   transit_ns.reserve(cap * 2);
    std::vector<Stamps>   triggered;    triggered.reserve(static_cast<size_t>(cfg.slices) + 8);
    std::vector<Child>    children(static_cast<size_t>(cfg.slices) + 8);

    // --- feed state ---
    uint64_t expected_seq = 1, received = 0, gaps = 0, lost = 0, out_of_order = 0;
    int64_t  last_rx_ns = now_ns();

    // --- strategy state ---
    Phase    phase = Phase::Warmup;
    uint64_t warm_until = 0, start_ticks = 0, interval_ticks = 0, half_interval_ticks = 0;
    const double window_s = std::max(cfg.seconds - 3.0, 1.0);
    int      next_slice = 0;
    size_t   n_children = 0;
    int64_t  arrival_mid2 = 0;                        // 2 x mid price (stays an integer)
    int64_t  position = 0, pending = 0, total_notional = 0, vwap_notional = 0, vwap_qty = 0;
    int      outstanding = 0, rejects = 0, real_rejects = 0;
    const int64_t max_child_qty = 2 * ((cfg.parent_qty + cfg.slices - 1) / cfg.slices);

    // --- gateway receive state ---
    char   rbuf[512];
    size_t rlen = 0;
    auto poll_reports = [&]() {
        const int n = static_cast<int>(recv(oe, rbuf + rlen, static_cast<int>(sizeof(rbuf) - rlen), 0));
        if (n > 0) rlen += static_cast<size_t>(n);
        while (rlen >= sizeof(ExecReport)) {
            ExecReport r;
            std::memcpy(&r, rbuf, sizeof(r));
            std::memmove(rbuf, rbuf + sizeof(r), rlen - sizeof(r));
            rlen -= sizeof(r);
            if (r.client_id >= children.size()) continue;
            Child& c = children[r.client_id];
            if (r.type == REPORT_ACK) {
                if (c.st == OrdState::PendingNew) c.st = OrdState::Acked;
            } else if (r.type == REPORT_FILL) {
                c.filled += r.qty;
                c.notional += r.price * r.qty;
                position += r.qty;
                total_notional += r.price * r.qty;
                c.st = (c.filled >= c.qty) ? OrdState::Filled : OrdState::PartiallyFilled;
            } else if (r.type == REPORT_DONE) {
                pending -= c.qty;
                --outstanding;
                if (c.filled < c.qty) c.st = OrdState::Cancelled;
                const double avg = c.filled > 0 ? static_cast<double>(c.notional) / static_cast<double>(c.filled) : 0.0;
                std::printf("[t=%.2fs]   child #%u: filled %lld of %lld at avg %.2f -> %s\n",
                            elapsed_s(), r.client_id, static_cast<long long>(c.filled),
                            static_cast<long long>(c.qty), avg, state_name(c.st));
            }
        }
    };

    // Decide, risk-check and send one child order (called when a slice is due).
    auto send_slice = [&](Stamps& st, uint64_t due) {
        int64_t bid = 0, ask = 0;
        if (!book.best_bid(bid) || !book.best_ask(ask)) return;           // empty side: wait
        const int64_t spread = ask - bid;
        const bool overdue = st.book >= due + half_interval_ticks;
        if (spread > MAX_SPREAD_TICKS && !overdue) return;                // spread too wide: wait a little

        const int     s = next_slice;
        const int64_t slices_left = cfg.slices - s;
        const int64_t remaining   = cfg.parent_qty - position - pending;  // not yet filled or in flight
        int64_t qty   = (remaining + slices_left - 1) / slices_left;      // catches up on earlier misses
        qty = std::min(qty, max_child_qty);                               // ...but never more than 2x a normal slice
        int64_t price = ask + 1;                                          // aggressive: cross the spread
        if (cfg.inject_bad) {                                             // demo only: fat-finger orders
            if (s == 3 || s == 7) price = ask + 100;
            else if (s == 5)      qty = cfg.parent_qty * 10;
        }
        ++next_slice;
        if (qty <= 0) return;                                             // parent already fully covered

        st.decision = read_ticks();
        const int64_t mid = (bid + ask) / 2;
        const RiskResult rr = risk.check(price, qty, mid, position + pending,
                                         static_cast<int64_t>(ticks_to_ns(st.decision)));
        Child& c = children[n_children];
        c.price = price; c.qty = qty;
        const uint32_t cid = static_cast<uint32_t>(n_children++);
        if (rr != RiskResult::Ok) {
            c.st = OrdState::Rejected;
            std::printf("[t=%.2fs] RISK REJECT child #%u (BUY %lld @ %lld): %s\n", elapsed_s(), cid,
                        static_cast<long long>(qty), static_cast<long long>(price), risk_name(rr));
            ++rejects;
            if (rr != RiskResult::KillSwitch && ++real_rejects == 3) {
                risk.trip_kill_switch();
                std::printf("[t=%.2fs] KILL SWITCH tripped after 3 risk rejects: no more orders will be sent\n", elapsed_s());
            }
            return;
        }
        st.risk = read_ticks();
        NewOrderMsg o;
        std::memset(&o, 0, sizeof(o));
        o.type = OE_NEW_ORDER; o.side = 0; o.client_id = cid; o.price = price; o.qty = qty;
        tcp_send_all(oe, &o, sizeof(o));
        st.wire_out = read_ticks();
        triggered.push_back(st);
        pending += qty;
        ++outstanding;
        std::printf("[t=%.2fs] SEND child #%u: BUY %lld @ limit %lld   (bid %lld, ask %lld, spread %lld)\n",
                    elapsed_s(), cid, static_cast<long long>(qty), static_cast<long long>(price),
                    static_cast<long long>(bid), static_cast<long long>(ask), static_cast<long long>(spread));
    };

    // ---------------- main loop: busy-poll the UDP socket ----------------
    alignas(8) char buf[128];
    for (;;) {
        const int n = static_cast<int>(recvfrom(md_recv, buf, sizeof(buf), 0, nullptr, nullptr));
        if (n != static_cast<int>(sizeof(Msg))) {                 // nothing waiting: use the idle time
            poll_reports();
            if (g_flow_done.load() && outstanding == 0 && now_ns() - last_rx_ns > 300'000'000) break;
            continue;
        }
        Stamps st;
        st.wire_in = read_ticks();                                // 1. datagram is in our hands
        last_rx_ns = now_ns();
        const Msg& m = *reinterpret_cast<const Msg*>(buf);        // zero-copy parse: view the bytes as a Msg
        ++received;
        if (m.seq != expected_seq) {                              // sequence check: did we miss something?
            if (m.seq > expected_seq) {
                if (++gaps == 1) {                                // first gap: our book can no longer be trusted
                    risk.trip_kill_switch();
                    std::printf("[t=%.2fs] KILL SWITCH tripped: feed gap detected, the order book can no longer be trusted\n", elapsed_s());
                }
                lost += m.seq - expected_seq;
                if (gaps <= 5) {
                    std::printf("[t=%.2fs] FEED GAP: expected seq %llu, got %llu (%llu message(s) lost)\n",
                                elapsed_s(), static_cast<unsigned long long>(expected_seq),
                                static_cast<unsigned long long>(m.seq),
                                static_cast<unsigned long long>(m.seq - expected_seq));
                }
            } else {
                ++out_of_order;
            }
        }
        expected_seq = m.seq + 1;
        st.parsed = read_ticks();                                 // 2. parsed and checked
        apply(book, m);
        st.book = read_ticks();                                   // 3. our book is up to date
        if (feed_ticks.size() < feed_ticks.capacity()) {
            feed_ticks.push_back(st.book - st.wire_in);
            transit_ns.push_back(last_rx_ns - m.send_ts);
        }
        if (received == 1) warm_until = st.book + ns_to_ticks(1e9);

        if (phase == Phase::Running && m.type == MsgType::Trade) {   // market VWAP over the window
            vwap_notional += m.price * m.qty;
            vwap_qty += m.qty;
        }
        if (phase == Phase::Warmup) {
            int64_t b = 0, a = 0;
            if (st.book >= warm_until && book.best_bid(b) && book.best_ask(a)) {
                arrival_mid2 = a + b;
                start_ticks = st.book;
                interval_ticks = ns_to_ticks(window_s * 1e9 / cfg.slices);
                half_interval_ticks = interval_ticks / 2;
                phase = Phase::Running;
                std::printf("[t=%.2fs] PARENT ORDER started: BUY %lld over %.1fs in %d slices, arrival mid %.1f\n",
                            elapsed_s(), static_cast<long long>(cfg.parent_qty), window_s, cfg.slices,
                            static_cast<double>(arrival_mid2) / 2.0);
            }
        } else if (phase == Phase::Running) {
            if (next_slice >= cfg.slices) {
                phase = Phase::Finished;
            } else {
                const uint64_t due = start_ticks + static_cast<uint64_t>(next_slice) * interval_ticks;
                if (st.book >= due) send_slice(st, due);
            }
        }
        if ((received & 127) == 0) poll_reports();
    }

    // ---------------- report ----------------
    std::printf("\n================ TRADER REPORT ================\n");
    const double avg_fill = position > 0 ? static_cast<double>(total_notional) / static_cast<double>(position) : 0.0;
    const double arrival  = static_cast<double>(arrival_mid2) / 2.0;
    const double vwap     = vwap_qty > 0 ? static_cast<double>(vwap_notional) / static_cast<double>(vwap_qty) : 0.0;
    std::printf("Parent BUY %lld: filled %lld (%.1f%%), children sent %zu, risk rejects %d\n",
                static_cast<long long>(cfg.parent_qty), static_cast<long long>(position),
                100.0 * static_cast<double>(position) / static_cast<double>(cfg.parent_qty), triggered.size(), rejects);
    if (position > 0) {
        std::printf("Average fill price: %.2f   arrival mid: %.2f   interval VWAP: %.2f\n", avg_fill, arrival, vwap);
        std::printf("Slippage vs arrival mid: %+.2f ticks (%+.1f bps)   vs interval VWAP: %+.2f ticks\n",
                    avg_fill - arrival, (avg_fill - arrival) / arrival * 1e4, avg_fill - vwap);
    }
    std::printf("Feed: %llu messages, %llu gap(s), %llu message(s) lost, %llu out of order\n",
                static_cast<unsigned long long>(received), static_cast<unsigned long long>(gaps),
                static_cast<unsigned long long>(lost), static_cast<unsigned long long>(out_of_order));
    std::printf("\nLatency (CPU-tick timestamps; 1 tick = %.3f ns)\n", g_ns_per_tick);

    std::vector<double> feed_ns, t2t, s_parse, s_book, s_dec, s_risk, s_send;
    for (uint64_t t : feed_ticks) feed_ns.push_back(ticks_to_ns(t));
    std::vector<double> transit(transit_ns.begin(), transit_ns.end());
    for (const Stamps& s : triggered) {
        t2t.push_back(ticks_to_ns(s.wire_out - s.wire_in));
        s_parse.push_back(ticks_to_ns(s.parsed - s.wire_in));
        s_book.push_back(ticks_to_ns(s.book - s.parsed));
        s_dec.push_back(ticks_to_ns(s.decision - s.book));
        s_risk.push_back(ticks_to_ns(s.risk - s.decision));
        s_send.push_back(ticks_to_ns(s.wire_out - s.risk));
    }
    print_dist("feed handler (wire-in -> book)", feed_ns);
    print_dist("UDP transit (exchange -> us)", transit);
    print_dist("TICK-TO-TRADE (wire-in -> out)", t2t);
    if (!t2t.empty()) {
        std::printf("  tick-to-trade stage medians (ns): parse %.0f | book update %.0f | decision %.0f | risk %.0f | TCP send %.0f\n",
                    median_of(s_parse), median_of(s_book), median_of(s_dec), median_of(s_risk), median_of(s_send));
    }
    std::printf("===============================================\n");

    g_trader_done.store(true);
    net_close(oe);
}

}  // namespace

int main(int argc, char** argv) {
    Config cfg;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto next = [&]() -> const char* { return (i + 1 < argc) ? argv[++i] : "0"; };
        if      (a == "--seconds") cfg.seconds = std::atof(next());
        else if (a == "--rate")    cfg.orders_per_sec = std::atoll(next());
        else if (a == "--drop")    cfg.drop_every = std::atoi(next());
        else if (a == "--parent")  cfg.parent_qty = std::atoll(next());
        else if (a == "--slices")  cfg.slices = std::atoi(next());
        else if (a == "--bad")     cfg.inject_bad = true;
        else if (a == "--pin")     cfg.pin = true;
        else { std::printf("unknown option %s\n", argv[i]); return 1; }
    }
    if (cfg.seconds < 4.0 || cfg.orders_per_sec < 1 || cfg.slices < 1 || cfg.parent_qty < 1) {
        std::printf("need --seconds >= 4, --rate >= 1, --slices >= 1, --parent >= 1\n");
        return 1;
    }

    net_init();
    calibrate_ticks();
    std::printf("TickToTrade demo: %.0fs, %lld background orders/s, parent BUY %lld in %d slices%s%s\n",
                cfg.seconds, static_cast<long long>(cfg.orders_per_sec), static_cast<long long>(cfg.parent_qty),
                cfg.slices, cfg.drop_every ? ", dropping datagrams" : "", cfg.inject_bad ? ", injecting bad orders" : "");

    sock_t md_recv  = udp_receiver(MD_PORT);
    sock_t md_send  = udp_sender();
    sock_t listener = tcp_listener(OE_PORT);
    if (md_recv == BAD_SOCK || md_send == BAD_SOCK || listener == BAD_SOCK) {
        std::printf("could not open the sockets (is another copy of the demo still running?)\n");
        return 1;
    }

    std::thread ex(exchange_thread, std::cref(cfg), md_send, listener);
    std::thread tr(trader_thread, std::cref(cfg), md_recv);
    tr.join();
    ex.join();

    net_close(md_recv); net_close(md_send); net_close(listener);
    return 0;
}