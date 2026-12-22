#pragma once
#include <chrono>
#include <cstdint>
#if defined(__x86_64__) || defined(__i386__)
  #include <x86intrin.h>
  #define TT_HAS_TSC 1
#endif

// Wall-clock-ish nanoseconds (steady_clock). On Windows this ticks in 100 ns steps.
inline int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

// CPU cycle counter (rdtsc): a few ns per read and much finer than steady_clock.
inline double g_ns_per_tick = 1.0;

inline uint64_t read_ticks() {
#ifdef TT_HAS_TSC
    return __rdtsc();
#else
    return static_cast<uint64_t>(now_ns());
#endif
}

// Measure how many nanoseconds one tick is, by comparing against steady_clock for 50 ms.
inline void calibrate_ticks() {
#ifdef TT_HAS_TSC
    const int64_t  n0 = now_ns();
    const uint64_t t0 = __rdtsc();
    while (now_ns() - n0 < 50'000'000) {}
    const int64_t  n1 = now_ns();
    const uint64_t t1 = __rdtsc();
    g_ns_per_tick = static_cast<double>(n1 - n0) / static_cast<double>(t1 - t0);
#endif
}

inline double   ticks_to_ns(uint64_t t)  { return static_cast<double>(t) * g_ns_per_tick; }
inline uint64_t ns_to_ticks(double ns)   { return static_cast<uint64_t>(ns / g_ns_per_tick); }