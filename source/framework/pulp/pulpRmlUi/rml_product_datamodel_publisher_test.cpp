#include "frame_recorder.hpp"
#include "compat_element.hpp"
#include "rml_product_datamodel_publisher.hpp"

#include <RmlUi/Core.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {
void require(bool value, const char* message) {
  if (value) return;
  std::fprintf(stderr, "RML_PRODUCT_PUBLISHER_FAIL %s\n", message);
  std::exit(1);
}
}  // namespace

int main() {
  pulp::rml::CoreInstance core;
  pulp::rml::FrameRecorder renderer(core);
  pulp::rml::SetRenderInterface(core, &renderer);
  require(pulp::rml::Initialise(core), "initialise");
  pulp::rml::InitialiseLua(core);

  auto* context = pulp::rml::CreateContext(core, "publisher", {320, 180});
  require(context != nullptr, "context");
  auto part = context->CreateDataModel("partCurrent");
  auto patch = context->CreateDataModel("patchmanager");
  require(static_cast<bool>(part) && static_cast<bool>(patch), "models");
  int next_actions = 0;
  int previous_actions = 0;
  int tab_actions = 0;
  int duplicate_button_actions = 0;
  bool reject_next = false;
  pulp::rml::CompatInstancer compat_instancer(
      {}, {}, [&](std::string_view id) {
        if (id == "tab-main" || id == "tab-bad-group" || id == "tab-unscoped") {
          ++duplicate_button_actions;
          return false;
        }
        if (id == "PresetNext") {
          ++next_actions;
          return !reject_next;
        }
        if (id == "PresetPrev") {
          ++previous_actions;
          return true;
        }
        return false;
      }, [&](std::string_view group, std::string_view page) {
        ++tab_actions;
        return group == "pages" && page == "main" && tab_actions == 1;
      });
  pulp::rml::RegisterElementInstancer("button", &compat_instancer);
  int control_syncs = 0;

  pulp_importer_rml::ProductDataModelPublisher publisher(
      core, part, patch, [&](int value) {
        (void)value;
        return true;
      },
      [&] { ++control_syncs; });
  require(publisher.bind(), "bind");

  const auto document_path = std::filesystem::path(PULP_RML_FIXTURE_DIR) /
                             "publisher.rml";
  auto* document = context->LoadDocument(document_path.string().c_str());
  require(document != nullptr, "document");
  document->Show();
  auto* next_button = document->GetElementById("PresetNext");
  auto* previous_button = document->GetElementById("PresetPrev");
  auto* unknown_button = document->GetElementById("UnknownAction");
  auto* tab_main = document->GetElementById("tab-main");
  auto* tab_bad_group = document->GetElementById("tab-bad-group");
  auto* tab_unscoped = document->GetElementById("tab-unscoped");
  require(next_button && previous_button && next_button->DispatchEvent("click", {}) &&
              previous_button->DispatchEvent("click", {}) && next_actions == 1 &&
              previous_actions == 1 &&
              next_button->GetAttribute<Rml::String>("data-action-accepted", "") == "1",
          "source_preset_button_actions");
  require(tab_main && tab_main->DispatchEvent("click", {}) && tab_actions == 1 &&
              tab_main->GetAttribute<Rml::String>("data-tab-accepted", "") == "1" &&
              tab_main->GetAttribute<Rml::String>("data-tab-selected", "") == "main",
          "accepted_scoped_tab_action");
  require(duplicate_button_actions == 0, "tab_action_not_duplicated_as_button_action");
  require(tab_main->DispatchEvent("click", {}) && tab_actions == 2 &&
              tab_main->GetAttribute<Rml::String>("data-tab-accepted", "") == "" &&
              tab_main->GetAttribute<Rml::String>("data-tab-selected", "") == "",
          "rejected_tab_clears_previous_selection");
  require(tab_bad_group && tab_bad_group->DispatchEvent("click", {}) && tab_actions == 3 &&
              tab_bad_group->GetAttribute<Rml::String>("data-tab-accepted", "") == "" &&
              tab_bad_group->GetAttribute<Rml::String>("data-tab-selected", "") == "" &&
              tab_unscoped && tab_unscoped->DispatchEvent("click", {}) && tab_actions == 3,
          "rejected_tab_actions_fail_closed");
  reject_next = true;
  require(next_button->DispatchEvent("click", {}) &&
              next_button->GetAttribute<Rml::String>("data-action-accepted", "") == "",
          "rejected_button_clears_acceptance");
  require(unknown_button && unknown_button->DispatchEvent("click", {}) &&
              unknown_button->GetAttribute<Rml::String>("data-action-accepted", "") == "",
          "unknown_button_action_rejected");

  pulp_importer_rml::DirectFields selected;
  selected.part_current = 2;
  selected.lfo2_dest_value = 7;
  selected.patch_name = "Factory Program";
  selected.patch_datasource = "Factory";
  selected.patch_categories = "Lead";
  selected.patch_tags = "classic, test";
  selected.status = "selected";
  require(publisher.publish_fields(selected), "publish_selected");
  require(control_syncs == 1, "control_sync_after_lfo_dirty");
  require(!publisher.dirty("Lfo2Dest_value"),
          "repeated_lfo_dirty_suppressed");
  require(control_syncs == 1, "repeated_lfo_control_sync_suppressed");
  renderer.begin_frame();
  require(context->Update() && context->Render(), "selected_render");

  const auto* part_element = document->GetElementById("part");
  const auto* patch_element = document->GetElementById("patch");
  require(part_element && patch_element, "elements");
  require(part_element->GetAttribute<Rml::String>("data-part", "") == "2" &&
              part_element->GetAttribute<Rml::String>("data-lfo", "") == "7" &&
              part_element->GetAttribute<Rml::String>("data-lfo-text", "") == "7" &&
              part_element->GetAttribute<Rml::String>("data-lfo-min", "") == "0" &&
              part_element->GetAttribute<Rml::String>("data-lfo-max", "") == "8" &&
              part_element->GetAttribute<Rml::String>("data-lfo-default", "") == "0",
          "selected_part_readback");
  require(patch_element->GetAttribute<Rml::String>("data-name", "") ==
              "Factory Program" &&
              patch_element->GetAttribute<Rml::String>("data-source", "") ==
              "Factory" &&
              patch_element->GetAttribute<Rml::String>("data-categories", "") ==
              "Lead" &&
              patch_element->GetAttribute<Rml::String>("data-tags", "") ==
              "classic, test" &&
              patch_element->GetAttribute<Rml::String>("data-status", "") ==
              "selected",
          "selected_patch_readback");

  require(publisher.apply(selected), "apply_same");
  require(!publisher.dirty("Lfo2Dest_value"), "same_value_not_dirty");
  require(control_syncs == 1, "same_value_no_control_sync");
  auto dirty_handle = publisher.part_handle();
  require(!dirty_handle.IsVariableDirty("Lfo2Dest_value"),
          "same_value_clean_handle");

  auto cleared = selected;
  cleared.patch_name.reset();
  cleared.patch_datasource.reset();
  cleared.patch_categories.reset();
  cleared.patch_tags.reset();
  cleared.status.reset();
  require(publisher.publish_fields(cleared), "publish_clear");
  renderer.begin_frame();
  require(context->Update() && context->Render(), "clear_render");
  require(part_element->GetAttribute<Rml::String>("data-part", "") == "2" &&
              patch_element->GetAttribute<Rml::String>("data-name", "") == "" &&
              patch_element->GetAttribute<Rml::String>("data-source", "") == "" &&
              patch_element->GetAttribute<Rml::String>("data-categories", "") == "" &&
              patch_element->GetAttribute<Rml::String>("data-tags", "") == "" &&
              patch_element->GetAttribute<Rml::String>("data-status", "") == "",
          "deselection_clear");

  // The setter is deliberately supplied to the publisher and remains a
  // host-owned callback.  This document contains no synthetic control
  // instancer, so an actual product gesture is left to the host integration
  // test rather than being inferred from a DOM click.

  pulp::rml::RemoveContext(core, "publisher");
  pulp::rml::Shutdown(core);
  std::puts("RML_PRODUCT_DATAMODEL_PUBLISHER_PASS");
}
