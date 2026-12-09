#pragma once

// The Nodal Red 2x patch manager: the upstream pluginLib::patchManager::PatchManager
// (built without framework) with what n2x's PatchManager adds — its groups, the
// "Patch Type" tag group, the patch data logic, and activation into the
// product's edit buffers — plus the RmlUi page that shows it
// (pulp_patchmanager_ui, the P0 baseline UI).
//
// It reads and writes the same folder as the original plug-in:
// <Documents>/The Usual Suspects/NodalRed2x/patchmanager/, or
// $TUS_DATA_FOLDER/The Usual Suspects/NodalRed2x/patchmanager/.

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "jucePluginLib/patchmanager/patchmanager.h"
#include "jucePluginLib/programChangeRouter.h"

#include "nodal_device_midi_router.hpp"
#include "nodal_main_thread_driver.hpp"
#include "nodal_rml_patch_manager_page.hpp"

namespace Rml {
class Element;
}

namespace pulp_importer_native_nodal {

// pm_layout, pm_hideDuplicatesByHash, pm_hideDuplicatesByName. The original keeps them in
// <Product>/config/<Product>.xml, a settings file this build does not write; these live in a file
// of its own (PULP_NODAL_PM_CONFIG_PATH overrides its location).
int nodal_patch_manager_config_get(const std::string& key, int fallback);
void nodal_patch_manager_config_set(const std::string& key, int value);
// save_path: where the last export went
std::string nodal_patch_manager_config_get_string(const std::string& key, const std::string& fallback);
void nodal_patch_manager_config_set_string(const std::string& key, const std::string& value);

// Program changes of a MIDI bank that has a data source go to the patch manager
// instead of the device, as in jucePluginLib's Processor: the emulator worker
// runs every host and MIDI-input event of a block through ProgramChangeRouter.
// What the patch manager releases later on the main thread (held events, patches
// it loads there) waits here for the worker's next block.
class NodalProgramChangeRouting final : public NodalDeviceMidiRouter {
 public:
  pluginLib::ProgramChangeRouter& router() { return router_; }

  // ProgramChangeRouter::SendFunc for the patch manager: any thread
  void send_to_device(const synthLib::SMidiEvent& event);

 protected:
  uint8_t route_events(std::vector<synthLib::SMidiEvent>& events, const std::vector<uint8_t>& routed) override;

 private:
  pluginLib::ProgramChangeRouter router_;
  std::mutex released_mutex_;
  std::vector<synthLib::SMidiEvent> released_;  // in order, for the next block
  std::vector<synthLib::SMidiEvent> out_, front_, replacement_;
};

class NodalPatchManager final : public pluginLib::patchManager::PatchManager {
 public:
  struct Hooks {
    // the part the editor shows
    std::function<uint32_t()> current_part;
    // whether a program change may load into _part without the editor's activation
    std::function<bool(uint32_t part)> can_load_directly;
    // load _sysex (a single or a multi dump) into _part as n2x's Controller::activatePatch does
    std::function<bool(const std::vector<uint8_t>& sysex, uint32_t part, const pluginLib::patchDB::PatchPtr& patch)> activate;
    // the current single of _part, or the multi when _multi is set
    std::function<bool(std::vector<uint8_t>& out, uint32_t part, bool multi)> current_dump;
    // persistent per-product settings (pm_layout, pm_hideDuplicates*)
    std::function<int(const std::string&, int)> get_config;
    std::function<void(const std::string&, int)> set_config;
    // main thread: a program change loaded _patch into _part (what n2x's onPatchActivated shows)
    std::function<void(const pluginLib::patchDB::PatchPtr& patch, uint32_t part)> program_change_loaded;
  };

  // the settings folder the original uses
  static std::string data_folder();

  // `routing` (may be null) gets this as its program change handler; it must outlive this.
  NodalPatchManager(const std::string& folder, Hooks hooks, NodalProgramChangeRouting* routing = nullptr);
  ~NodalPatchManager() override;

  // PatchManager
  uint32_t getCurrentPart() const override;
  bool canLoadProgramChangeDirectly(uint32_t part) const override {
    return !hooks_.can_load_directly || hooks_.can_load_directly(part);
  }
  bool activatePatch(const pluginLib::patchDB::PatchPtr& patch, uint32_t part) override;
  // n2x Editor::onPatchActivated: a performance becomes the selected patch of every part
  void onPatchActivated(const pluginLib::patchDB::PatchPtr& patch, uint32_t part);

  // The entries jucePluginEditorLib's PatchManager::createSaveMenuEntries offers for what part _part holds
  // (_userData 0: its single, "Program"; 1: the multi, "Performance"): overwrite the part's patch when it
  // is in a user bank, add it to each user bank, or, with none, create one and add it. Returns how many.
  struct SaveMenuEntry {
    std::string label;
    std::function<void()> action;  // empty: a separator
  };
  uint32_t createSaveMenuEntries(std::vector<SaveMenuEntry>& menu, uint32_t part, const std::string& name, uint64_t userData);
  bool requestPatchForPart(pluginLib::patchDB::Data& data, uint32_t part, uint64_t userData) override;
  bool loadRomData(pluginLib::patchDB::DataList&, uint32_t, uint32_t) override { return false; }	// n2x has no ROM banks
  pluginLib::patchDB::PatchPtr initializePatch(pluginLib::patchDB::Data&& sysex, const std::string& defaultName) override;
  pluginLib::patchDB::Data applyModifications(const pluginLib::patchDB::PatchPtr& patch, const pluginLib::FileType& fileType, pluginLib::ExportType exportType) const override;
  // n2xPatchManager's program change loading
  pluginLib::patchDB::Data prepareProgramChangeData(const pluginLib::patchDB::PatchPtr& patch) const override;
  bool createProgramChangeEvents(std::vector<synthLib::SMidiEvent>& events, const pluginLib::patchDB::PatchPtr& patch,
                                 const pluginLib::patchDB::Data& data, uint32_t part) const override;
  void onProgramChangeLoaded(const pluginLib::patchDB::PatchPtr& patch, uint32_t part) override;

  // Copy current Patch to Clipboard: the clipboard text for the patch the
  // current part holds, empty when the device has none.
  std::string current_patch_clipboard_text();
  // The patches a clipboard text holds, as a JSON payload with a dump in it or
  // as raw MIDI text. Empty for any other text.
  std::vector<pluginLib::patchDB::PatchPtr> patches_from_text(const std::string& text);
  // Find similar Patches: lists the patches whose value of `name` is within the
  // given offsets of `value` in the browser. False when the search could not start.
  bool find_similar(const std::string& name, int value, int offset_min, int offset_max);
  // Replace current Patch from Clipboard: a text with exactly one patch
  // activates into the current part.
  bool activate_patch_from_text(const std::string& text);

  // whether processPending() runs on the main thread without an editor here
  bool driven() const { return driver_ && driver_->active(); }

  // the RmlUi page for an editor; one at a time, the previous one detaches
  std::unique_ptr<NodalRmlPatchManagerPage> create_page(Rml::Element* root);

  const Hooks& hooks() const { return hooks_; }

 private:
  Hooks hooks_;
  std::unique_ptr<NodalMainThreadDriver> driver_;
};

}  // namespace pulp_importer_native_nodal
