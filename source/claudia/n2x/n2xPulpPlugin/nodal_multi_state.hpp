#pragma once
#include "n2xLib/n2xstate.h"
#include <algorithm>
#include <optional>
#include <span>
namespace pulp_importer_native_nodal {
// Raw state may contain an unnamed 715-byte multi, a named multi, and optional
// following knob SysEx. Never require a name or read past an unnamed dump.
inline std::optional<n2x::State::MultiDump>
nodal_copy_multi_state(std::span<const uint8_t> state) {
  if (state.size() < n2x::g_multiDumpSize)
    return {};
  n2x::State::MultiDump multi{};
  std::copy_n(state.begin(),
              state[n2x::g_multiDumpSize - 1] == 0xf7
                  ? n2x::g_multiDumpSize
                  : std::min(state.size(), multi.size()),
              multi.begin());
  return multi;
}
inline bool nodal_write_multi_state(std::span<uint8_t> state,
                                    const n2x::State::MultiDump &multi) {
  if (state.size() < n2x::g_multiDumpSize)
    return false;
  std::copy_n(multi.begin(),
              state[n2x::g_multiDumpSize - 1] == 0xf7
                  ? n2x::g_multiDumpSize
                  : std::min(state.size(), multi.size()),
              state.begin());
  return true;
}
} // namespace pulp_importer_native_nodal
