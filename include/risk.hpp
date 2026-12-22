#pragma once
#include <atomic>
#include <cstdint>

enum class RiskResult { Ok, KillSwitch, OrderSize, PriceBand, Position, RateLimit };

inline const char* risk_name(RiskResult r) {
    switch (r) {
        case RiskResult::Ok:         return "ok";
        case RiskResult::KillSwitch: return "kill switch is on";
        case RiskResult::OrderSize:  return "order size above limit";
        case RiskResult::PriceBand:  return "price outside band around mid";
        case RiskResult::Position:   return "would exceed max position";
        case RiskResult::RateLimit:  return "too many orders per second";
    }
    return "?";
}

struct RiskConfig {
    int64_t max_order_qty;
    int64_t price_band_ticks;
    int64_t max_position;
    int64_t max_orders_per_sec;
};

// Pre-trade risk gate for a BUY-only strategy. Cheap checks only: a few compares,
// no allocation, no exceptions, no locks.
class RiskGate {
public:
    explicit RiskGate(const RiskConfig& c) : c_(c) {}

    void trip_kill_switch() { kill_.store(true, std::memory_order_relaxed); }

    RiskResult check(int64_t price, int64_t qty, int64_t ref_price,
                     int64_t position_incl_pending, int64_t now_ns) {
        if (kill_.load(std::memory_order_relaxed)) return RiskResult::KillSwitch;
        if (qty <= 0 || qty > c_.max_order_qty)    return RiskResult::OrderSize;
        const int64_t dev = price - ref_price;     // fat-finger price check
        if (dev > c_.price_band_ticks || -dev > c_.price_band_ticks) return RiskResult::PriceBand;
        if (position_incl_pending + qty > c_.max_position) return RiskResult::Position;
        if (now_ns - window_start_ >= 1'000'000'000) { window_start_ = now_ns; count_ = 0; }
        if (count_ >= c_.max_orders_per_sec) return RiskResult::RateLimit;
        ++count_;
        return RiskResult::Ok;
    }

private:
    RiskConfig c_;
    std::atomic<bool> kill_{false};
    int64_t window_start_ = 0;
    int64_t count_ = 0;
};