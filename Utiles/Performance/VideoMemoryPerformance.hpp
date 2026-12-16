#pragma once
#include <cstdint>
#include <memory>

namespace Performance {

class TracyContext;
class VideoMemoryPerformance {
public:
    explicit VideoMemoryPerformance(TracyContext&);
    ~VideoMemoryPerformance();
    bool bind(const uint8_t* luid);
    void sample();

private:
    struct State;
    std::unique_ptr<State> state;
    TracyContext& context;
};

}
