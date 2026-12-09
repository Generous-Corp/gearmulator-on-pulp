#include "nodal_main_thread_driver.hpp"

#include <atomic>
#include <mutex>

#include <pulp/events/main_thread_dispatcher.hpp>
#include <pulp/events/plugin_main_thread.hpp>

namespace pulp_importer_native_nodal {
namespace {

using pulp::events::MainThreadDispatcher;

// What posted tasks hold: they outlive the driver, so they find it gone here.
struct Shared {
  std::mutex mutex;
  std::function<void()> tick;  // empty once the driver is gone
  std::atomic<bool> notify_posted{false};
  int interval_ms = 200;

  void run() {
    std::scoped_lock lock(mutex);
    if (tick) tick();
  }
  bool alive() {
    std::scoped_lock lock(mutex);
    return static_cast<bool>(tick);
  }
};

void schedule_periodic(const std::shared_ptr<Shared>& shared) {
  (void)MainThreadDispatcher::call_async_after(
      [shared] {
        if (!shared->alive()) return;
        shared->run();
        schedule_periodic(shared);
      },
      shared->interval_ms);
}

class DispatcherDriver final : public NodalMainThreadDriver {
 public:
  DispatcherDriver(std::function<void()> tick, int interval_ms)
      : token_(pulp::events::register_plugin_backend()), shared_(std::make_shared<Shared>()) {
    shared_->tick = std::move(tick);
    shared_->interval_ms = interval_ms;
    active_ = MainThreadDispatcher::has_backend();
    if (active_) schedule_periodic(shared_);
  }

  ~DispatcherDriver() override {
    {
      std::scoped_lock lock(shared_->mutex);  // waits for a tick that runs right now
      shared_->tick = {};
    }
    pulp::events::unregister_plugin_backend(token_);
  }

  void notify() override {
    if (!active_ || shared_->notify_posted.exchange(true)) return;
    const auto shared = shared_;
    if (!MainThreadDispatcher::call_async([shared] {
          shared->notify_posted = false;
          shared->run();
        }))
      shared_->notify_posted = false;
  }

  bool active() const override { return active_; }

 private:
  MainThreadDispatcher::Token token_;
  std::shared_ptr<Shared> shared_;
  bool active_ = false;
};

}  // namespace

std::unique_ptr<NodalMainThreadDriver> nodal_make_main_thread_driver(std::function<void()> tick,
                                                                     int interval_ms) {
  return std::make_unique<DispatcherDriver>(std::move(tick), interval_ms);
}

}  // namespace pulp_importer_native_nodal
