#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include "order_book.hpp"   // reuses Side, Order, Trade

// Order book with NO memory allocation after construction.
//  - every order lives in one big preallocated array (the "pool"), linked by indices
//  - each price level is a flat-array slot holding head/tail indices of its FIFO queue
//  - order id -> pool slot is a plain array lookup (ids must be < max_id)
class PoolOrderBook {
public:
    PoolOrderBook(int64_t min_price, int64_t max_price, size_t max_orders, size_t max_id)
        : min_price_(min_price),
          max_price_(max_price),
          bids_(static_cast<size_t>(max_price - min_price + 1)),
          asks_(static_cast<size_t>(max_price - min_price + 1)),
          nodes_(max_orders),
          id_to_node_(max_id + 1, NIL) {
        for (size_t i = 0; i < max_orders; ++i) {
            nodes_[i].next = (i + 1 < max_orders) ? static_cast<int32_t>(i + 1) : NIL;
        }
        free_head_ = (max_orders > 0) ? 0 : NIL;
    }

    // Rest an order in the book without matching. Returns false if rejected.
    bool add(const Order& o) {
        if (o.price < min_price_ || o.price > max_price_) return false;
        if (o.id >= id_to_node_.size()) return false;
        const int32_t idx = alloc();
        if (idx == NIL) return false;                       // pool is full

        Node& n = nodes_[idx];
        n.id = o.id; n.price = o.price; n.qty = o.qty; n.side = o.side;

        const int64_t li = o.price - min_price_;
        Level& lv = (o.side == Side::Buy) ? bids_[li] : asks_[li];
        n.prev = lv.tail;
        n.next = NIL;
        if (lv.tail != NIL) nodes_[lv.tail].next = idx; else lv.head = idx;
        lv.tail = idx;
        lv.total += o.qty;
        id_to_node_[o.id] = idx;

        if (o.side == Side::Buy) {
            if (best_bid_ == NONE || li > best_bid_) best_bid_ = li;
        } else {
            if (best_ask_ == NONE || li < best_ask_) best_ask_ = li;
        }
        return true;
    }

    // Match against the other side first, then rest what is left.
    // on_trade is called once per trade: on_trade(const Trade&). No vector, no allocation.
    template <class OnTrade>
    void submit(Order o, OnTrade&& on_trade) {
        if (o.price < min_price_ || o.price > max_price_) return;
        if (o.side == Side::Buy) {
            while (o.qty > 0 && best_ask_ != NONE) {
                const int64_t price = best_ask_ + min_price_;
                if (price > o.price) break;
                Level& lv = asks_[best_ask_];
                consume(lv, o, price, on_trade);
                if (lv.head == NIL) refresh_best_ask(best_ask_ + 1);
            }
        } else {
            while (o.qty > 0 && best_bid_ != NONE) {
                const int64_t price = best_bid_ + min_price_;
                if (price < o.price) break;
                Level& lv = bids_[best_bid_];
                consume(lv, o, price, on_trade);
                if (lv.head == NIL) refresh_best_bid(best_bid_ - 1);
            }
        }
        if (o.qty > 0) add(o);
    }

    bool cancel(uint64_t id) {
        if (id >= id_to_node_.size()) return false;
        const int32_t idx = id_to_node_[id];
        if (idx == NIL) return false;
        Node& n = nodes_[idx];
        const int64_t li = n.price - min_price_;
        Level& lv = (n.side == Side::Buy) ? bids_[li] : asks_[li];
        lv.total -= n.qty;
        unlink(lv, idx);
        id_to_node_[id] = NIL;
        const Side side = n.side;
        release(idx);
        if (lv.head == NIL) {
            if (side == Side::Buy && li == best_bid_) refresh_best_bid(li - 1);
            if (side == Side::Sell && li == best_ask_) refresh_best_ask(li + 1);
        }
        return true;
    }

    // Reduce a resting order by qty (used when the feed says "this order traded").
    bool reduce(uint64_t id, int64_t qty) {
        if (id >= id_to_node_.size()) return false;
        const int32_t idx = id_to_node_[id];
        if (idx == NIL) return false;
        Node& n = nodes_[idx];
        if (qty >= n.qty) return cancel(id);
        const int64_t li = n.price - min_price_;
        Level& lv = (n.side == Side::Buy) ? bids_[li] : asks_[li];
        n.qty -= qty;
        lv.total -= qty;
        return true;
    }

    bool best_bid(int64_t& price) const {
        if (best_bid_ == NONE) return false;
        price = best_bid_ + min_price_;
        return true;
    }
    bool best_ask(int64_t& price) const {
        if (best_ask_ == NONE) return false;
        price = best_ask_ + min_price_;
        return true;
    }
    int64_t qty_at(Side side, int64_t price) const {
        if (price < min_price_ || price > max_price_) return 0;
        const int64_t li = price - min_price_;
        return (side == Side::Buy) ? bids_[li].total : asks_[li].total;
    }
    int64_t min_price() const { return min_price_; }
    int64_t max_price() const { return max_price_; }

private:
    static constexpr int32_t NIL  = -1;
    static constexpr int64_t NONE = -1;

    struct Node {
        uint64_t id = 0;
        int64_t  price = 0;
        int64_t  qty = 0;
        int32_t  prev = NIL;
        int32_t  next = NIL;
        Side     side = Side::Buy;
    };
    struct Level {
        int32_t head = NIL;
        int32_t tail = NIL;
        int64_t total = 0;
    };

    int64_t min_price_;
    int64_t max_price_;
    std::vector<Level>   bids_;
    std::vector<Level>   asks_;
    std::vector<Node>    nodes_;
    std::vector<int32_t> id_to_node_;
    int32_t free_head_ = NIL;
    int64_t best_bid_ = NONE;
    int64_t best_ask_ = NONE;

    int32_t alloc() {
        const int32_t idx = free_head_;
        if (idx != NIL) free_head_ = nodes_[idx].next;
        return idx;
    }
    void release(int32_t idx) {
        nodes_[idx].next = free_head_;
        free_head_ = idx;
    }
    void unlink(Level& lv, int32_t idx) {
        const Node& n = nodes_[idx];
        if (n.prev != NIL) nodes_[n.prev].next = n.next; else lv.head = n.next;
        if (n.next != NIL) nodes_[n.next].prev = n.prev; else lv.tail = n.prev;
    }
    template <class OnTrade>
    void consume(Level& lv, Order& o, int64_t price, OnTrade& on_trade) {
        while (o.qty > 0 && lv.head != NIL) {
            const int32_t idx = lv.head;
            Node& m = nodes_[idx];
            const int64_t q = std::min(o.qty, m.qty);
            on_trade(Trade{o.id, m.id, price, q});
            o.qty -= q;
            m.qty -= q;
            lv.total -= q;
            if (m.qty == 0) {
                id_to_node_[m.id] = NIL;
                unlink(lv, idx);
                release(idx);
            }
        }
    }
    void refresh_best_bid(int64_t from) {
        for (int64_t i = from; i >= 0; --i) {
            if (bids_[i].head != NIL) { best_bid_ = i; return; }
        }
        best_bid_ = NONE;
    }
    void refresh_best_ask(int64_t from) {
        const int64_t n = static_cast<int64_t>(asks_.size());
        for (int64_t i = from; i < n; ++i) {
            if (asks_[i].head != NIL) { best_ask_ = i; return; }
        }
        best_ask_ = NONE;
    }
};