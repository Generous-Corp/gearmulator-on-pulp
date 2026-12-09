#pragma once

#include <cstdint>
#include <string_view>

namespace pulp_importer_rml {

// Private/default-off callback contract for the future native RmlUi host.
// Every callback must be backed by the worker-owned processor; null callbacks
// are an explicit not-ready state, never a synthetic fallback.
struct NativeHostCallbacks final {
  void* context = nullptr;
  bool (*owns_processor_and_rom)(void*) noexcept = nullptr;
  bool (*publish_snapshot_before_load)(void*) noexcept = nullptr;
  bool (*write_lfo2_dest_readback)(void*, uint8_t, int, uint8_t) noexcept = nullptr;
  bool (*publish_browser_status)(void*, std::string_view) noexcept = nullptr;
  bool (*rejects_stale_identity)(void*) noexcept = nullptr;
  bool (*has_host_receipts)(void*) noexcept = nullptr;

  bool ready() const noexcept {
    return context && owns_processor_and_rom && publish_snapshot_before_load &&
           write_lfo2_dest_readback && publish_browser_status &&
           rejects_stale_identity && has_host_receipts;
  }
};

}  // namespace pulp_importer_rml
