#pragma once

// The emulator worker's membership in the host's audio workgroup.
//
// The worker feeds the audio callback one block later, so it must be
// scheduled like the host's render thread. A host publishes its render
// workgroup through pulp::format::AudioWorkgroupClient (AU render-context
// observer, standalone device). The processor forwards that publication here;
// the worker adopts it at the top of its loop: it leaves the previous
// workgroup and joins the new one, then acknowledges the generation.
//
// Until anything is published (an SDK or format adapter that never calls the
// client), the worker keeps the SDK's no-workgroup realtime fallback. An
// explicit removal from an AU render context drops to high (non-realtime)
// priority, matching the SDK's own worker pool: a removed context must not
// leave a sticky realtime policy behind. A removal from a standalone device
// returns to the realtime fallback.
//
// Threads: publish() runs on the render thread (AU observer) or a control
// thread; it is a single-writer seqlock with no lock, allocation or
// retain/release. await_adoption() spins with CPU relax only, as the SDK's
// barrier does, until the worker acknowledges; the caller wakes the worker
// first. The workgroup is borrowed, never retained: the render-context
// protocol bounds its lifetime by the barrier.

#include <atomic>
#include <cstdint>
#include <thread>

#include <pulp/audio/workgroup.hpp>

namespace pulp_importer_native_nodal {

class NodalWorkgroupPublication final {
public:
  struct Value {
    void* workgroup = nullptr;
    uint64_t generation = 0;  // 0 = nothing published yet
    bool from_render_context = false;
  };

  void publish(void* workgroup, bool from_render_context) noexcept {
    const auto odd = sequence_.fetch_add(1, std::memory_order_relaxed) + 1;
    // The odd sequence must be visible before either data store.
    std::atomic_thread_fence(std::memory_order_release);
    workgroup_.store(workgroup, std::memory_order_relaxed);
    from_render_context_.store(from_render_context, std::memory_order_relaxed);
    sequence_.store(odd + 1, std::memory_order_release);
  }

  Value read() const noexcept {
    for (;;) {
      const auto before = sequence_.load(std::memory_order_acquire);
      if (before & 1u) { relax(); continue; }
      Value value{workgroup_.load(std::memory_order_relaxed), before / 2,
                  from_render_context_.load(std::memory_order_relaxed)};
      // The data loads must complete before the sequence is re-read; an
      // acquire load alone does not order the relaxed loads above it.
      std::atomic_thread_fence(std::memory_order_acquire);
      if (sequence_.load(std::memory_order_relaxed) == before) return value;
    }
  }

  // Worker side: the generation it has finished adopting.
  void acknowledge(uint64_t generation, bool joined) noexcept {
    joined_.store(joined, std::memory_order_relaxed);
    acknowledged_.store(generation, std::memory_order_release);
  }

  bool adopted() const noexcept {
    return acknowledged_.load(std::memory_order_acquire) == read().generation;
  }

  // True when the current publication is adopted and, if it named a
  // workgroup, the join succeeded.
  bool joined_current() const noexcept {
    return adopted() && joined_.load(std::memory_order_relaxed);
  }

  // Spin until the worker acknowledges the current publication or `alive`
  // reports the worker gone. CPU relax only: callable on the render thread.
  template <typename Alive>
  bool await_adoption(Alive&& alive) const noexcept {
    while (!adopted()) {
      if (!alive()) return false;
      relax();
    }
    return joined_current();
  }

  // A worker that exits leaves its workgroup first; mark the current
  // publication adopted so a later barrier does not wait on a thread that
  // no longer exists.
  void worker_exited() noexcept { acknowledge(read().generation, false); }

private:
  static void relax() noexcept {
#if defined(__aarch64__) || defined(__arm64__)
    __asm__ __volatile__("yield");
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
  }

  std::atomic<uint64_t> sequence_{0};
  std::atomic<void*> workgroup_{nullptr};
  std::atomic<bool> from_render_context_{false};
  std::atomic<uint64_t> acknowledged_{0};
  std::atomic<bool> joined_{true};
};

// Worker-side membership. Lives on the worker thread's stack; every call is
// made on that thread.
class NodalWorkgroupMembership final {
public:
  NodalWorkgroupMembership() { take_fallback(); }
  ~NodalWorkgroupMembership() {
    joined_.leave();
    fallback_.leave();
  }
  NodalWorkgroupMembership(const NodalWorkgroupMembership&) = delete;
  NodalWorkgroupMembership& operator=(const NodalWorkgroupMembership&) = delete;

  // Adopt `publication` if it changed since the last call.
  void adopt(NodalWorkgroupPublication& publication) noexcept {
    const auto value = publication.read();
    if (value.generation == adopted_) return;
    joined_.leave();
    bool joined = true;
#if defined(__APPLE__)
    if (value.workgroup) {
      fallback_.leave();
      joined_.set_workgroup(static_cast<os_workgroup_t>(value.workgroup));
      joined = joined_.join_from_audio_thread();
      if (!joined) take_fallback();
    } else if (value.from_render_context) {
      fallback_.leave();
      pulp::audio::AudioWorkgroup::set_high_priority();
    } else {
      take_fallback();
    }
#else
    take_fallback();
#endif
    adopted_ = value.generation;
    publication.acknowledge(value.generation, joined);
  }

private:
  void take_fallback() noexcept {
    if (fallback_.is_joined()) return;
    if (!fallback_.join_from_audio_thread())
      pulp::audio::AudioWorkgroup::set_high_priority();
  }

  pulp::audio::AudioWorkgroup joined_;    // host workgroup, when published
  pulp::audio::AudioWorkgroup fallback_;  // SDK no-workgroup realtime policy
  uint64_t adopted_ = 0;
};

}  // namespace pulp_importer_native_nodal
