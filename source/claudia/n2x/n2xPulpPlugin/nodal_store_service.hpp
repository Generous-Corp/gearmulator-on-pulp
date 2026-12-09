#pragma once

#include "nodal_local_bank_store.hpp"
#include "nodal_store_menu.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace pulp_importer_native_nodal {

enum class NodalStoreCompletionState : uint8_t { completed, failed, stopped };

struct NodalStoreRequest final {
  uint64_t sequence = 0;
  NodalStoreMenuEntry command;
};

struct NodalStoreEnqueueResult final {
  bool accepted = false;
  uint64_t sequence = 0;
  std::string error;
};

struct NodalStoreCompletion final {
  NodalStoreCompletionState state = NodalStoreCompletionState::failed;
  uint64_t sequence = 0;
  NodalStoreMenuEntry command;
  NodalLocalBankResult result;
  std::string error;
  std::optional<NodalLocalBankEntry> stored_entry;
};

// Per-instance Store bridge. UI code only enqueues menu commands and drains
// completions. A non-realtime emulator worker claims requests and supplies a
// snapshot; the private writer thread is the only caller of filesystem code.
class NodalStoreService final {
public:
  explicit NodalStoreService(std::filesystem::path local_storage_root,
                             std::size_t capacity = 8);
  ~NodalStoreService();

  NodalStoreService(const NodalStoreService&) = delete;
  NodalStoreService& operator=(const NodalStoreService&) = delete;

  void set_available(bool available);
  [[nodiscard]] bool available() const;
  NodalStoreEnqueueResult enqueue(NodalStoreMenuEntry command);
  bool try_take_request(NodalStoreRequest& request);
  // The emulator worker sleeps until it has work. It registers a listener
  // that enqueue() calls (under the service lock) so a Store request wakes
  // it without polling. Remove it before the listener's owner is destroyed.
  uint64_t add_request_listener(std::function<void()> listener);
  void remove_request_listener(uint64_t token);
  bool submit_snapshot(uint64_t sequence, std::vector<uint8_t> snapshot);
  bool report_snapshot_failure(uint64_t sequence, std::string error);
  std::vector<NodalStoreCompletion> drain_completions(std::size_t maximum);

private:
  struct ActiveRequest final { NodalStoreRequest request; };
  struct WriteJob final { NodalStoreRequest request; std::vector<uint8_t> snapshot; };

  void writer_loop();
  void publish(NodalStoreCompletion completion);
  bool finish_active(uint64_t sequence, NodalStoreCompletion completion);
  bool command_valid(const NodalStoreMenuEntry& command) const;
  std::optional<std::filesystem::path> bank_path(const NodalStoreMenuEntry& command) const;
  std::filesystem::path configured_root() const;

  const std::filesystem::path local_storage_root_;
  const std::size_t capacity_;
  mutable std::mutex mutex_;
  std::condition_variable condition_;
  std::deque<NodalStoreRequest> pending_;
  std::map<uint64_t, std::function<void()>> request_listeners_;
  uint64_t next_listener_token_ = 1;
  std::deque<WriteJob> writes_;
  std::map<uint64_t, ActiveRequest> active_;
  std::deque<NodalStoreCompletion> completions_;
  std::size_t occupied_ = 0;
  uint64_t next_sequence_ = 1;
  bool stopping_ = false;
  bool available_ = false;
  std::thread writer_;
};

} // namespace pulp_importer_native_nodal
