#include "DriverBase.hpp"

namespace heisenberg::RenderHardwareInterface {

void DriverBase::consume(CommandBufferQueue& queue) {
    std::exception_ptr failure;
    while (auto batch = queue.wait()) {
        if (!failure) {
            try {
                begin(batch->point);
                for (auto part : queue.parts(*batch)) CommandStream::replay(*this, part);
                finish();
                for (auto part : queue.parts(*batch))
                    for (auto& command : part)
                        if (auto* op = std::get_if<Cmd_destroy>(&command)) handles().recycle(op->args);
            } catch (...) {
                failure = std::current_exception();
                queue.close();
                abortBatch();
            }
        }
        queue.release(*batch);
        if (failure) batch->promise.set_exception(failure);
        else batch->promise.set_value();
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
