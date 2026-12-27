#include "JobHandle.hpp"

#include <utility>

namespace heisenberg {

JobHandle::JobHandle(std::shared_ptr<State> state) : state_(std::move(state)) {}

JobStatus JobHandle::status() const {
    return state_->status.load();
}

bool JobHandle::cancel() const {
    return state_->cancel();
}

JobResult JobHandle::get() const {
    return state_->result.get();
}

} // namespace heisenberg
