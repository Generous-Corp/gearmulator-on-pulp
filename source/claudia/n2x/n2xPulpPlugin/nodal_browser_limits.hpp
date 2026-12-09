#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace pulp_importer_native_nodal {

// IDs 0..4 are the four edit buffers and the current performance entry.
// Imported presets start at five, so they can never collide with those rows.
inline constexpr std::size_t kNodalBrowserBuiltinEntries = 5;
inline constexpr std::size_t kNodalMaxImportedPresets = 8192;
// A patch the patch database activated: its dump waits in the instance's
// activation mailbox (NodalStoreInstanceContext::db_activation). It travels in
// the patch request's row field, which loses bit 31 to the program-mode flag,
// so it stays below that bit (and far above every preset id).
inline constexpr uint32_t kNodalPatchActionDatabase = 0x7ffffff0u;
static_assert(kNodalPatchActionDatabase < (uint32_t{1} << 31));
inline constexpr uint32_t kNodalPatchActionStoreProgram =
    std::numeric_limits<uint32_t>::max() - 3u;
inline constexpr uint32_t kNodalPatchActionStorePerformance =
    std::numeric_limits<uint32_t>::max() - 2u;
inline constexpr uint32_t kNodalPatchActionPrevious =
    std::numeric_limits<uint32_t>::max() - 1u;
inline constexpr uint32_t kNodalPatchActionNext =
    std::numeric_limits<uint32_t>::max();

constexpr uint32_t nodal_browser_preset_id(std::size_t index) {
  return static_cast<uint32_t>(kNodalBrowserBuiltinEntries + index);
}

constexpr bool nodal_browser_id_is_preset(uint32_t id) {
  return id >= kNodalBrowserBuiltinEntries &&
         id < kNodalBrowserBuiltinEntries + kNodalMaxImportedPresets;
}

} // namespace pulp_importer_native_nodal
