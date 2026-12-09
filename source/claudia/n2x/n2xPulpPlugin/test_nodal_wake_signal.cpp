// NodalWakeSignal: no lost wakeups under a producer/consumer hammer, a parked
// consumer costs one wake per post (not a poll), and a deadline is honoured.

#include "nodal_wake_signal.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace pulp_importer_native_nodal;
using Clock = std::chrono::steady_clock;

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::fprintf(stderr, "wake signal failure %d: %s\n", __LINE__, #x);       \
      return 1;                                                                \
    }                                                                          \
  } while (false)

int main() {
  {
    // Hammer: the producer publishes a counter and notifies; the consumer
    // waits for each value. The producer pauses now and then so the consumer
    // parks. A lost wakeup leaves a parked consumer asleep until its 3 s
    // deadline, so the whole run must finish well inside one deadline.
    constexpr uint64_t kItems = 100000;
    NodalWakeSignal signal;
    std::atomic<uint64_t> published{0};
    std::atomic<bool> missed{false};
    std::thread consumer([&] {
      for (uint64_t want = 1; want <= kItems; ++want) {
        if (!signal.wait_until([&] { return published.load(std::memory_order_acquire) >= want; },
                               Clock::now() + std::chrono::seconds(3))) {
          missed = true;
          return;
        }
      }
    });
    const auto start = Clock::now();
    for (uint64_t i = 1; i <= kItems; ++i) {
      published.store(i, std::memory_order_release);
      signal.notify();
      if (i % 2048 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));  // consumer parks
    }
    consumer.join();
    CHECK(!missed.load());
    CHECK(Clock::now() - start < std::chrono::seconds(3));
    CHECK(signal.wakes() > 0);  // the consumer really parked
    // Every park ended by a post or a timeout; none timed out, so wakes are
    // bounded by posts.
    CHECK(signal.wakes() <= signal.posts());
  }
  {
    // A parked consumer is woken once per post and otherwise sleeps: over
    // 300 ms with ten paced posts it wakes about ten times, not thousands.
    NodalWakeSignal signal;
    std::atomic<int> published{0};
    std::atomic<bool> stop{false};
    std::atomic<int> seen{0};
    std::thread consumer([&] {
      int want = 1;
      while (!stop.load()) {
        if (signal.wait_until([&] { return stop.load() || published.load() >= want; },
                              Clock::now() + std::chrono::seconds(5)))
          if (published.load() >= want) seen = want++;
      }
    });
    for (int i = 1; i <= 10; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      published.store(i);
      signal.notify();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    stop.store(true);
    signal.notify();
    consumer.join();
    CHECK(seen.load() == 10);
    CHECK(signal.wakes() <= 11);
  }
  {
    // Nothing published: the wait ends at its deadline, after one park.
    NodalWakeSignal signal;
    const auto start = Clock::now();
    CHECK(!signal.wait_until([] { return false; }, start + std::chrono::milliseconds(50)));
    const auto waited = Clock::now() - start;
    CHECK(waited >= std::chrono::milliseconds(45));
    CHECK(waited < std::chrono::milliseconds(1000));
    CHECK(signal.wakes() >= 1 && signal.wakes() <= 2);
  }
  {
    // A post with nobody parked is free and leaves no stale wake behind
    // that would make a later wait return early.
    NodalWakeSignal signal;
    for (int i = 0; i < 1000; ++i) signal.notify();
    CHECK(signal.posts() == 0);
    const auto start = Clock::now();
    CHECK(!signal.wait_until([] { return false; }, start + std::chrono::milliseconds(30)));
    CHECK(Clock::now() - start >= std::chrono::milliseconds(25));
  }
  std::puts("NODAL_WAKE_SIGNAL_PASS hammer paced-wakes deadline idle-post");
  return 0;
}
