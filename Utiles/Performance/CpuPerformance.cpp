#include "CpuPerformance.hpp"
#include "TracyContext.hpp"

namespace Performance {

void CpuPerformance::begin(Zone& zone, Site& site) {
    context.beginCpu(zone, site);
}

void CpuPerformance::thread(const char* name) {
    context.thread(name);
}

void CpuPerformance::frame() {
    context.frame();
}

}
