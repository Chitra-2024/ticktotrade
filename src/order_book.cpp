#include "order_book.hpp"
#include <iterator>
#include <algorithm>

void OrderBook::add(const Order& o) {
    Level& level = (o.side == Side::Buy) ? bids_[o.price] : asks_[o.price];
    level.push_back(o);
    index_[o.id] = Locator{o.side, o.price, std::prev(level.end())};
}

bool OrderBook::cancel(uint64_t id) {
    auto found = index_.find(id);
    if (found == index_.end()) {
        return false;
    }
    const Locator loc = found->second;

    if (loc.side == Side::Buy) {
        auto lvl = bids_.find(loc.price);
        lvl->second.erase(loc.it);
        if (lvl->second.empty()) {
            bids_.erase(lvl);
        }
    } else {
        auto lvl = asks_.find(loc.price);
        lvl->second.erase(loc.it);
        if (lvl->second.empty()) {
            asks_.erase(lvl);
        }
    }
    index_.erase(found);
    return true;
}

bool OrderBook::best_bid(int64_t& price) const {
    if (bids_.empty()) {
        return false;
    }
    price = bids_.begin()->first;
    return true;
}

bool OrderBook::best_ask(int64_t& price) const {
    if (asks_.empty()) {
        return false;
    }
    price = asks_.begin()->first;
    return true;
}

int64_t OrderBook::qty_at(Side side, int64_t price) const {
    int64_t total = 0;
    if (side == Side::Buy) {
        auto it = bids_.find(price);
        if (it == bids_.end()) {
            return 0;
        }
        for (const Order& o : it->second) {
            total += o.qty;
        }
    } else {
        auto it = asks_.find(price);
        if (it == asks_.end()) {
            return 0;
        }
        for (const Order& o : it->second) {
            total += o.qty;
        }
    }
    return total;
}

template <typename Book>
void OrderBook::match_side(Book& opposite, Order& o, std::vector<Trade>& trades) {
    const bool is_buy = (o.side == Side::Buy);
    while (o.qty > 0 && !opposite.empty()) {
        auto lvl = opposite.begin();           // best price on the other side
        const int64_t best = lvl->first;
        // stop if the best price on the other side doesn't cross our limit price
        if (is_buy ? (best > o.price) : (best < o.price)) {
            break;
        }
        Level& level = lvl->second;
        while (o.qty > 0 && !level.empty()) {
            Order& maker = level.front();      // oldest order at this price (time priority)
            const int64_t q = std::min(o.qty, maker.qty);
            trades.push_back({o.id, maker.id, best, q});
            o.qty -= q;
            maker.qty -= q;
            if (maker.qty == 0) {
                index_.erase(maker.id);
                level.pop_front();
            }
        }
        if (level.empty()) {
            opposite.erase(lvl);
        }
    }
}

std::vector<Trade> OrderBook::submit(Order o) {
    std::vector<Trade> trades;
    if (o.side == Side::Buy) {
        match_side(asks_, o, trades);
    } else {
        match_side(bids_, o, trades);
    }
    if (o.qty > 0) {
        add(o);                                // leftover rests in the book
    }
    return trades;
}