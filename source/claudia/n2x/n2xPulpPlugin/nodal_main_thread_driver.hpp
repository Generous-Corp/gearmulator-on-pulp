#pragma once

// Runs work on the host's main thread for a plug-in instance, with or without
// an editor: a periodic tick, and an earlier one on request from any thread.
// What jucePluginLib's PatchManager gets from the framework's Timer type and the framework's AsyncUpdater type.
//
// The implementation uses Pulp's plug-in main-thread dispatcher
// (pulp::events::register_plugin_backend, MainThreadDispatcher). Behind this
// interface so a Processor-level SDK hook can replace it.

#include <functional>
#include <memory>

namespace pulp_importer_native_nodal {

class NodalMainThreadDriver {
 public:
  virtual ~NodalMainThreadDriver() = default;
  // Any thread except the audio callback: run the tick soon on the main thread.
  virtual void notify() = 0;
  // false when this platform/host gives no main-thread backend; the tick then
  // runs only where someone calls it (an open editor).
  virtual bool active() const = 0;
};

// `tick` runs on the main thread every `interval_ms` and after notify(). After
// the driver is destroyed it never runs again; destruction waits for a running tick.
std::unique_ptr<NodalMainThreadDriver> nodal_make_main_thread_driver(std::function<void()> tick,
                                                                     int interval_ms);

}  // namespace pulp_importer_native_nodal
