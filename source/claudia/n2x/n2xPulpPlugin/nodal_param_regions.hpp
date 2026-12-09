#pragma once

// Parameter regions: the groups the editor locks, copies, pastes and links.
// Pure logic with no UI, host, or framework dependency; the region definitions are
// generated from the source parameter description.
//
//  - A locked region keeps its current values when a patch is loaded.
//  - A linked region mirrors an edit of one part onto another part.
//  - A region copies to and pastes from the clipboard as JSON in the format
//    the source plugin reads and writes.

#include "nodal_parameter_text.hpp"
#include "nodal_regions.hpp"
#include "n2xLib/n2xstate.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace pulp_importer_native_nodal {

inline constexpr uint8_t kNodalRegionPartCount = 4;
static_assert(kNodalRegions.size() <= 16, "a region set is a 16-bit mask");

// Identity the source plugin writes into its clipboard JSON. A payload is only
// read when its plugin name matches and its version is at least the first that
// carried region copy.
inline constexpr std::string_view kNodalClipboardPlugin = "NodalRed2x";
inline constexpr std::string_view kNodalClipboardVersion = "2.2.26";
inline constexpr uint32_t kNodalClipboardVersionNumber = 20226;
inline constexpr uint32_t kNodalClipboardMinimumVersionNumber = 10315;

inline std::optional<std::size_t> nodal_region_index(std::string_view id) {
  for (std::size_t i = 0; i < kNodalRegions.size(); ++i)
    if (kNodalRegions[i].id == id) return i;
  return std::nullopt;
}

// Region indices ordered by id, the order the source menus list them in.
inline std::vector<std::size_t> nodal_regions_by_id() {
  std::vector<std::size_t> order(kNodalRegions.size());
  for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [](std::size_t a, std::size_t b) {
    return kNodalRegions[a].id < kNodalRegions[b].id;
  });
  return order;
}

inline bool nodal_region_contains(std::size_t region, std::string_view parameter) {
  for (const auto name : kNodalRegions[region].params)
    if (name == parameter) return true;
  return false;
}

// Regions that contain the parameter, ordered by id.
inline std::vector<std::size_t> nodal_regions_of_parameter(std::string_view parameter) {
  std::vector<std::size_t> result;
  for (const auto region : nodal_regions_by_id())
    if (nodal_region_contains(region, parameter)) result.push_back(region);
  return result;
}

inline uint16_t nodal_region_mask_of_parameter(std::string_view parameter) {
  uint16_t mask = 0;
  for (std::size_t i = 0; i < kNodalRegions.size(); ++i)
    if (nodal_region_contains(i, parameter)) mask |= static_cast<uint16_t>(1u << i);
  return mask;
}

// Sync, Ring Mod and Distortion share one source byte.
inline bool nodal_param_is_packed(std::string_view name) {
  return name == "Sync" || name == "RingMod" || name == "Distortion";
}

// One parameter's value in a single dump, as the source controller reports it.
inline std::optional<int> nodal_read_param(const n2x::State::SingleDump& single,
                                           std::string_view name) {
  const auto* description = nodal_parameter_description(name);
  if (!description) return std::nullopt;
  if (nodal_param_is_packed(name)) {
    const int packed = n2x::State::getSingleParam(single, n2x::SingleParam::Sync, 0);
    if (name == "Sync") return packed & 0x01;
    if (name == "RingMod") return (packed >> 1) & 0x01;
    return (packed >> 4) & 0x01;
  }
  return n2x::State::getSingleParam(
      single, static_cast<n2x::SingleParam>(description->source_index), 0);
}

inline bool nodal_write_param(n2x::State::SingleDump& single, std::string_view name,
                              int value) {
  const auto* description = nodal_parameter_description(name);
  if (!description) return false;
  value = std::clamp(value, description->minimum, description->maximum);
  if (nodal_param_is_packed(name)) {
    int packed = n2x::State::getSingleParam(single, n2x::SingleParam::Sync, 0);
    const int bit = name == "Sync" ? 0 : (name == "RingMod" ? 1 : 4);
    packed = (packed & ~(1 << bit)) | ((value & 1) << bit);
    (void)n2x::State::changeSingleParameter(single, n2x::SingleParam::Sync,
                                            static_cast<uint8_t>(packed));
    return true;
  }
  // The state helper reports whether the byte changed, not whether it wrote.
  (void)n2x::State::changeSingleParameter(
      single, static_cast<n2x::SingleParam>(description->source_index),
      static_cast<uint8_t>(value));
  return true;
}

// What a linked part does when the source part's parameter moves from
// `before` to `after`: the same step, kept inside the destination's range.
inline int nodal_linked_value(std::string_view name, int destination_value, int before,
                              int after) {
  const auto* description = nodal_parameter_description(name);
  const int moved = destination_value + (after - before);
  return description ? std::clamp(moved, description->minimum, description->maximum) : moved;
}

