#include <cassert>
#include <iostream>
#include "order_book.hpp"

int main() {
    int64_t p;

    // Test 1: empty book
    {
        OrderBook book;
        assert(!book.best_bid(p));
        assert(!book.best_ask(p));
    }

    // Test 2: best bid is the highest buy, best ask is the lowest sell
    {
        OrderBook book;
        book.add({1, Side::Buy, 100, 10});
        book.add({2, Side::Buy, 99, 5});
        book.add({3, Side::Sell, 101, 7});
        book.add({4, Side::Sell, 102, 3});
        assert(book.best_bid(p) && p == 100);
        assert(book.best_ask(p) && p == 101);
    }

    // Test 3: two orders at the same price add up
    {
        OrderBook book;
        book.add({1, Side::Buy, 100, 10});
        book.add({2, Side::Buy, 100, 4});
        assert(book.qty_at(Side::Buy, 100) == 14);
        assert(book.qty_at(Side::Buy, 55) == 0);
    }

    // Test 4: cancelling the best bid moves the best bid down
    {
        OrderBook book;
        book.add({1, Side::Buy, 100, 10});
        book.add({2, Side::Buy, 99, 5});
        assert(book.cancel(1));
        assert(book.best_bid(p) && p == 99);
        assert(book.qty_at(Side::Buy, 100) == 0);
    }

    // Test 5: cancelling an unknown id fails and changes nothing
    {
        OrderBook book;
        book.add({1, Side::Sell, 101, 10});
        assert(!book.cancel(999));
        assert(book.best_ask(p) && p == 101);
        assert(book.qty_at(Side::Sell, 101) == 10);
    }
        // Test 6: exact fill
    {
        OrderBook book;
        book.add({1, Side::Sell, 101, 10});
        auto t = book.submit({2, Side::Buy, 101, 10});
        assert(t.size() == 1);
        assert(t[0].price == 101 && t[0].qty == 10);
        assert(t[0].taker_id == 2 && t[0].maker_id == 1);
        assert(!book.best_ask(p));
        assert(!book.best_bid(p));
    }

    // Test 7: partial fill, the rest of the buy rests in the book
    {
        OrderBook book;
        book.add({1, Side::Sell, 101, 10});
        auto t = book.submit({2, Side::Buy, 101, 12});
        assert(t.size() == 1 && t[0].qty == 10);
        assert(!book.best_ask(p));
        assert(book.best_bid(p) && p == 101);
        assert(book.qty_at(Side::Buy, 101) == 2);
    }

    // Test 8: no match, the buy just rests
    {
        OrderBook book;
        book.add({1, Side::Sell, 101, 10});
        auto t = book.submit({2, Side::Buy, 100, 10});
        assert(t.empty());
        assert(book.best_bid(p) && p == 100);
        assert(book.best_ask(p) && p == 101);
    }

    // Test 9: trade happens at the resting order's price (price improvement)
    {
        OrderBook book;
        book.add({1, Side::Sell, 100, 5});
        auto t = book.submit({2, Side::Buy, 105, 5});
        assert(t.size() == 1 && t[0].price == 100);
    }

    // Test 10: same price, first in line trades first (FIFO)
    {
        OrderBook book;
        book.add({1, Side::Sell, 101, 5});
        book.add({2, Side::Sell, 101, 5});
        auto t = book.submit({3, Side::Buy, 101, 5});
        assert(t.size() == 1 && t[0].maker_id == 1);
        assert(book.qty_at(Side::Sell, 101) == 5);
        assert(book.cancel(2));          // order 2 is still resting
        assert(!book.cancel(1));         // order 1 is gone
    }

    // Test 11: one big buy sweeps several price levels
    {
        OrderBook book;
        book.add({1, Side::Sell, 101, 5});
        book.add({2, Side::Sell, 102, 5});
        auto t = book.submit({3, Side::Buy, 102, 8});
        assert(t.size() == 2);
        assert(t[0].price == 101 && t[0].qty == 5);
        assert(t[1].price == 102 && t[1].qty == 3);
        assert(book.qty_at(Side::Sell, 102) == 2);
    }

    // Test 12: sell side matching against bids
    {
        OrderBook book;
        book.add({1, Side::Buy, 100, 10});
        auto t = book.submit({2, Side::Sell, 99, 4});
        assert(t.size() == 1 && t[0].price == 100 && t[0].qty == 4);
        assert(book.qty_at(Side::Buy, 100) == 6);
    }
    std::cout << "All tests passed\n";
    return 0;
}