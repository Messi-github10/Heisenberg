#pragma once
#include <cstddef>

namespace Performance {

class TracyContext;
class MemoryPerformance {
public:
    explicit MemoryPerformance(TracyContext& ctx) : context(ctx) {}
    void allocate(const void*, size_t, const char* pool);
    void release(const void*, const char* pool);
    void sample();

private:
    TracyContext& context;
    bool queryFailed = false;
};

}
