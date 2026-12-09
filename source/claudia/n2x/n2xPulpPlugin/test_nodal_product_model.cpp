#include "nodal_product_model.hpp"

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
  const auto cutoff_offset = n2x::State::getOffsetInSingleDump(n2x::Cutoff);
  require(cutoff_offset + 1 < single.size() &&
              n2x::State::changeDumpParameter(single, cutoff_offset, 91),
          "set_cutoff");
  n2x::State::copySingleToMulti(multi, single, 0);
  return {multi.begin(), multi.begin() + n2x::g_multiDumpSize};
}

NodalStoreSelection make_selection(bool performance = false) {
  const auto identity = performance
      ? [&] {
          n2x::State::MultiDump multi{};
          n2x::State::createDefaultMulti(multi, n2x::MultiDumpBankA);
          return std::vector<uint8_t>(multi.begin(), multi.begin() + n2x::g_multiDumpSize);
        }()
      : [&] {
          n2x::State::SingleDump single{};
          n2x::State::createDefaultSingle(single, 3, n2x::SingleDumpBankB);
          return std::vector<uint8_t>(single.begin(), single.begin() + n2x::g_singleDumpSize);
        }();
  NodalStoreSelection selection;
  selection.path = std::filesystem::path("User Bank") / "Factory.syx";
  selection.patch.program = identity[n2x::IdxMsgSpec];
  selection.patch.performance = performance;
  selection.patch.name = performance ? "Factory Performance" : "Factory Program";
  selection.patch.identity = identity;
  selection.overwrite_allowed = true;
  return selection;
}
}

int main() {
  const auto state = make_state(7);
  const auto selected = make_selection();
  const auto model = nodal_product_model_snapshot(state, 0, selected);
  require(model.has_value(), "valid_model");
  require(model->lfo2_dest_value == 7, "lfo2_dest_authoritative");
  require(model->cutoff_value == 91, "cutoff_authoritative");
  const auto low = nodal_product_model_snapshot(make_state(0), 0, selected);
  require(low && low->lfo2_dest_value == 0, "lfo2_dest_lower_bound");
  const auto high = nodal_product_model_snapshot(make_state(8), 0, selected);
  require(high && high->lfo2_dest_value == 8, "lfo2_dest_upper_bound");
  require(!nodal_product_model_snapshot(make_state(9), 0, selected),
          "lfo2_dest_out_of_range_rejected");
  require(model->patch_name == "Factory Program", "selected_patch_name");
  require(model->patch_datasource == "Factory", "selected_datasource_source_name");
  require(model->patch_categories == "Program", "selected_category");
  require(model->patch_tags.find("Program") != std::string::npos, "selected_tags");
  require(model->status == "selected", "selected_status");
  require(model->selected_identity == selected.patch.identity, "selected_identity_readback");
  require(model->patch_selection_kind == NodalStoreSelectionKind::LocalStorage &&
              model->patch_overwrite_allowed,
          "local_selection_overwrite_permission");

  auto imported = selected;
  imported.kind = NodalStoreSelectionKind::ImportedFile;
  imported.path = "/tmp/Imported Factory.syx";
  imported.overwrite_allowed = false;
  const auto imported_model = nodal_product_model_snapshot(state, 0, imported);
  require(imported_model && imported_model->patch_datasource == "Imported Factory.syx" &&
              !imported_model->patch_overwrite_allowed,
          "imported_source_name_without_overwrite");

  auto current = selected;
  current.kind = NodalStoreSelectionKind::CurrentBuffer;
  current.path.clear();
  current.datasource = "Current edit buffer";
  current.overwrite_allowed = false;
  const auto current_model = nodal_product_model_snapshot(state, 0, current);
  require(current_model && current_model->patch_datasource == "Current edit buffer" &&
              current_model->patch_selection_kind == NodalStoreSelectionKind::CurrentBuffer,
          "current_buffer_selection");

  const auto performance = nodal_product_model_snapshot(state, 0, make_selection(true));
  require(performance && performance->patch_performance &&
              performance->patch_categories == "Performance",
          "performance_metadata");

  require(!nodal_product_model_snapshot(state, 4, selected), "invalid_part_rejected");
  require(!nodal_product_model_snapshot(std::span<const uint8_t>(state).first(714), 0,
                                        selected),
          "missing_state_rejected");
  auto malformed = state;
  malformed[0] = 0;
  require(!nodal_product_model_snapshot(malformed, 0, selected), "invalid_state_rejected");
  require(!nodal_product_model_snapshot(state, 0, std::nullopt),
          "missing_selection_rejected_without_fixture");
  auto no_identity = selected;
  no_identity.kind = NodalStoreSelectionKind::Rom;
  no_identity.patch.identity.clear();
  require(!nodal_product_model_snapshot(state, 0, no_identity),
          "rom_without_payload_rejected_typed_negative");
  auto deselected = selected;
  deselected.kind = NodalStoreSelectionKind::Deselected;
  require(!nodal_product_model_snapshot(state, 0, deselected),
          "deselected_rejected_typed_negative");
  auto invalid_selection = selected;
  invalid_selection.patch.identity.clear();
  require(!nodal_product_model_snapshot(state, 0, invalid_selection),
          "invalid_selection_rejected_without_fixture");
  auto wrong_program = selected;
  wrong_program.patch.program ^= 1;
  require(!nodal_product_model_snapshot(state, 0, wrong_program),
          "identity_program_mismatch_rejected");

  std::puts("native Nodal product model: PASS");
}
