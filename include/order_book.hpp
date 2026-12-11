#pragma once
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <unordered_map>
#include <vector>

enum class Side { Buy, Sell };

struct Order {
    uint64_t id;
    Side     side;
    int64_t  price;  // in ticks
    int64_t  qty;
};

struct Trade {
    uint64_t taker_id;  // the incoming order that caused the trade
    uint64_t maker_id;  // the resting order that was hit
    int64_t  price;     // always the resting order's price
    int64_t  qty;
};

class OrderBook {
public:
    void add(const Order& o);                 // rests an order in the book, no matching
    std::vector<Trade> submit(Order o);       // matches first, rests whatever is left
    bool cancel(uint64_t id);
    bool best_bid(int64_t& price) const;
    bool best_ask(int64_t& price) const;
    int64_t qty_at(Side side, int64_t price) const;

private:
    using Level = std::list<Order>;
    std::map<int64_t, Level, std::greater<int64_t>> bids_;
    std::map<int64_t, Level>                        asks_;

    struct Locator {
        Side side;
        int64_t price;
        Level::iterator it;
    };
    std::unordered_map<uint64_t, Locator> index_;

    template <typename Book>
    void match_side(Book& opposite, Order& o, std::vector<Trade>& trades);
};