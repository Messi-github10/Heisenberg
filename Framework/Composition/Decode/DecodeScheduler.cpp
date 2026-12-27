#include "DecodeScheduler.hpp"

#include <Execution/JobSystem/JobSystem.hpp>

namespace heisenberg {

void DecodeScheduler::run(
    DecodeBatch& requests,
    const media_source::Context& context,
    bool parallel,
    bool preview
) {
    size_t cursor = 0;
    while (cursor < requests.size()) {
        const auto first = cursor;
        std::vector<media_source::SessionLease> leases;
        bool independent = true;
        while (cursor < requests.size()) {
            if (context.stopped()) {
                for (size_t i = first; i < requests.size(); ++i) {
                    requests[i].result = {media_source::Status::Cancelled};
                }
                return;
            }
            auto& slot = requests[cursor];
            auto borrowed = pool.borrow(slot.config, context, slot.time);
            if (!borrowed) {
                if (!leases.empty()) {
                    break;
                }
                slot.result = {borrowed.status, {}, borrowed.error, borrowed.reason, borrowed.code};
                ++cursor;
                break;
            }
            independent = independent && !slot.config.hardware && !slot.config.prefetch &&
                          !borrowed.value->info().sharedInput;
            leases.push_back(std::move(borrowed.value));
            ++cursor;
        }
        using Clock = std::chrono::steady_clock;
        auto submitted = Clock::now();
        auto execute = [&](size_t index) {
            auto& slot = requests[first + index];
            auto access = context;
            access.scrubTolerance = slot.tolerance;
            access.earliestPicture = slot.earliest;
            const auto start = Clock::now();
            slot.queueNs = std::chrono::duration_cast<std::chrono::nanoseconds>(start - submitted).count();
            slot.result = leases[index]->videoFrame(slot.time, access);
            slot.sourceNs =
                std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
            if (slot.result && slot.result.value.approximate && !slot.tolerance) {
                slot.result = {media_source::Status::Failure, {}, "Approximate frame in exact batch"};
            }
        };
        // Only software sessions with independent inputs run on workers.
        if (parallel && leases.size() > 1 && independent && !JobSystem::application().onWorker()) {
            auto& jobs = JobSystem::application();
            JobSubmission batch;
            batch.category = preview ? JobCategory::Preview : JobCategory::Export;
            for (size_t i = 0; i < leases.size(); ++i) {
                batch.graph.emplace([&, i] {
                    // The pool retains ownership. Relinquish exclusivity even
                    // when another slot is still running or this task throws.
                    struct Release {
                        media_source::SessionLease& lease;
                        ~Release() {
                            lease = {};
                        }
                    } release{leases[i]};
                    execute(i);
                });
            }
            submitted = Clock::now();
            auto handle = jobs.submit(std::move(batch));
            while (!handle.waitFor(std::chrono::milliseconds(2))) {
                if (context.stopped()) {
                    handle.cancel();
                    break;
                }
            }
            const auto result = handle.get();
            if (result.status == JobStatus::Succeeded) {
                continue;
            }
            if (result.status != JobStatus::Rejected) {
                for (size_t i = first; i < cursor; ++i) {
                    requests[i].result = result.status == JobStatus::Cancelled
                                             ? media_source::MediaResult<
                                                   media_source::VideoSample>{media_source::Status::Cancelled}
                                             : media_source::MediaResult<media_source::VideoSample>{
                                                   media_source::Status::Failure, {}, "Decode job failed"
                                               };
                }
                continue;
            }
        }
        for (size_t i = 0; i < leases.size(); ++i) {
            submitted = Clock::now();
            execute(i);
            leases[i] = {};
        }
    }
}

} // namespace heisenberg
