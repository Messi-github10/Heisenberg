#pragma once

#include "IPerformance.hpp"

namespace Performance {

class TracyContext;

class CpuPerformance {
public:
    explicit CpuPerformance(TracyContext& ctx) : context(ctx) {}
    void begin(Zone&, Site&);
    void thread(const char*);
    void frame();

private:
    TracyContext& context;
};

}
