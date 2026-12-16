#include "MemoryPerformance.hpp"
#include "TracyContext.hpp"
#include <windows.h>
#include <psapi.h>
#include <cstdio>

namespace Performance {

void MemoryPerformance::allocate(const void* p, size_t bytes, const char* pool) {
    context.allocate(p, bytes, pool);
}

void MemoryPerformance::release(const void* p, const char* pool) {
    context.release(p, pool);
}

void MemoryPerformance::sample() {
    PROCESS_MEMORY_COUNTERS_EX p{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p), sizeof(p))) {
        if (!queryFailed)
            std::fprintf(stderr, "Performance: process memory query failed (Win32 %lu)\n", GetLastError());
        queryFailed = true;
        return;
    }
    queryFailed = false;
    context.plotMemory("Process/WorkingSet", p.WorkingSetSize);
    context.plotMemory("Process/PrivateBytes", p.PrivateUsage);
}

}
