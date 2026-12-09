#pragma once

#include <functional>
#include <system_error>
#include <thread>
#include <utility>

namespace pulp_importer_native_nodal {

// Runs one load on a worker thread from construction until join(), which the
// destructor also performs, so a scope that holds one has the load finished
// when it exits on any path. Use it to overlap independent work with a long
// blocking call on the calling thread (the preset scan with the emulator
// boot in prepare()).
//
// Failure keeps the inline contract: if the worker's load throws, join()
// repeats it on the calling thread, so the failure surfaces where the load
// used to run; the destructor swallows a repeat failure because it cannot
// report one. If no thread can be started the load runs inline.
class NodalBackgroundLoad {
 public:
  explicit NodalBackgroundLoad(std::function<void()> load) : load_(std::move(load)) {
    try {
      worker_ = std::thread([this] {
        try {
          load_();
        } catch (...) {
          failed_ = true;
        }
      });
    } catch (const std::system_error&) {
      load_();
    }
  }
  NodalBackgroundLoad(const NodalBackgroundLoad&) = delete;
  NodalBackgroundLoad& operator=(const NodalBackgroundLoad&) = delete;
  ~NodalBackgroundLoad() {
    try {
      join();
    } catch (...) {
    }
  }

  void join() {
    if (!worker_.joinable()) return;
    worker_.join();
    if (failed_) {
      failed_ = false;
      load_();
    }
  }

 private:
  std::function<void()> load_;
  std::thread worker_;
  bool failed_ = false;  // written by the worker, read after join()
};

}  // namespace pulp_importer_native_nodal
