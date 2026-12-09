#pragma once

// A wake signal between a realtime producer and a sleeping consumer.
//
// The consumer (the emulator worker, or a non-realtime thread waiting for the
// worker) blocks in the kernel until the producer has published new work. The
// producer never blocks and never takes a lock: notify() is a fence and one
// atomic load, and it posts the semaphore only while a consumer is actually
// parked, so a busy consumer costs the realtime thread no system call.
//
// Lost-wakeup safety is the classic store/fence/load pairing. The consumer
// stores `parked_`, fences, then re-checks its predicate before sleeping; the
// producer publishes its work, fences, then loads `parked_`. Sequential
// consistency of the two fences guarantees that either the consumer sees the
// work or the producer sees the consumer parked. A spurious extra post only
// costs the consumer one extra predicate check.
//
// Apple builds post a dispatch semaphore, which is lock-free when nobody
// waits. Other platforms fall back to a mutex and condition variable; that
// path is not realtime safe and exists only so the code compiles there.

#include <atomic>
#include <chrono>

#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#else
#include <condition_variable>
#include <mutex>
#endif

namespace pulp_importer_native_nodal {

class NodalWakeSignal final {
public:
  using Clock = std::chrono::steady_clock;

  NodalWakeSignal() {
#if defined(__APPLE__)
    semaphore_ = dispatch_semaphore_create(0);
#endif
  }
  ~NodalWakeSignal() {
#if defined(__APPLE__)
    // libdispatch traps when a semaphore is released below its initial
    // value, i.e. with a thread still waiting. Owners join the consumer
    // first; surplus posts leave the value above zero, which is allowed.
    if (semaphore_) dispatch_release(semaphore_);
#endif
  }
  NodalWakeSignal(const NodalWakeSignal&) = delete;
  NodalWakeSignal& operator=(const NodalWakeSignal&) = delete;

  // Producer side. Call after the work is published (e.g. after the release
  // store of a slot state). Realtime safe: no lock, and a system call only
  // when a consumer is parked.
  void notify() noexcept {
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (parked_.load(std::memory_order_relaxed)) {
      posts_.fetch_add(1, std::memory_order_relaxed);
      post();
    }
  }

  // Consumer side. Returns true once `ready()` holds, false when `deadline`
  // passes first. `ready` is evaluated before parking and after every wake,
  // so spurious posts are harmless. Only one consumer may wait at a time.
  template <typename Ready>
  bool wait_until(Ready&& ready, Clock::time_point deadline) noexcept {
    for (;;) {
      if (ready()) return true;
      parked_.store(true, std::memory_order_relaxed);
      std::atomic_thread_fence(std::memory_order_seq_cst);
      if (ready()) {
        parked_.store(false, std::memory_order_relaxed);
        return true;
      }
      const auto now = Clock::now();
      if (now >= deadline) {
        parked_.store(false, std::memory_order_relaxed);
        return false;
      }
      park(deadline - now);
      parked_.store(false, std::memory_order_relaxed);
      wakes_.fetch_add(1, std::memory_order_relaxed);
    }
  }

  // Diagnostics for tests: how often the consumer woke from a park and how
  // often the producer posted.
  uint64_t wakes() const noexcept { return wakes_.load(std::memory_order_relaxed); }
  uint64_t posts() const noexcept { return posts_.load(std::memory_order_relaxed); }

private:
  void post() noexcept {
#if defined(__APPLE__)
    dispatch_semaphore_signal(semaphore_);
#else
    {
      std::lock_guard lock(mutex_);
      pending_ = true;
    }
    condition_.notify_one();
#endif
  }

  void park(Clock::duration timeout) noexcept {
#if defined(__APPLE__)
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(timeout).count();
    dispatch_semaphore_wait(semaphore_, dispatch_time(DISPATCH_TIME_NOW, ns));
#else
    std::unique_lock lock(mutex_);
    condition_.wait_for(lock, timeout, [this] { return pending_; });
    pending_ = false;
#endif
  }

  std::atomic<bool> parked_{false};
  std::atomic<uint64_t> wakes_{0};
  std::atomic<uint64_t> posts_{0};
#if defined(__APPLE__)
  dispatch_semaphore_t semaphore_ = nullptr;
#else
  std::mutex mutex_;
  std::condition_variable condition_;
  bool pending_ = false;
#endif
};

}  // namespace pulp_importer_native_nodal