// Lock and link state, shared by the editor thread that changes it and the
// worker that consults it. Every field is an atomic mask over the regions.
class NodalRegionState {
 public:
  bool lock_region(uint8_t part, std::size_t region) {
    if (part >= kNodalRegionPartCount || region >= kNodalRegions.size()) return false;
    locked_[part].fetch_or(bit(region), std::memory_order_acq_rel);
    return true;
  }
  bool unlock_region(uint8_t part, std::size_t region) {
    if (part >= kNodalRegionPartCount || region >= kNodalRegions.size()) return false;
    return (locked_[part].fetch_and(static_cast<uint16_t>(~bit(region)),
                                    std::memory_order_acq_rel) & bit(region)) != 0;
  }
  bool is_region_locked(uint8_t part, std::size_t region) const {
    return part < kNodalRegionPartCount && region < kNodalRegions.size() &&
           (locked_[part].load(std::memory_order_acquire) & bit(region)) != 0;
  }
  // Safe from any thread, including the audio thread.
  bool has_locked_regions(uint8_t part) const {
    return part < kNodalRegionPartCount && locked_[part].load(std::memory_order_acquire) != 0;
  }
  bool is_parameter_locked(uint8_t part, std::string_view name) const {
    return part < kNodalRegionPartCount &&
           (locked_[part].load(std::memory_order_acquire) &
            nodal_region_mask_of_parameter(name)) != 0;
  }
  std::vector<std::string_view> locked_parameter_names(uint8_t part) const {
    std::vector<std::string_view> names;
    if (part >= kNodalRegionPartCount) return names;
    const auto mask = locked_[part].load(std::memory_order_acquire);
    for (std::size_t i = 0; i < kNodalRegions.size(); ++i) {
      if (!(mask & bit(i))) continue;
      for (const auto name : kNodalRegions[i].params)
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    return names;
  }

  // A link mirrors one parameter of a source part onto the same parameter of a
  // destination part; a region link makes one for every parameter of the
  // region. The opposite direction of an existing link is refused; a longer
  // ring of parts is allowed and propagation stops where it comes back round.
  enum LinkState : uint8_t { kLinkNone = 0, kLinkSource = 1, kLinkTarget = 2 };

  bool link_parameter(std::string_view name, uint8_t source, uint8_t destination) {
    if (!valid_pair(source, destination) || !nodal_parameter_description(name)) return false;
    std::scoped_lock lock(mutex_);
    return add_locked(name, source, destination);
  }
  bool unlink_parameter(std::string_view name, uint8_t source, uint8_t destination) {
    if (!valid_pair(source, destination)) return false;
    std::scoped_lock lock(mutex_);
    return remove_locked(name, source, destination);
  }
  // Links every parameter of the region; `linked` receives the parameters
  // that were not linked before.
  bool link_region(std::size_t region, uint8_t source, uint8_t destination,
                   std::vector<std::string_view>* linked = nullptr) {
    if (region >= kNodalRegions.size() || !valid_pair(source, destination)) return false;
    std::scoped_lock lock(mutex_);
    if (region_links_.count({region, source, destination}) ||
        region_links_.count({region, destination, source}))
      return false;
    region_links_.insert({region, source, destination});
    for (const auto name : kNodalRegions[region].params)
      if (add_locked(name, source, destination) && linked) linked->push_back(name);
    return true;
  }
  bool unlink_region(std::size_t region, uint8_t source, uint8_t destination) {
    if (region >= kNodalRegions.size() || !valid_pair(source, destination)) return false;
    std::scoped_lock lock(mutex_);
    if (!region_links_.erase({region, source, destination})) return false;
    for (const auto name : kNodalRegions[region].params) remove_locked(name, source, destination);
    return true;
  }
  bool is_region_linked(std::size_t region, uint8_t source, uint8_t destination) const {
    std::scoped_lock lock(mutex_);
    return region_links_.count({region, source, destination}) != 0;
  }
  bool is_parameter_linked(std::string_view name, uint8_t source, uint8_t destination) const {
    std::scoped_lock lock(mutex_);
    return param_links_.count({source, destination, std::string(name)}) != 0;
  }
  // Whether the parameter of `part` is the source of a link, the target of
  // one, or both: what the editor marks on its control.
  uint8_t parameter_link_state(uint8_t part, std::string_view name) const {
    std::scoped_lock lock(mutex_);
    uint8_t state = kLinkNone;
    for (const auto& [s, d, n] : param_links_) {
      if (n != name) continue;
      if (s == part) state |= kLinkSource;
      if (d == part) state |= kLinkTarget;
    }
    return state;
  }
  // The region is marked as a source or target of a link when more than half
  // of its parameters are.
  uint8_t region_link_state(std::size_t region, uint8_t part) const {
    if (region >= kNodalRegions.size()) return kLinkNone;
    std::size_t total = 0, sources = 0, targets = 0;
    for (const auto name : kNodalRegions[region].params) {
      ++total;
      const auto state = parameter_link_state(part, name);
      if (state & kLinkSource) ++sources;
      if (state & kLinkTarget) ++targets;
    }
    uint8_t result = kLinkNone;
    if (sources > total / 2) result |= kLinkSource;
    if (targets > total / 2) result |= kLinkTarget;
    return result;
  }
  // Safe from any thread: nothing is linked, so nothing needs mirroring.
  bool has_links() const { return link_count_.load(std::memory_order_acquire) != 0; }
  // The parts that mirror an edit of this parameter on `source`, as a mask
  // with bit d set for part d. Lock-free, so the audio thread can ask.
  uint8_t link_target_mask(uint8_t source, std::string_view name) const {
    if (source >= kNodalRegionPartCount || !has_links()) return 0;
    const auto index = parameter_index(name);
    return index < kMaxParameters ? target_masks_[source][index].load(std::memory_order_acquire)
                                  : uint8_t{0};
  }
  std::vector<uint8_t> link_targets(uint8_t source, std::string_view name) const {
    std::vector<uint8_t> targets;
    const auto mask = link_target_mask(source, name);
    for (uint8_t d = 0; d < kNodalRegionPartCount; ++d)
      if (mask & (1u << d)) targets.push_back(d);
    return targets;
  }

  // The parts a step of a linked parameter reaches. Each part's value is
  // `current + step` kept inside the parameter's range, as the source plugin
  // does when a source value changes; a source whose own propagation is in
  // progress ignores a change that arrives back at it, which stops a ring.
  // `read(part)` gives a part's present value (nullopt skips the part).
  // Allocation-free and lock-free, so the audio thread can plan too.
  struct LinkPlan {
    struct Write { uint8_t part = 0; int value = 0; };
    std::array<Write, kNodalRegionPartCount> writes{};
    std::size_t count = 0;
  };
  template <class Read>
  LinkPlan plan_link_propagation(std::string_view name, uint8_t part, int before, int after,
                                 Read&& read) const {
    LinkPlan plan;
    if (part >= kNodalRegionPartCount || before == after || !has_links()) return plan;
    std::array<int, kNodalRegionPartCount> value{};
    std::array<bool, kNodalRegionPartCount> have{}, touched{}, propagating{};
    value[part] = after;
    have[part] = true;
    const auto current = [&](uint8_t p) -> std::optional<int> {
      if (!have[p]) {
        const std::optional<int> now = read(p);
        if (!now) return std::nullopt;
        value[p] = *now;
        have[p] = true;
      }
      return value[p];
    };
    const auto step = [&](auto&& self, uint8_t source, int from, int to) -> void {
      if (propagating[source]) return;
      const auto mask = link_target_mask(source, name);
      if (!mask) return;
      propagating[source] = true;
      for (uint8_t d = 0; d < kNodalRegionPartCount; ++d) {
        if (!(mask & (1u << d))) continue;
        const auto before_value = current(d);
        if (!before_value) continue;
        const int moved = nodal_linked_value(name, *before_value, from, to);
        if (moved == *before_value) continue;
        value[d] = moved;
        touched[d] = true;
        self(self, d, *before_value, moved);
      }
      propagating[source] = false;
    };
    step(step, part, before, after);
    for (uint8_t p = 0; p < kNodalRegionPartCount; ++p)
      if (touched[p]) plan.writes[plan.count++] = {p, value[p]};
    return plan;
  }

  // Region links are the only state the source plugin saves.
  struct RegionLink { std::string region; uint8_t source; uint8_t destination; };
  std::vector<RegionLink> region_links() const {
    std::scoped_lock lock(mutex_);
    std::vector<RegionLink> result;
    for (const auto& [region, s, d] : region_links_)
      result.push_back({std::string(kNodalRegions[region].id), s, d});
    return result;
  }
  void clear_links() {
    std::scoped_lock lock(mutex_);
    for (auto& row : target_masks_)
      for (auto& cell : row) cell.store(0, std::memory_order_release);
    param_links_.clear();
    region_links_.clear();
    link_count_.store(0, std::memory_order_release);
  }

 private:
  static constexpr uint16_t bit(std::size_t region) { return static_cast<uint16_t>(1u << region); }
  static bool valid_pair(uint8_t source, uint8_t destination) {
    return source < kNodalRegionPartCount && destination < kNodalRegionPartCount &&
           source != destination;
  }
  static constexpr std::size_t kMaxParameters = 256;
  static std::size_t parameter_index(std::string_view name) {
    for (std::size_t i = 0; i < std::size(nodal_parameter_texts); ++i)
      if (nodal_parameter_texts[i].name == name) return i;
    return kMaxParameters;
  }
  void publish_target(std::string_view name, uint8_t source) {
    const auto index = parameter_index(name);
    if (index >= kMaxParameters) return;
    uint8_t mask = 0;
    for (const auto& [s, d, n] : param_links_)
      if (s == source && n == name) mask |= static_cast<uint8_t>(1u << d);
    target_masks_[source][index].store(mask, std::memory_order_release);
  }
  bool add_locked(std::string_view name, uint8_t source, uint8_t destination) {
    // Only the direct reverse of a link is refused. Longer rings are allowed:
    // propagation guards each source against re-entry instead.
    if (param_links_.count({destination, source, std::string(name)})) return false;
    if (param_links_.count({source, destination, std::string(name)})) return false;
    const auto added = param_links_.insert({source, destination, std::string(name)}).second;
    publish_target(name, source);
    link_count_.store(param_links_.size(), std::memory_order_release);
    return added;
  }
  bool remove_locked(std::string_view name, uint8_t source, uint8_t destination) {
    const auto removed = param_links_.erase({source, destination, std::string(name)}) != 0;
    publish_target(name, source);
    link_count_.store(param_links_.size(), std::memory_order_release);
    return removed;
  }

  std::array<std::atomic<uint16_t>, kNodalRegionPartCount> locked_{};
  mutable std::mutex mutex_;
  std::set<std::tuple<uint8_t, uint8_t, std::string>> param_links_;
  std::set<std::tuple<std::size_t, uint8_t, uint8_t>> region_links_;
  std::atomic<std::size_t> link_count_{0};
  std::array<std::array<std::atomic<uint8_t>, kMaxParameters>, kNodalRegionPartCount> target_masks_{};
};

// Put the locked parameters' values of `previous` into `loaded`, so a patch
// load leaves them as they were. `part` is the part a single patch lands on,
// or nullopt for a performance, which can change every part.
inline void nodal_keep_locked_values(n2x::State::MultiDump& loaded,
                                     const n2x::State::MultiDump& previous,
                                     const NodalRegionState& state,
                                     std::optional<uint8_t> part) {
  for (uint8_t p = 0; p < kNodalRegionPartCount; ++p) {
    if (part && *part != p) continue;
    const auto names = state.locked_parameter_names(p);
    if (names.empty()) continue;
    n2x::State::SingleDump before{}, after{};
    n2x::State::extractSingleFromMulti(before, previous, p);
    n2x::State::extractSingleFromMulti(after, loaded, p);
    for (const auto name : names)
      if (const auto value = nodal_read_param(before, name)) nodal_write_param(after, name, *value);
    n2x::State::copySingleToMulti(loaded, after, p);
  }
}

// The linked regions as a state blob: a count, then for each link its region id
// (length-prefixed), source part and destination part. Empty when none.
inline std::vector<uint8_t> nodal_encode_region_links(const NodalRegionState& state) {
  const auto links = state.region_links();
  std::vector<uint8_t> out;
  if (links.empty()) return out;
  const auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i))); };
  u32(static_cast<uint32_t>(links.size()));
  for (const auto& link : links) {
    u32(static_cast<uint32_t>(link.region.size()));
    out.insert(out.end(), link.region.begin(), link.region.end());
    out.push_back(link.source);
    out.push_back(link.destination);
  }
  return out;
}

// Restoring links adds them to the state without touching the parts' values.
// A link to a region this build does not know, or to a part it does not have,
// is skipped; a truncated blob restores what it holds up to the damage.
inline void nodal_restore_region_links(NodalRegionState& state, std::span<const uint8_t> bytes) {
  std::size_t at = 0;
  const auto u32 = [&]() -> std::optional<uint32_t> {
    if (bytes.size() - at < 4) return std::nullopt;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= uint32_t(bytes[at + i]) << (8 * i);
    at += 4;
    return v;
  };
  const auto count = u32();
  if (!count) return;
  for (uint32_t i = 0; i < *count; ++i) {
    const auto length = u32();
    if (!length || bytes.size() - at < std::size_t{*length} + 2) return;
    const std::string id(reinterpret_cast<const char*>(bytes.data() + at), *length);
    at += *length;
    const auto source = bytes[at++], destination = bytes[at++];
    if (const auto region = nodal_region_index(id)) state.link_region(*region, source, destination);
  }
}

}  // namespace pulp_importer_native_nodal
