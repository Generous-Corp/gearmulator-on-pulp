#pragma once

#include "nodal_store_menu.hpp"
#include <array>
#include <atomic>
#include <mutex>

namespace pulp_importer_native_nodal {

// PatchManager keeps the selected source key per part. This state is instance
// owned and shared with that instance's editor, never the global browser row.
// Only UI/device-worker code accesses identities; the audio callback updates
// the selected part atomically and does not take the identity mutex.
class NodalStoreSelectionState final {
public:
  std::atomic<uint8_t> part{0};
  struct Snapshot {
    std::optional<NodalStoreSelection> value;
    uint64_t generation = 0;
  };

  Snapshot capture(uint8_t index) const {
    if (index >= selections_.size()) return {};
    std::scoped_lock lock(mutex_);
    return {selections_[index], generations_[index]};
  }

  std::optional<NodalStoreSelection> get(uint8_t index) const {
    return capture(index).value;
  }

  void set(uint8_t index, std::optional<NodalStoreSelection> selection) {
    if (index >= selections_.size()) return;
    std::scoped_lock lock(mutex_);
    selections_[index] = std::move(selection);
    ++generations_[index];
  }

  bool set_if_generation(uint8_t index, uint64_t generation,
                         NodalStoreSelection selection) {
    if (index >= selections_.size()) return false;
    std::scoped_lock lock(mutex_);
    if (generation != generations_[index]) return false;
    selections_[index] = std::move(selection);
    ++generations_[index];
    return true;
  }

  void clear() {
    std::scoped_lock lock(mutex_);
    selections_ = {};
    for (auto& generation : generations_) ++generation;
  }

private:
  mutable std::mutex mutex_;
  std::array<std::optional<NodalStoreSelection>, 4> selections_;
  std::array<uint64_t, 4> generations_{};
};

} // namespace pulp_importer_native_nodal
