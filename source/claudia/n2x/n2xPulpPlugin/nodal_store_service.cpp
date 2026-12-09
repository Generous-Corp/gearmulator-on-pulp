#include "nodal_store_service.hpp"

#include <algorithm>
#include <utility>

namespace {
bool same_payload(const std::vector<uint8_t>& left,
                  const std::vector<uint8_t>& right) {
  if (left.size() <= n2x::g_sysexContainerSize ||
      right.size() <= n2x::g_sysexContainerSize) return false;
  return std::equal(left.begin() + n2x::g_sysexHeaderSize,
                    left.end() - n2x::g_sysexFooterSize,
                    right.begin() + n2x::g_sysexHeaderSize,
                    right.end() - n2x::g_sysexFooterSize);
}


} // namespace

namespace pulp_importer_native_nodal {

NodalStoreService::NodalStoreService(std::filesystem::path local_storage_root,
                                     std::size_t capacity)
    : local_storage_root_(std::move(local_storage_root)),
      capacity_(capacity == 0 ? 1 : capacity),
      writer_(&NodalStoreService::writer_loop, this) {}

NodalStoreService::~NodalStoreService() {
  {
    std::lock_guard lock(mutex_);
    stopping_ = true;
    pending_.clear();
    active_.clear();
  }
  condition_.notify_all();
  if (writer_.joinable()) writer_.join();
}

bool NodalStoreService::command_valid(const NodalStoreMenuEntry& command) const {
  if (command.part >= 4) return false;
  switch (command.operation) {
    case NodalStoreOperation::create_bank:
      return command.bank.empty() && !command.expected_patch.has_value();
    case NodalStoreOperation::add:
      return !command.bank.empty() && !command.expected_patch.has_value() &&
             bank_path(command).has_value();
    case NodalStoreOperation::overwrite:
      return !command.bank.empty() && command.expected_patch.has_value() &&
             !command.expected_patch->identity.empty() &&
             bank_path(command).has_value();
    case NodalStoreOperation::separator:
      return false;
  }
  return false;
}

void NodalStoreService::set_available(bool available) {
  std::lock_guard lock(mutex_);
  available_ = available;
  if (available_) return;
  while (!pending_.empty()) {
    auto request = std::move(pending_.front());
    pending_.pop_front();
    NodalStoreCompletion completion;
    completion.state = NodalStoreCompletionState::failed;
    completion.sequence = request.sequence;
    completion.command = std::move(request.command);
    completion.error = "store_unavailable";
    publish(std::move(completion));
  }
  // A worker may hold a request while preparing a snapshot. Cancel it here;
  // a later submit_snapshot is rejected. Writer jobs already contain a
  // complete snapshot and are intentionally allowed to drain.
  for (auto it = active_.begin(); it != active_.end();) {
    NodalStoreCompletion completion;
    completion.state = NodalStoreCompletionState::failed;
    completion.sequence = it->first;
    completion.command = std::move(it->second.request.command);
    completion.error = "store_unavailable";
    publish(std::move(completion));
    it = active_.erase(it);
  }
}

bool NodalStoreService::available() const {
  std::lock_guard lock(mutex_);
  return available_ && !stopping_;
}

NodalStoreEnqueueResult NodalStoreService::enqueue(NodalStoreMenuEntry command) {
  std::lock_guard lock(mutex_);
  if (!command_valid(command)) return {false, 0, "invalid_store_command"};
  if (stopping_) return {false, 0, "service_stopping"};
  if (!available_) return {false, 0, "store_unavailable"};
  if (occupied_ >= capacity_) return {false, 0, "store_queue_full"};
  const auto sequence = next_sequence_++;
  pending_.push_back({sequence, std::move(command)});
  ++occupied_;
  condition_.notify_one();
  for (const auto& [token, listener] : request_listeners_) listener();
  return {true, sequence, {}};
}

uint64_t NodalStoreService::add_request_listener(std::function<void()> listener) {
  std::lock_guard lock(mutex_);
  const auto token = next_listener_token_++;
  request_listeners_.emplace(token, std::move(listener));
  return token;
}

void NodalStoreService::remove_request_listener(uint64_t token) {
  std::lock_guard lock(mutex_);
  request_listeners_.erase(token);
}

bool NodalStoreService::try_take_request(NodalStoreRequest& request) {
  std::lock_guard lock(mutex_);
  if (pending_.empty()) return false;
  request = std::move(pending_.front());
  pending_.pop_front();
  active_.emplace(request.sequence, ActiveRequest{request});
  return true;
}

std::filesystem::path NodalStoreService::configured_root() const {
  std::error_code error;
  // Preserve the configured spelling for both paths. Resolving only the root
  // rejected valid macOS /var paths against their /private/var equivalent.
  // The backend independently rejects unsafe symlink ancestors before I/O.
  return std::filesystem::absolute(local_storage_root_, error).lexically_normal();
}

std::optional<std::filesystem::path> NodalStoreService::bank_path(
    const NodalStoreMenuEntry& command) const {
  if (command.operation == NodalStoreOperation::create_bank)
    return configured_root() / "User Bank.syx";
  if (command.bank.empty()) return std::nullopt;
  std::error_code error;
  const auto root = configured_root();
  auto candidate = command.bank.is_absolute()
      ? command.bank.lexically_normal()
      : std::filesystem::absolute(command.bank, error).lexically_normal();
  if (error || candidate.parent_path() != root || candidate.filename().empty() ||
      candidate.filename() == "." || candidate.filename() == "..")
    return std::nullopt;
  return candidate;
}

bool NodalStoreService::submit_snapshot(uint64_t sequence,
                                        std::vector<uint8_t> snapshot) {
  std::lock_guard lock(mutex_);
  if (stopping_) return false;
  const auto it = active_.find(sequence);
  if (it == active_.end()) return false;
  writes_.push_back({std::move(it->second.request), std::move(snapshot)});
  active_.erase(it);
  condition_.notify_one();
  return true;
}

bool NodalStoreService::finish_active(uint64_t sequence,
                                      NodalStoreCompletion completion) {
  const auto it = active_.find(sequence);
  if (it == active_.end()) return false;
  completion.sequence = sequence;
  completion.command = it->second.request.command;
  active_.erase(it);
  publish(std::move(completion));
  return true;
}

bool NodalStoreService::report_snapshot_failure(uint64_t sequence,
                                                std::string error) {
  std::lock_guard lock(mutex_);
  if (stopping_) return false;
  NodalStoreCompletion completion;
  completion.state = NodalStoreCompletionState::failed;
  completion.error = std::move(error);
  return finish_active(sequence, std::move(completion));
}

void NodalStoreService::publish(NodalStoreCompletion completion) {
  // occupied_ reserves a slot until the UI drains its completion, so this
  // cannot overflow when all admission paths use the service API.
  completions_.push_back(std::move(completion));
}

std::vector<NodalStoreCompletion> NodalStoreService::drain_completions(
    std::size_t maximum) {
  std::lock_guard lock(mutex_);
  std::vector<NodalStoreCompletion> result;
  const auto count = std::min(maximum, completions_.size());
  result.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    result.push_back(std::move(completions_.front()));
    completions_.pop_front();
    --occupied_;
  }
  return result;
}

