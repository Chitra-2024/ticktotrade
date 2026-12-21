#pragma once
#include <atomic>
#include <cstddef>
#include <vector>

// Lock-free single-producer / single-consumer ring buffer.
// Exactly ONE thread may call push(), exactly ONE other thread may call pop().
template <typename T, size_t N>
class SpscQueue {
    static_assert((N & (N - 1)) == 0, "N must be a power of two");
public:
    SpscQueue() : buf_(N) {}

    bool push(const T& v) {                       // producer thread only
        const size_t h = head_.load(std::memory_order_relaxed);
        if (h - tail_seen_ >= N) {                // looks full: refresh our view of tail
            tail_seen_ = tail_.load(std::memory_order_acquire);
            if (h - tail_seen_ >= N) return false;
        }
        buf_[h & (N - 1)] = v;
        head_.store(h + 1, std::memory_order_release);   // publish the element
        return true;
    }

    bool pop(T& out) {                            // consumer thread only
        const size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_seen_) {                    // looks empty: refresh our view of head
            head_seen_ = head_.load(std::memory_order_acquire);
            if (t == head_seen_) return false;
        }
        out = buf_[t & (N - 1)];
        tail_.store(t + 1, std::memory_order_release);   // hand the slot back
        return true;
    }

private:
    // Each hot variable sits on its own 64-byte cache line so the two threads
    // do not fight over the same line (false sharing).
    alignas(64) std::atomic<size_t> head_{0};   // written by producer
    alignas(64) size_t tail_seen_{0};           // producer's cached copy of tail
    alignas(64) std::atomic<size_t> tail_{0};   // written by consumer
    alignas(64) size_t head_seen_{0};           // consumer's cached copy of head
    alignas(64) std::vector<T> buf_;
};