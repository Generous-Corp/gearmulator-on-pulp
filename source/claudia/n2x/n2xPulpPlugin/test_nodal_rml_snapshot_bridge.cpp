#include "nodal_product_model.hpp"
#include "rml_product_host_adapter.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

using namespace pulp_importer_native_nodal;
using pulp_importer_rml::DirectFields;
using pulp_importer_rml::ProductHostAdapter;
using pulp_importer_rml::ProductSnapshot;

namespace {
void require(bool value, const char* message) {
  if (value) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  std::exit(1);
}

std::vector<uint8_t> make_state(uint8_t part, uint8_t destination) {
  n2x::State::MultiDump multi{};
  n2x::State::createDefaultMulti(multi, n2x::MultiDumpBankA);
  n2x::State::SingleDump single{};
  n2x::State::createDefaultSingle(single, part, n2x::SingleDumpBankA);
  const auto offset = n2x::State::getOffsetInSingleDump(n2x::Lfo2Dest);
  const bool changed = offset + 1 < single.size() &&
      n2x::State::changeDumpParameter(single, offset, destination);
  require(changed || n2x::State::getSingleParam(single, n2x::Lfo2Dest, 0) ==
                          destination,
          "set_lfo2_dest");
  n2x::State::copySingleToMulti(multi, single, part);
  return {multi.begin(), multi.begin() + n2x::g_multiDumpSize};
}

NodalStoreSelection make_selection() {
  n2x::State::SingleDump single{};
  n2x::State::createDefaultSingle(single, 3, n2x::SingleDumpBankB);
  const auto identity = std::vector<uint8_t>(
      single.begin(), single.begin() + n2x::g_singleDumpSize);
  NodalStoreSelection selection;
  selection.path = std::filesystem::path("User Bank") / "Factory.syx";
  selection.patch.program = identity[n2x::IdxMsgSpec];
  selection.patch.name = "Factory Program";
  selection.patch.identity = identity;
  return selection;
}

ProductSnapshot to_rml(const NodalProductModelSnapshot& model) {
  return {model.part,
          model.lfo2_dest_value,
          model.patch_name,
          model.patch_datasource,
          model.patch_categories,
          model.patch_tags,
          model.status};
}

std::optional<ProductSnapshot> model_at(uint8_t part, int destination,
                                        const NodalStoreSelection& selection) {
  const auto model = nodal_product_model_snapshot(
      make_state(part, static_cast<uint8_t>(destination)), part, selection);
  if (!model) return std::nullopt;
  return to_rml(*model);
}
}  // namespace

int main() {
  const auto selection = make_selection();
  const auto initial_model = nodal_product_model_snapshot(
      make_state(0, 2), 0, selection);
  require(initial_model.has_value(), "native_model_projection");

  std::vector<DirectFields> published;
  std::vector<std::string> dirty;
  std::vector<ProductHostAdapter::GesturePhase> gestures;
  int writes = 0;
  ProductHostAdapter adapter(
      [&](const DirectFields& fields) {
        published.push_back(fields);
        return true;
      },
      [&](std::string_view field) { dirty.emplace_back(field); },
      [&](uint8_t part, int value, ProductHostAdapter::GesturePhase phase) {
        ++writes;
        gestures.push_back(phase);
        return model_at(part, value, selection);
      },
      [&](uint8_t part) { return model_at(part, 3, selection); });

  require(adapter.publish(to_rml(*initial_model)), "rml_publication");
  require(adapter.fields() && adapter.fields()->part_current == 0 &&
              adapter.fields()->lfo2_dest_value == 2 &&
              adapter.fields()->patch_name == "Factory Program" &&
              adapter.fields()->patch_datasource == "Factory",
          "rml_fields_match_native_model");
  require(published.size() == 1 && dirty.size() == 7,
          "initial_publication_dirty_contract");

  require(adapter.set_lfo2_dest(7, ProductHostAdapter::GesturePhase::Begin),
          "rml_authoritative_write");
  require(writes == 1 && gestures.front() == ProductHostAdapter::GesturePhase::Begin &&
              adapter.fields()->lfo2_dest_value == 7,
          "rml_write_readback");
  require(adapter.rebind_current_part(1), "rml_part_rebind");
  require(adapter.fields() && adapter.fields()->part_current == 1 &&
              adapter.fields()->lfo2_dest_value == 3,
          "rml_part_rebind_readback");

  // Invalid values are rejected by the renderer-neutral seam before they can
  // reach the native model callback.
  require(!adapter.set_lfo2_dest(9), "rml_invalid_range_rejected");
  require(!adapter.publish(ProductSnapshot{0, 2, "", "Factory", "Program", "Lead",
                                           "selected"}),
          "rml_invalid_metadata_rejected");
  require(adapter.fields() && adapter.fields()->part_current == 1,
          "invalid_publication_preserves_model");

  std::puts("native Nodal RmlUi snapshot bridge: PASS");
}