void NodalStoreService::writer_loop() {
  for (;;) {
    WriteJob job;
    {
      std::unique_lock lock(mutex_);
      condition_.wait(lock, [this] { return stopping_ || !writes_.empty(); });
      if (writes_.empty()) {
        if (stopping_) return;
        continue;
      }
      job = std::move(writes_.front());
      writes_.pop_front();
    }

    NodalStoreCompletion completion;
    completion.state = NodalStoreCompletionState::failed;
    completion.sequence = job.request.sequence;
    completion.command = job.request.command;
    const auto snapshot_for_identity = job.snapshot;
    try {
      const auto path = bank_path(job.request.command);
      if (!path) {
        completion.error = "invalid_store_path";
      } else if (job.request.command.operation == NodalStoreOperation::overwrite) {
        const auto& expected = *job.request.command.expected_patch;
        NodalLocalPatchIdentity identity{expected.performance, expected.program,
                                         expected.identity};
        completion.result = nodal_replace_local_patch(
            *path, identity, std::move(job.snapshot),
            job.request.command.performance);
      } else {
        completion.result = nodal_add_local_patch(
            *path, std::move(job.snapshot), job.request.command.performance);
      }
    } catch (const std::exception& exception) {
      completion.error = exception.what();
    } catch (...) {
      completion.error = "store_backend_exception";
    }
    if (completion.result.status == NodalLocalBankStatus::added ||
        completion.result.status == NodalLocalBankStatus::replaced ||
        completion.result.status == NodalLocalBankStatus::duplicate) {
      completion.state = NodalStoreCompletionState::completed;
    } else if (completion.error.empty()) {
      completion.error = "store_backend_failure";
    }
    if (completion.state == NodalStoreCompletionState::completed) {
      for (const auto& entry : completion.result.bank.entries) {
        if (entry.performance == job.request.command.performance &&
            (job.request.command.operation != NodalStoreOperation::overwrite ||
             entry.program == job.request.command.expected_patch->program) &&
            same_payload(entry.sysex, snapshot_for_identity)) {
          completion.stored_entry = entry;
          break;
        }
      }
    }
    std::lock_guard lock(mutex_);
    publish(std::move(completion));
  }
}

} // namespace pulp_importer_native_nodal
