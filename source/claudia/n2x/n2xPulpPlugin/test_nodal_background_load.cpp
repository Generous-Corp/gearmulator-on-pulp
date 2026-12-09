#include "nodal_background_load.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <thread>

using pulp_importer_native_nodal::NodalBackgroundLoad;
using namespace std::chrono_literals;

namespace {
void require(bool condition, const char* message) {
  if (!condition) {
    std::fprintf(stderr, "NODAL_BACKGROUND_LOAD_FAIL: %s\n", message);
    std::abort();
  }
}
}  // namespace

int main() {
  {
    // The load runs on another thread while the caller keeps working, and is
    // finished by the time the scope exits, without an explicit join.
    std::atomic<bool> loaded{false};
    std::atomic<std::thread::id> load_thread{};
    const auto caller = std::this_thread::get_id();
    const auto begin = std::chrono::steady_clock::now();
    {
      NodalBackgroundLoad load([&] {
        load_thread = std::this_thread::get_id();
        std::this_thread::sleep_for(80ms);
        loaded = true;
      });
      std::this_thread::sleep_for(80ms);  // the caller's own long work
    }
    const auto elapsed = std::chrono::steady_clock::now() - begin;
    require(loaded, "scope exit waits for the load");
    require(load_thread.load() != caller, "the load ran off the calling thread");
    require(elapsed < 150ms, "the load overlapped the caller's work");
  }
  {
    // An explicit join finishes it; a second join and the destructor are no-ops.
    int runs = 0;
    NodalBackgroundLoad load([&] { ++runs; });
    load.join();
    require(runs == 1, "join waits for exactly one load");
    load.join();
    require(runs == 1, "a second join does not reload");
  }
  {
    // A failed background load is repeated on the joining thread, so a
    // persistent failure surfaces there as the inline load's would have.
    int attempts = 0;
    bool thrown = false;
    NodalBackgroundLoad load([&] {
      ++attempts;
      throw std::runtime_error("load failed");
    });
    try {
      load.join();
    } catch (const std::runtime_error&) {
      thrown = true;
    }
    require(attempts == 2 && thrown, "join repeats a failed load and reports it");
  }
  {
    // A transient failure is recovered by the repeat.
    int attempts = 0;
    {
      NodalBackgroundLoad load([&] {
        if (++attempts == 1) throw std::runtime_error("transient");
      });
    }
    require(attempts == 2, "the destructor repeats a failed load once");
  }
  std::puts("NODAL_BACKGROUND_LOAD_PASS");
  return 0;
}
