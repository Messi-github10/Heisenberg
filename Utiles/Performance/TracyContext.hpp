#pragma once
#include "IPerformance.hpp"

namespace Performance {

struct GpuPerformanceConfig;
class TracyContext;
std::unique_ptr<IGpuPerformance> makeGpuPerformance(TracyContext&, const GpuPerformanceConfig&);

class TracyContext {
public:
    TracyContext();
    ~TracyContext();
    bool start(const Options&);
    bool isConnected() const noexcept;
    bool shutdown() noexcept;
    void beginCpu(Zone&, Site&);
    void thread(const char*);
    void frame();
    void message(const char*);
    void plot(const char*, double);
    void plotMemory(const char*, uint64_t bytes);
    void allocate(const void*, size_t, const char*);
    void release(const void*, const char*);

    struct GpuHandle;
    GpuHandle* createGpu(const GpuPerformanceConfig&);
    void destroyGpu(GpuHandle*);
    void beginGpu(GpuHandle*, Zone&, Site&, void* command);
    void collect(GpuHandle*, void* command);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
