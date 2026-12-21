#pragma once
#include <cstdio>
#include <thread>
#ifdef _WIN32
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#else
  #include <pthread.h>
  #include <sched.h>
#endif

// Pin the calling thread to one CPU core. Returns true on success.
inline bool pin_thread(unsigned cpu) {
    if (cpu >= std::thread::hardware_concurrency()) {
        std::printf("  (cpu %u does not exist, not pinning)\n", cpu);
        return false;
    }
#ifdef _WIN32
    return SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(1) << cpu) != 0;
#else
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    return pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
#endif
}