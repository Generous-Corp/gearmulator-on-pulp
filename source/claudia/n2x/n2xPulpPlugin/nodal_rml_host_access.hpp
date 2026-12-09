#pragma once

#include "nodal_product_model.hpp"
#include "nodal_focus_activity.hpp"
#include "nodal_midi_ports.hpp"
#include "nodal_store_selection.hpp"
#include "nodal_skin_variables.hpp"
#include "nodal_menu_model.hpp"
#include "nodal_rml_parameter_overlays.hpp"
#include "nodal_rml_patch_manager_page.hpp"
#include "nodal_rml_settings_host.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Rml {
class Element;
class ElementDocument;
}

namespace pulp_importer_native_nodal {

struct NodalRmlDisplayState final {
  std::string patch_name, rom_name, version;
};

struct NodalRmlMidiNote final {
  bool note_on = false;
  uint8_t note = 0;
  uint8_t velocity = 0;
  uint8_t channel = 1;  // Source Lua API uses MIDI's 1-based channels.
};

enum class NodalRmlLogType : uint8_t { Always = 0, Error, Warning, Info, Debug };

// Renderer-neutral projection of the source PatchManager save menu.  The
// opaque id is scoped to the current product instance and menu generation;
// callers must hand it back through rml_store_menu_select().  Keeping paths
// and store-service types out of this seam prevents an Rml document from
// bypassing the product's stale-selection checks.
struct NodalRmlBrowserRow final {
  uint32_t row = 0;
  std::string name;
  std::string datasource;
  std::string categories;
  std::string tags;
  bool performance = false;
};

struct NodalRmlBrowserCatalog final {
  uint64_t generation = 0;
  std::vector<NodalRmlBrowserRow> rows;
};

struct NodalRmlStoreMenuItem final {
  uint32_t id = 0;
  std::string label;
  bool separator = false;
  bool enabled = true;
};

// Private, opt-in seam for the RmlUi host probe.  It keeps the product
// projection beside NativeNodalProcessor so the probe cannot manufacture
// selection metadata or bypass the worker-owned state path.  Shipping AU/CLAP
// adapters do not depend on this interface.
class NodalRmlHostAccess {
 public:
  virtual ~NodalRmlHostAccess() = default;
  virtual std::shared_ptr<NodalSkinVariables> rml_skin_variables() {
    return skin_variables_;
  }
  std::shared_ptr<const NodalSkinVariables> rml_skin_variables() const {
    return skin_variables_;
  }
  virtual std::optional<NodalProductModelSnapshot> rml_snapshot() const = 0;
  // Publication edge for UI-bound state. Implementations advance this when
  // StateStore, browser selection/catalog, lifecycle, or async feedback can
  // change a bound field. The default keeps existing fakes source-compatible.
  virtual uint64_t rml_model_generation() const { return 0; }
  virtual NodalRmlDisplayState rml_display_state() const { return {}; }
  virtual uint64_t rml_focus_begin() { return 0; }
  virtual void rml_focus_end() {}
  virtual std::optional<NodalFocusActivity> rml_poll_focus_activity() { return {}; }
  virtual uint64_t rml_focus_dropped() const { return 0; }

