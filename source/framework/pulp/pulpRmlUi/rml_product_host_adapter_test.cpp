#include "rml_product_host_adapter.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace pulp_importer_rml;

namespace {
void require(bool value, const char* message) {
  if (value) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  std::exit(1);
}

ProductSnapshot snapshot(uint8_t part, int destination) {
  return {part, destination, "Factory Program", "Factory", "Program", "Lead",
          "selected"};
}

ProductSnapshot browser_snapshot(uint8_t part, int destination, bool next) {
  return {part, destination, next ? "Next Program" : "Previous Program",
          next ? "User" : "Factory", next ? "Pad" : "Keys",
          next ? "moving" : "original", "selected"};
}
}  // namespace

int main() {
  std::vector<DirectFields> published;
  std::vector<std::string> dirty;
  int writes = 0;
  bool reject_preset = false;
  bool reject_store = false;
  std::vector<ProductHostAdapter::BrowserAction> browser_actions;
  ProductHostAdapter::GesturePhase phase = ProductHostAdapter::GesturePhase::End;
  ProductHostAdapter adapter(
      [&](const DirectFields& fields) {
        published.push_back(fields);
        return true;
      },
      [&](std::string_view name) { dirty.emplace_back(name); },
      [&](uint8_t part, int value, ProductHostAdapter::GesturePhase gesture) {
        ++writes;
        phase = gesture;
        return std::optional<ProductSnapshot>(snapshot(part, value));
      },
      [&](uint8_t part) { return std::optional<ProductSnapshot>(snapshot(part, 3)); },
      [&](bool next) -> std::optional<ProductSnapshot> {
        if (reject_preset) return std::nullopt;
        return browser_snapshot(next ? 2 : 1, next ? 8 : 1, next);
      },
      [&](ProductHostAdapter::BrowserAction action)
          -> std::optional<ProductSnapshot> {
        browser_actions.push_back(action);
        if (reject_preset) return std::nullopt;
        if (reject_store && action != ProductHostAdapter::BrowserAction::Next &&
            action != ProductHostAdapter::BrowserAction::Previous)
          return std::nullopt;
        switch (action) {
          case ProductHostAdapter::BrowserAction::Next:
            return browser_snapshot(2, 8, true);
          case ProductHostAdapter::BrowserAction::Previous:
            return browser_snapshot(1, 1, false);
          case ProductHostAdapter::BrowserAction::StoreProgram:
            return snapshot(1, 1);
          case ProductHostAdapter::BrowserAction::StorePerformance:
            return snapshot(1, 2);
        }
        return std::nullopt;
      });

  require(adapter.publish(snapshot(0, 2)), "positive publication");
  require(adapter.fields() && adapter.fields()->part_current == 0 &&
              adapter.fields()->lfo2_dest_value == 2 &&
              adapter.fields()->patch_name == "Factory Program",
          "direct fields");
  require(published.size() == 1 && dirty.size() == 7, "initial dirty fields");
  const auto dirty_before_equal = dirty.size();
  require(adapter.publish(snapshot(0, 2)), "same snapshot publication");
  require(dirty.size() == dirty_before_equal, "same snapshot not dirty");
  require(adapter.set_lfo2_dest(7, ProductHostAdapter::GesturePhase::Begin),
          "write and readback");
  require(writes == 1 && phase == ProductHostAdapter::GesturePhase::Begin &&
              adapter.fields()->lfo2_dest_value == 7,
          "gesture write");
  require(!adapter.set_lfo2_dest(9), "invalid range rejected");
  require(adapter.apply_control_action({"Lfo2Dest", 6}),
          "source_control_action_write_and_readback");
  require(adapter.fields() && adapter.fields()->lfo2_dest_value == 6,
          "source_control_action_published");
  require(!adapter.apply_control_action({"UnknownParameter", 6}),
          "source_unknown_action_rejected");
  require(!adapter.apply_control_action({"Lfo2Dest", 9}),
          "source_out_of_range_action_rejected");
  require(adapter.rebind_current_part(1) && adapter.fields()->part_current == 1,
          "current part rebind");

  const auto published_before_next = published.size();
  const auto dirty_before_next = dirty.size();
  require(adapter.step_preset(true), "preset next authoritative replacement");
  require(published.size() == published_before_next + 1 &&
              adapter.fields()->part_current == 2 &&
              adapter.fields()->lfo2_dest_value == 8 &&
              adapter.fields()->patch_name == "Next Program" &&
              adapter.fields()->patch_datasource == "User" &&
              adapter.fields()->patch_categories == "Pad" &&
              adapter.fields()->patch_tags == "moving" &&
              dirty.size() == dirty_before_next + 6,
          "preset next publishes changed direct fields");
  require(!browser_actions.empty() &&
              browser_actions.back() == ProductHostAdapter::BrowserAction::Next,
          "preset next routes typed browser action");
  reject_preset = true;
  const auto published_before_rejected = published.size();
  const auto dirty_before_rejected = dirty.size();
  require(!adapter.step_preset(false), "rejected preset step");
  require(published.size() == published_before_rejected &&
              dirty.size() == dirty_before_rejected &&
              adapter.fields()->part_current == 2 &&
              adapter.fields()->lfo2_dest_value == 8,
          "rejected preset retains authoritative fields");
  reject_preset = false;

  require(adapter.store_program(), "program store authoritative replacement");
  require(browser_actions.back() == ProductHostAdapter::BrowserAction::StoreProgram &&
              adapter.fields()->patch_name == "Factory Program" &&
              adapter.fields()->lfo2_dest_value == 1,
          "program store routes and publishes");
  require(adapter.store_performance(),
          "performance store authoritative replacement");
  require(browser_actions.back() ==
              ProductHostAdapter::BrowserAction::StorePerformance &&
              adapter.fields()->lfo2_dest_value == 2,
          "performance store routes and publishes");
  reject_store = true;
  const auto published_before_store_reject = published.size();
  const auto dirty_before_store_reject = dirty.size();
  require(!adapter.store_program(), "rejected store action");
  require(published.size() == published_before_store_reject &&
              dirty.size() == dirty_before_store_reject &&
              adapter.fields()->lfo2_dest_value == 2,
          "rejected store preserves authoritative fields");

  require(adapter.publish(std::nullopt), "deselection publication");
  require(adapter.fields() && adapter.fields()->part_current == 1 &&
              adapter.fields()->lfo2_dest_value == 2 &&
              adapter.fields()->patch_name == std::nullopt &&
              adapter.fields()->patch_datasource == std::nullopt &&
              adapter.fields()->status == std::nullopt,
          "deselection clears patch fields");
  require(!adapter.set_lfo2_dest(3), "deselected setter rejected");

  ProductSnapshot invalid = snapshot(0, 2);
  invalid.patch_name.clear();
  const auto publication_count = published.size();
  require(!adapter.publish(invalid) && published.size() == publication_count,
          "typed negative invalid snapshot");
  require(!adapter.publish(snapshot(4, 2)), "typed negative invalid part");
  std::puts("RmlUi product host adapter: PASS");
}
