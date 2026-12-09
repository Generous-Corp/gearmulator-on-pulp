// Real-time safety of the host-write edit clock. A host's parameter write can
// reach the processor's parameter listener on the audio thread (AU scheduled
// parameter events and CLAP parameter events are applied during process()),
// and that listener records the write time (revisions.tick() into
// host_written_at). This probe counts heap allocations while host-surface
// parameters are written with set_value_rt, as the format adapters do during
// a block, and while blocks run, and requires none. Needs PULP_NODAL_ROM;
// skips (77) without it.
#include "nodal_host_surface.hpp"
#include "nodal_rml_host_access.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <pulp/format/headless.hpp>
#include <thread>

namespace {
std::atomic<bool> g_counting{false};
std::atomic<int> g_allocations{0};
}  // namespace

void* operator new(std::size_t size) {
  if (g_counting.load(std::memory_order_relaxed)) g_allocations.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(size ? size : 1)) return p;
  throw std::bad_alloc();
}
void* operator new[](std::size_t size) {
  if (g_counting.load(std::memory_order_relaxed)) g_allocations.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(size ? size : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
}
using namespace pulp_importer_native_nodal;

int main() {
  if (!std::getenv("PULP_NODAL_ROM")) {
    std::puts("SKIP PULP_NODAL_ROM unset");
    return 77;
  }
  static_assert(std::atomic<uint64_t>::is_always_lock_free,
                "the edit clock and host write times must be lock-free atomics");
  pulp::format::HeadlessHost host(create_native_nodal_proof);
  host.prepare(98304, 64, 0, 4);
  std::array<std::array<float, 64>, 4> audio{};
  std::array<float*, 4> channels{};
  for (unsigned i = 0; i < 4; ++i) channels[i] = audio[i].data();
  pulp::audio::BufferView<float> output(channels.data(), 4, 64);
  pulp::audio::BufferView<const float> input(nullptr, 0, 64);
  pulp::midi::MidiBuffer empty, returned;
  const auto run = [&](unsigned blocks) {
    for (unsigned i = 0; i < blocks; ++i) {
      pulp::format::ProcessContext context;
      context.process_mode = pulp::format::ProcessMode::Realtime;
      host.process(output, input, empty, returned, context);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  };
  run(300);  // adopt the device's values

  // Every host-surface parameter, written as an adapter does inside a block.
  int writes = 0;
  g_allocations.store(0);
  g_counting.store(true);
  for (int pass = 0; pass < 2; ++pass)
    for (const auto& spec : kNodalHostSurface) {
      const auto id = static_cast<pulp::state::ParamID>(spec.id);
      const float value = host.state().get_value(id);
      host.state().set_value_rt(id, pass == 0 ? static_cast<float>(spec.minimum) : value);
      ++writes;
    }
  g_counting.store(false);
  const int listener_allocations = g_allocations.load();
  std::printf("HOST_WRITE_RT writes=%d allocations=%d\n", writes, listener_allocations);

  // Control: the counter sees an allocation made while it counts.
  g_allocations.store(0);
  g_counting.store(true);
  // The pointer escapes through a volatile, so the compiler cannot elide
  // the allocation the way it may elide a local new/delete pair.
  static int* volatile control = nullptr;
  control = new int(1);
  g_counting.store(false);
  delete control;
  const bool counter_works = g_allocations.load() == 1;
  std::printf("HOST_WRITE_RT counter_control=%d\n", counter_works ? 1 : 0);

  const bool passed = counter_works && listener_allocations == 0;
  std::printf("HOST_WRITE_RT %s\n", passed ? "PASS" : "FAIL");
  std::fflush(stdout);
  std::_Exit(passed ? 0 : 1);
}
