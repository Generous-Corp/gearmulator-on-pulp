// NodalWorkgroupPublication / NodalWorkgroupMembership: a published host
// workgroup is joined by the worker before the barrier returns, a removal is
// adopted, the seqlock never yields a torn value, and a worker that exits
// releases the barrier.

#include "nodal_workgroup.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

#if defined(__APPLE__)
#include <AudioToolbox/AudioWorkInterval.h>
#include <os/workgroup.h>
#endif

using namespace pulp_importer_native_nodal;

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "workgroup failure %d: %s\n", __LINE__, #x);         \
      return 1;                                                                \
    }                                                                          \
  } while (false)

int main() {
  {
    // Nothing published: adopted from the start, nothing to wait for.
    NodalWorkgroupPublication publication;
    CHECK(publication.read().generation == 0);
    CHECK(publication.adopted());
    CHECK(publication.await_adoption([] { return true; }));
  }
  {
    // Seqlock: a reader never sees a pointer from one publication paired
    // with the flag of another.
    NodalWorkgroupPublication publication;
    std::atomic<bool> stop{false};
    std::atomic<bool> torn{false};
    std::thread reader([&] {
      while (!stop.load()) {
        const auto v = publication.read();
        const auto tag = reinterpret_cast<std::uintptr_t>(v.workgroup);
        if (tag != 0 && ((tag & 1u) != 0) != v.from_render_context) torn = true;
      }
    });
    for (std::uintptr_t i = 1; i < 200000; ++i)
      publication.publish(reinterpret_cast<void*>(i << 4 | (i & 1u)), (i & 1u) != 0);
    stop = true;
    reader.join();
    CHECK(!torn.load());
    CHECK(publication.read().generation == 199999);
  }
  {
    // The barrier returns only once the worker acknowledges, and a worker
    // that exits releases it.
    NodalWorkgroupPublication publication;
    publication.publish(nullptr, false);
    CHECK(!publication.adopted());
    std::atomic<bool> worker_alive{true};
    std::thread worker([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      publication.acknowledge(publication.read().generation, true);
    });
    CHECK(publication.await_adoption([&] { return worker_alive.load(); }));
    worker.join();
    publication.publish(nullptr, true);
    std::thread leaver([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      publication.worker_exited();
    });
    publication.await_adoption([] { return true; });
    CHECK(publication.adopted());
    leaver.join();
  }
#if defined(__APPLE__)
  if (__builtin_available(macOS 12.0, *)) {
    // A real workgroup (a CoreAudio work interval): the worker joins it inside
    // the barrier, then adopts its removal.
    os_workgroup_t interval = AudioWorkIntervalCreate("nodal-workgroup-test",
                                                      OS_CLOCK_MACH_ABSOLUTE_TIME, nullptr);
    CHECK(interval != nullptr);
    NodalWorkgroupPublication publication;
    std::atomic<bool> stop{false};
    std::atomic<bool> joined_seen{false};
    std::thread worker([&] {
      NodalWorkgroupMembership membership;
      while (!stop.load()) {
        membership.adopt(publication);
        // While joined, joining the same workgroup again reports EALREADY.
        if (publication.read().workgroup) {
          os_workgroup_join_token_s probe{};
          const int result = os_workgroup_join(interval, &probe);
          if (result == EALREADY) joined_seen = true;
          else if (result == 0) os_workgroup_leave(interval, &probe);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
    });
    publication.publish(interval, true);
    CHECK(publication.await_adoption([] { return true; }));
    CHECK(publication.joined_current());
    for (int i = 0; i < 100 && !joined_seen.load(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(joined_seen.load());
    publication.publish(nullptr, true);
    CHECK(publication.await_adoption([] { return true; }));
    stop = true;
    worker.join();
    os_release(interval);
  }
#endif
  std::puts("NODAL_WORKGROUP_PASS empty seqlock barrier exit real-join");
  return 0;
}
