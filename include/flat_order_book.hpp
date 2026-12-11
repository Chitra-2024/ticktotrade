#pragma once
#include <cstdint>
#include <list>
#include <unordered_map>
#include <vector>
#include "order_book.hpp"   // reuses Side, Order, Trade

// Same interface as OrderBook, but price levels live in a flat array.
// Only prices in [min_price, max_price] are supported.
class FlatOrderBook {
public:
    FlatOrderBook(int64_t min_price, int64_t max_price);

    void add(const Order& o);
    std::vector<Trade> submit(Order o);
    bool cancel(uint64_t id);
    bool best_bid(int64_t& price) const;
    bool best_ask(int64_t& price) const;
    int64_t qty_at(Side side, int64_t price) const;

private:
    using Level = std::list<Order>;
    struct Locator {
        Side side;
        int64_t price;
        Level::iterator it;
    };
    static constexpr int64_t NONE = -1;

    int64_t min_price_;
    int64_t max_price_;
    std::vector<Level> bids_;           // index = price - min_price_
    std::vector<Level> asks_;
    int64_t best_bid_ = NONE;           // cached array index of best bid
    int64_t best_ask_ = NONE;           // cached array index of best ask
    std::unordered_map<uint64_t, Locator> index_;

    void consume(Level& level, Order& o, int64_t price, std::vector<Trade>& trades);
    void refresh_best_bid(int64_t from);
    void refresh_best_ask(int64_t from);
};