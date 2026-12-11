#include "flat_order_book.hpp"
#include <algorithm>
#include <iterator>

FlatOrderBook::FlatOrderBook(int64_t min_price, int64_t max_price)
    : min_price_(min_price),
      max_price_(max_price),
      bids_(static_cast<size_t>(max_price - min_price + 1)),
      asks_(static_cast<size_t>(max_price - min_price + 1)) {}

void FlatOrderBook::refresh_best_bid(int64_t from) {
    for (int64_t i = from; i >= 0; --i) {
        if (!bids_[i].empty()) { best_bid_ = i; return; }
    }
    best_bid_ = NONE;
}

void FlatOrderBook::refresh_best_ask(int64_t from) {
    const int64_t n = static_cast<int64_t>(asks_.size());
    for (int64_t i = from; i < n; ++i) {
        if (!asks_[i].empty()) { best_ask_ = i; return; }
    }
    best_ask_ = NONE;
}

void FlatOrderBook::add(const Order& o) {
    if (o.price < min_price_ || o.price > max_price_) return;   // out of range: rejected
    const int64_t idx = o.price - min_price_;
    Level& level = (o.side == Side::Buy) ? bids_[idx] : asks_[idx];
    level.push_back(o);
    index_[o.id] = Locator{o.side, o.price, std::prev(level.end())};
    if (o.side == Side::Buy) {
        if (best_bid_ == NONE || idx > best_bid_) best_bid_ = idx;
    } else {
        if (best_ask_ == NONE || idx < best_ask_) best_ask_ = idx;
    }
}

bool FlatOrderBook::cancel(uint64_t id) {
    auto found = index_.find(id);
    if (found == index_.end()) return false;
    const Locator loc = found->second;
    const int64_t idx = loc.price - min_price_;

    Level& level = (loc.side == Side::Buy) ? bids_[idx] : asks_[idx];
    level.erase(loc.it);
    if (level.empty()) {
        if (loc.side == Side::Buy && idx == best_bid_) refresh_best_bid(idx - 1);
        if (loc.side == Side::Sell && idx == best_ask_) refresh_best_ask(idx + 1);
    }
    index_.erase(found);
    return true;
}

void FlatOrderBook::consume(Level& level, Order& o, int64_t price, std::vector<Trade>& trades) {
    while (o.qty > 0 && !level.empty()) {
        Order& maker = level.front();            // oldest order at this price
        const int64_t q = std::min(o.qty, maker.qty);
        trades.push_back({o.id, maker.id, price, q});
        o.qty -= q;
        maker.qty -= q;
        if (maker.qty == 0) {
            index_.erase(maker.id);
            level.pop_front();
        }
    }
}

std::vector<Trade> FlatOrderBook::submit(Order o) {
    std::vector<Trade> trades;
    if (o.price < min_price_ || o.price > max_price_) return trades;   // rejected

    if (o.side == Side::Buy) {
        while (o.qty > 0 && best_ask_ != NONE) {
            const int64_t price = best_ask_ + min_price_;
            if (price > o.price) break;                 // best ask is too expensive
            Level& level = asks_[best_ask_];
            consume(level, o, price, trades);
            if (level.empty()) refresh_best_ask(best_ask_ + 1);
        }
    } else {
        while (o.qty > 0 && best_bid_ != NONE) {
            const int64_t price = best_bid_ + min_price_;
            if (price < o.price) break;                 // best bid is too cheap
            Level& level = bids_[best_bid_];
            consume(level, o, price, trades);
            if (level.empty()) refresh_best_bid(best_bid_ - 1);
        }
    }
    if (o.qty > 0) add(o);                              // leftover rests in the book
    return trades;
}

bool FlatOrderBook::best_bid(int64_t& price) const {
    if (best_bid_ == NONE) return false;
    price = best_bid_ + min_price_;
    return true;
}

bool FlatOrderBook::best_ask(int64_t& price) const {
    if (best_ask_ == NONE) return false;
    price = best_ask_ + min_price_;
    return true;
}

int64_t FlatOrderBook::qty_at(Side side, int64_t price) const {
    if (price < min_price_ || price > max_price_) return 0;
    const int64_t idx = price - min_price_;
    const Level& level = (side == Side::Buy) ? bids_[idx] : asks_[idx];
    int64_t total = 0;
    for (const Order& o : level) total += o.qty;
    return total;
}