  virtual std::string_view rml_display_parameter(std::string_view name) const { return name; }
  virtual NodalStoreSelectionState::Snapshot rml_selection() const = 0;
  virtual uint8_t rml_selected_part() const { return 0; }
  virtual bool rml_arp_hold_lit() const { return false; }
  virtual uint64_t rml_arp_hold_feedback_generation() const { return 0; }
  virtual bool rml_write_lfo2_dest(int value) = 0;
  // Product parameter writes remain an explicit allowlist in each adapter.
  // The default rejects unknown actions so fixture/fake hosts cannot imply support.
  virtual bool rml_write_cutoff(int) { return false; }
  virtual bool rml_write_parameter(std::string_view, int) { return false; }
  // UI gesture boundaries are part of the host automation contract. The
  // default keeps test fakes source-compatible; AU adapters override these
  // to forward Touch/Release to the host.
  virtual void rml_begin_parameter_gesture(std::string_view) {}
  virtual void rml_end_parameter_gesture(std::string_view) {}
  virtual std::optional<int> rml_read_parameter(std::string_view) const { return std::nullopt; }
  // Read-only visual feedback may reflect the current StateStore edit buffer
  // before a Browser row has been selected. This never authorizes a write;
  // adapters may keep rml_read_parameter fail-closed for stale selections.
  virtual std::optional<int> rml_read_visual_parameter(std::string_view name) const {
    return rml_read_parameter(name);
  }
  // Lua addresses canonical source parameters, independent of VM Map's
  // visual overlays. Product adapters override these when UI routing differs.
  virtual bool rml_lua_write_parameter(std::string_view name, int value) {
    return rml_write_parameter(name, value);
  }
  virtual std::optional<int> rml_lua_read_parameter(std::string_view name) const {
    return rml_read_parameter(name);
  }
  // The patch manager page over the upstream patch database, attached to the
  // document's #patchmanager element. nullptr keeps the legacy flat catalog.
  virtual std::unique_ptr<NodalRmlPatchManagerPage> rml_patch_manager_page(Rml::Element*) {
    return nullptr;
  }
  // The Settings window over the skin document. nullptr: this host has none.
  virtual std::unique_ptr<NodalRmlSettingsHost> rml_settings_host(Rml::ElementDocument*) {
    return nullptr;
  }
  // The editor's context menu for a right-click on `parameter`'s control, or
  // on an empty area when `parameter` is empty. An empty menu means this host
  // has none and the view offers only the editor scale.
  virtual NodalMenuModel rml_context_menu(std::string_view /*parameter*/,
                                          double /*scale_percent*/) {
    return {};
  }
  // Carry out the choice of a menu entry the product built. The scale entry
  // belongs to the view and does not come here.
  virtual bool rml_run_menu_action(const NodalMenuAction&) { return false; }
  // Whether the control of `parameter` shows a lock or link mark for the part
  // the editor shows.
  virtual NodalParameterOverlayState rml_parameter_overlay(std::string_view /*parameter*/) const {
    return {};
  }
  // MIDI Learn. The editor shows an overlay over every bound control while the
  // mode is on; the overlay says whether the control is mapped (and to what),
  // unmapped, or waiting for a controller to move.
  virtual bool rml_midi_learn_mode() const { return false; }
  virtual void rml_set_midi_learn_mode(bool) {}
  virtual NodalMidiLearnOverlay rml_midi_learn_overlay(std::string_view /*parameter*/) const { return {}; }
  // UI thread, once per frame: takes up a finished learning gesture.
  virtual void rml_midi_learn_tick() {}
  // A left click on a control's overlay starts learning for it; a right click
  // cancels the learning of that control, or clears the mapping of another.
  virtual bool rml_midi_learn_click(std::string_view /*parameter*/) { return false; }
  virtual bool rml_midi_learn_context_click(std::string_view /*parameter*/) { return false; }
  virtual bool rml_select_row(uint32_t row, bool program_mode) = 0;
  virtual bool rml_step_preset(bool next) = 0;
  virtual NodalRmlBrowserCatalog rml_browser_catalog() const { return {}; }
  virtual std::vector<NodalRmlStoreMenuItem> rml_store_menu() const { return {}; }
  virtual bool rml_store_menu_select(uint32_t) { return false; }
  virtual bool rml_select_page(uint8_t page) { return page < 3; }
  virtual uint8_t rml_page() const { return 0; }
  // Bumped when the product wants its document loaded again (the Settings
  // window's renderer toggle, as the original reloads its skin). 0: never.
  virtual uint64_t rml_document_generation() const { return 0; }
  virtual NodalMidiPorts rml_midi_ports(NodalMidiDirection, bool) { return {}; }
  virtual bool rml_select_midi_port(NodalMidiDirection, std::string_view) { return false; }
  virtual bool rml_program_mode() const { return true; }
  virtual bool rml_vm_map_mode() const { return false; }
  virtual bool rml_select_part(uint8_t part) { return part < 4; }
  // Source-authored buttons without a `param` attribute (panic, Arp Hold,
  // mode selectors, and VM Map) retain their product action identity here.
  // Unknown IDs are rejected rather than treated as generic writes.
  virtual bool rml_button_action(std::string_view) { return false; }
  virtual std::optional<NodalRmlMidiNote> rml_poll_midi_note() = 0;
  virtual void rml_deselect() = 0;
  virtual void rml_log(NodalRmlLogType, std::string_view) {}

 private:
  std::shared_ptr<NodalSkinVariables> skin_variables_ =
      std::make_shared<NodalSkinVariables>();
};

}  // namespace pulp_importer_native_nodal
