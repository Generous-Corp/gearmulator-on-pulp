#pragma once

#include "nodal_rml_lua_bridge.hpp"
#include <pulp/view/frame_clock.hpp>

namespace pulp_importer_native_nodal {

// UI-thread adapter for a host-owned FrameClock. Activity subscriptions are
// intentionally used so MIDI draining does not force continuous rendering;
// the editor host decides whether a drained event requires repainting.
class NodalRmlFrameDispatch final {
 public:
  NodalRmlFrameDispatch(pulp::view::FrameClock& clock, NodalRmlLuaBridge& bridge,
                        std::size_t max_events = 32)
      : clock_(clock), bridge_(bridge), max_events_(max_events) {
    subscription_ = clock_.subscribe_activity([this](float) {
      bridge_.dispatch_frame(max_events_);
    });
  }

  ~NodalRmlFrameDispatch() {
    if (subscription_ != 0) clock_.unsubscribe_activity(subscription_);
  }

  NodalRmlFrameDispatch(const NodalRmlFrameDispatch&) = delete;
  NodalRmlFrameDispatch& operator=(const NodalRmlFrameDispatch&) = delete;

 private:
  pulp::view::FrameClock& clock_;
  NodalRmlLuaBridge& bridge_;
  std::size_t max_events_;
  int subscription_ = 0;
};

}  // namespace pulp_importer_native_nodal
