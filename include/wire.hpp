#pragma once
#include <cstdint>

// Binary order-entry protocol over TCP (fixed-size messages, no strings).
// Both ends run on the same machine, so we skip byte-order conversion (a documented limit).
constexpr uint8_t OE_NEW_ORDER   = 1;   // trader -> exchange
constexpr uint8_t REPORT_ACK     = 1;   // exchange -> trader
constexpr uint8_t REPORT_FILL    = 2;
constexpr uint8_t REPORT_DONE    = 3;   // final report for an order (the unfilled part is cancelled)

struct NewOrderMsg {
    uint8_t  type;       // OE_NEW_ORDER
    uint8_t  side;       // 0 = buy, 1 = sell
    uint16_t pad;
    uint32_t client_id;
    int64_t  price;      // limit price in ticks
    int64_t  qty;
};

struct ExecReport {
    uint8_t  type;       // REPORT_*
    uint8_t  side;
    uint16_t pad;
    uint32_t client_id;
    int64_t  price;      // fill price (Fill) or limit price (Ack/Done)
    int64_t  qty;        // fill qty (Fill) or total filled (Done) or order qty (Ack)
    int64_t  leaves;     // quantity still unfilled
};

static_assert(sizeof(NewOrderMsg) == 24, "unexpected NewOrderMsg size");
static_assert(sizeof(ExecReport) == 32, "unexpected ExecReport size");