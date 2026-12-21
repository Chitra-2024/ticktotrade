#pragma once
#include <deque>
#include <mutex>

// The deliberately plain baseline: a std::deque protected by a mutex.
template <typename T>
class MutexQueue {
public:
    bool push(const T& v) {
        std::lock_guard<std::mutex> lock(m_);
        q_.push_back(v);
        return true;
    }
    bool pop(T& out) {
        std::lock_guard<std::mutex> lock(m_);
        if (q_.empty()) return false;
        out = q_.front();
        q_.pop_front();
        return true;
    }
private:
    std::mutex m_;
    std::deque<T> q_;
};