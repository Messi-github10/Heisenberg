#include "DriverBase.hpp"

namespace heisenberg::RenderHardwareInterface {

void DriverBase::consume(CommandBufferQueue& queue) {
    std::exception_ptr failure;
    while (auto batch = queue.wait()) {
        if (!failure) {
            try {
                begin(batch->point);
                for (auto part : queue.parts(*batch)) {
                    CommandStream::replay(*this, part);
                }
            } catch (...) {
                failure = std::current_exception();
                queue.close();
                abortBatch();
            }
        }
        queue.release(*batch);
        // Replay has copied uploads and retained readbacks and external leases.
        // The producer can refill the ring while this batch is on the GPU.
        if (!failure) {
            try {
                submitBatch();
                if (batch->callback.submitted) {
                    try {
                        batch->callback.submitted();
                    } catch (...) {
                    }
                }
                finish();
            } catch (...) {
                failure = std::current_exception();
                queue.close();
                abortBatch();
            }
        }
        if (failure) {
            batch->promise.set_exception(failure);
        } else {
            batch->promise.set_value();
        }
        auto& callback = batch->callback;
        if (callback.post) {
            try {
                callback.post([fn = std::move(callback.complete), failure] { fn(failure); });
            } catch (...) {
                // A dispatcher failure must not abandon subsequent completions.
            }
        }
    }
}

} // namespace heisenberg::RenderHardwareInterface
