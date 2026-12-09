#include "nodal_product_binding.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace pulp_importer_native_nodal;
namespace {
void require(bool value, const char* message) {
  if (value) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  std::exit(1);
}

std::vector<uint8_t> make_state(uint8_t destination) {
  n2x::State::MultiDump multi{};
  n2x::State::createDefaultMulti(multi, n2x::MultiDumpBankA);
  n2x::State::SingleDump single{};
  n2x::State::createDefaultSingle(single, 0, n2x::SingleDumpBankA);
  const auto offset = n2x::State::getOffsetInSingleDump(n2x::Lfo2Dest);
  const bool changed = offset + 1 < single.size() &&
      n2x::State::changeDumpParameter(single, offset, destination);
  require(changed || n2x::State::getSingleParam(single, n2x::Lfo2Dest, 0) == destination,
          "set_lfo2_dest");
  n2x::State::copySingleToMulti(multi, single, 0);
  return {multi.begin(), multi.begin() + n2x::g_multiDumpSize};
}

NodalStoreSelection make_selection() {
  n2x::State::SingleDump single{};
  n2x::State::createDefaultSingle(single, 3, n2x::SingleDumpBankB);
  const auto identity = std::vector<uint8_t>(single.begin(),
                                             single.begin() + n2x::g_singleDumpSize);
  NodalStoreSelection selection;
  selection.path = std::filesystem::path("User Bank") / "Factory.syx";
  selection.patch.program = identity[n2x::IdxMsgSpec];
  selection.patch.performance = false;
  selection.patch.name = "Factory Program";
  selection.patch.identity = identity;
  return selection;
}

NodalProductModelSnapshot snapshot(uint8_t part, int destination) {
  const auto result = nodal_product_model_snapshot(make_state(
      static_cast<uint8_t>(destination)), part, make_selection());
  require(result.has_value(), "fixture_snapshot");
  return *result;
}
}

int main() {
  std::vector<std::string> published;
  std::vector<std::string> dirtied;
  std::vector<uint8_t> rebound_parts;
  std::optional<NodalProductModelSnapshot> authoritative = snapshot(0, 2);
  int writes = 0;
  std::vector<NodalProductModelBinding::GesturePhase> phases;
  bool return_mismatched_write = false;
  bool return_stale_identity = false;
  bool return_rebind_failure = false;
  bool return_stale_rebind = false;
  bool return_missing_rebind = false;

  NodalProductModelBinding binding(
      [&](const NodalProductModelSnapshot&, const NodalProductModelFields& fields) {
        published.push_back(fields.patch_name);
        return true;
      },
      [&](std::string_view name) { dirtied.emplace_back(name); },
      [&](uint8_t part, int value, NodalProductModelBinding::GesturePhase phase)
          -> std::optional<NodalProductModelSnapshot> {
        ++writes;
        phases.push_back(phase);
        authoritative = snapshot(part, value);
        if (return_mismatched_write) {
          auto mismatched = *authoritative;
          mismatched.lfo2_dest_value = value == 8 ? 7 : value + 1;
          return mismatched;
        }
        if (return_stale_identity) {
          auto stale = *authoritative;
          stale.selected_identity.clear();
          return stale;
        }
        return authoritative;
      },
      [&](uint8_t part) -> std::optional<NodalProductModelSnapshot> {
        if (return_missing_rebind) return std::nullopt;
        if (return_stale_rebind) return snapshot(0, 4);
        return snapshot(part, part + 1);
      },
      [&](uint8_t part, const NodalProductModelFields&) {
        rebound_parts.push_back(part);
        return !return_rebind_failure;
      },
      [&](const NodalProductModelSnapshot& value) {
        return !authoritative || value.selected_identity == authoritative->selected_identity;
      });

  require(binding.publish(*authoritative), "initial_publish");
  require(binding.fields() && binding.fields()->lfo2_dest_value == 2,
          "direct_field_readback");
  require(published.size() == 1 && dirtied.size() == 6,
          "initial_publish_and_dirty_fields");
  const auto dirty_before_equal = dirtied.size();
  require(binding.set_lfo2_dest(2), "equal_write_is_successful_noop");
  require(writes == 0 && dirtied.size() == dirty_before_equal,
          "equal_write_not_dirty");
  require(binding.set_lfo2_dest(7, NodalProductModelBinding::GesturePhase::Begin),
          "validated_write");
  require(writes == 1 && binding.fields()->lfo2_dest_value == 7,
          "write_readback");
  require(phases.size() == 1 && phases.front() == NodalProductModelBinding::GesturePhase::Begin,
          "gesture_begin_forwarded");
  require(dirtied.back() == "Lfo2Dest_value", "write_dirty_field");
  require(!binding.set_lfo2_dest(-1) && !binding.set_lfo2_dest(9),
          "range_rejected");
  require(writes == 1, "range_does_not_reach_writer");

  return_mismatched_write = true;
  const auto value_before_mismatch = binding.fields()->lfo2_dest_value;
  const auto dirty_before_mismatch = dirtied.size();
  require(!binding.set_lfo2_dest(6), "mismatched_readback_rejected");
  require(writes == 2 && binding.fields()->lfo2_dest_value == value_before_mismatch,
          "mismatched_readback_preserves_model");
  require(dirtied.size() == dirty_before_mismatch,
          "mismatched_readback_not_dirty");
  return_mismatched_write = false;
  return_stale_identity = true;
  const auto dirty_before_stale_identity = dirtied.size();
  require(!binding.set_lfo2_dest(6), "stale_identity_rejected");
  require(dirtied.size() == dirty_before_stale_identity,
          "stale_identity_not_dirty");
  return_stale_identity = false;

  require(binding.rebind_current_part(1), "part_rebind");
  require(binding.current_part() && *binding.current_part() == 1,
          "part_rebind_readback");
  require(rebound_parts.size() == 1 && rebound_parts.front() == 1,
          "part_rebind_callback");
  return_stale_rebind = true;
  const auto part_before_stale = *binding.current_part();
  require(!binding.rebind_current_part(2), "stale_part_rebind_rejected");
  require(binding.current_part() && *binding.current_part() == part_before_stale,
          "stale_part_rebind_preserves_model");
  return_stale_rebind = false;
  return_missing_rebind = true;
  require(!binding.rebind_current_part(2), "missing_part_rebind_rejected");
  require(rebound_parts.size() == 1, "failed_rebind_no_callback");
  return_missing_rebind = false;
  return_rebind_failure = true;
  const auto part_before_rebind_failure = *binding.current_part();
  require(!binding.rebind_current_part(2), "rebind_callback_failure");
  require(binding.current_part() && *binding.current_part() == part_before_rebind_failure,
          "rebind_callback_failure_preserves_model");
  return_rebind_failure = false;
  require(!binding.rebind_current_part(4), "invalid_part_rejected");
  require(!binding.publish(NodalProductModelSnapshot{}), "malformed_publish_rejected");

  std::puts("native Nodal product binding: PASS");
}
