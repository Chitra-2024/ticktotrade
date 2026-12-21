#pragma once
#include <cstdint>
#include "order_book.hpp"
#include "pool_order_book.hpp"

// One market-data message: fixed size, no strings, no pointers.
enum class MsgType : uint8_t { Add = 1, Cancel = 2, Trade = 3 };

struct Msg {
    uint64_t seq;      // 1, 2, 3, ... lets the receiver detect missing messages
    int64_t  send_ts;  // when the sender scheduled it (ns), used to measure latency
    uint64_t id;       // order id (Add/Cancel) or the resting order that traded (Trade)
    int64_t  price;
    int64_t  qty;
    MsgType  type;
    Side     side;
};

// The "listener" side: update our own copy of the book from one message.
inline void apply(PoolOrderBook& book, const Msg& m) {
    switch (m.type) {
        case MsgType::Add:    book.add(Order{m.id, m.side, m.price, m.qty}); break;
        case MsgType::Cancel: book.cancel(m.id); break;
        case MsgType::Trade:  book.reduce(m.id, m.qty); break;
    }
}