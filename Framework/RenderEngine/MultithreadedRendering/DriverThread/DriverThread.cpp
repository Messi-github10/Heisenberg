#include "DriverThread.hpp"

namespace heisenberg::MultithreadedRendering {

FrameSubmission DriverThread::publish(FrameId id, size_t seq, bool last,
                                      const Post& post, const Progress& report) {
    auto start = Clock::now();
    auto point = api_.submit({
        post,
        [=](std::exception_ptr error) {
            report(id, seq, error ? BatchState::Failed : BatchState::Completed, Clock::now(), error);
        },
        [=] {
            auto time = Clock::now();
            post([=] { report(id, seq, BatchState::Submitted, time, {}); });
        }
    });
    return {id, seq, last, std::move(point), start};
}

} // namespace heisenberg::MultithreadedRendering
