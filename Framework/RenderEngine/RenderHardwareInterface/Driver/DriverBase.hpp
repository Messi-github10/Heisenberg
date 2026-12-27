#pragma once

#include "Driver.hpp"

#include <RenderEngine/RenderHardwareInterface/CommandBufferQueue/CommandBufferQueue.hpp>

namespace heisenberg::RenderHardwareInterface {

class DriverBase : public Driver {
  public:
    // A replay failure poisons dependent batches. Release all queued CPU data
    // and resolve every completion, without replaying a partial resource graph.
    void consume(CommandBufferQueue&);

  protected:
    // Return imported images and release native references before failing a completion.
    virtual void abortBatch() noexcept = 0;
};

} // namespace heisenberg::RenderHardwareInterface
