#include "nodal_settings.hpp"

#include "nodal_dialogs.hpp"
#include "nodal_midi_learn_presets.hpp"
#include "nodal_rml_page_combo.hpp"
#include "nodal_routing_matrix.hpp"
#include "nodal_shared_config.hpp"

#include "rml_listener.h"

#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/StringUtilities.h>
#include <RmlUi/Core/SystemInterface.h>

#include <array>
#include <algorithm>
#include <optional>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace pulp_importer_native_nodal {

namespace {

using pulpPatchManagerUi::rml::LambdaListener;

// ---- element helpers --------------------------------------------------------

Rml::Element* find_by_id(Rml::Element* root, const std::string& id) {
  if (!root) return nullptr;
  for (int i = 0; i < root->GetNumChildren(); ++i) {
    auto* child = root->GetChild(i);
    if (child->GetId() == id) return child;
    if (auto* found = find_by_id(child, id)) return found;
  }
  return nullptr;
}

void find_all_by_id(Rml::Element* root, const std::string& id, std::vector<Rml::Element*>& out) {
  if (!root) return;
  for (int i = 0; i < root->GetNumChildren(); ++i) {
    auto* child = root->GetChild(i);
    if (child->GetId() == id) out.push_back(child);
    find_all_by_id(child, id, out);
  }
}

void set_visible(Rml::Element* e, bool visible) {
  if (!e) return;
  if (visible) e->RemoveProperty("display");
  else e->SetProperty("display", "none");
}

void set_checked(Rml::Element* button, bool checked) {
  if (button) button->SetPseudoClass("checked", checked);
}

void set_text(Rml::Element* e, const std::string& text) {
  if (e) e->SetInnerRML(Rml::StringUtilities::EncodeRml(text));
}

// A click on `e`, stopped there (SettingsPlugin::addClickHandler).
void on_click(Rml::Element* e, std::function<void()> fn) {
  if (!e) return;
  LambdaListener::add(e, Rml::EventId::Click, [fn = std::move(fn)](Rml::Event& event) {
    event.StopPropagation();
    fn();
  });
}

// A control the original has and the port does not run yet: shown, greyed the
// way the original greys its own unavailable options (.settings-advanced:disabled),
// not clickable, and named as an open gap with its reason.
void mark_gap(Rml::Element* e, const std::string& reason) {
  if (!e) return;
  e->SetPseudoClass("disabled", true);
  e->SetProperty("opacity", "0.5");
  e->SetProperty("pointer-events", "none");
  e->SetAttribute("data-pulp-gap", reason);
  if (auto* button = find_by_id(e, "button")) button->SetPseudoClass("disabled", true);
}

// Instances template `name` into a new div under `parent`, as the original's
// helper::createTemplate does: RmlUi's own template instancing, with the
// template file's body as a fallback when the document did not load it.
Rml::Element* instance_template(Rml::Element* parent, const std::string& name) {
  auto* document = parent->GetOwnerDocument();
  auto* holder = parent->AppendChild(document->CreateElement("div"));
  holder->SetInnerRML("<template src=\"" + name + "\"/>");
  if (holder->GetNumChildren() > 0 && holder->GetChild(0)->GetTagName() != "template") return holder;
  auto* files = Rml::GetFileInterface();
  const auto handle = files ? files->Open(name + ".rml") : Rml::FileHandle{};
  if (!handle) {
    parent->RemoveChild(holder);
    return nullptr;
  }
  std::string text(files->Length(handle), '\0');
  files->Read(text.data(), text.size(), handle);
  files->Close(handle);
  const auto body = text.find("<body>");
  const auto end = text.rfind("</body>");
  if (body == std::string::npos || end == std::string::npos || end < body) {
    parent->RemoveChild(holder);
    return nullptr;
  }
  holder->SetInnerRML(text.substr(body + 6, end - body - 6));
  return holder;
}

// SettingsPlugin::createToggleButton: the checkbox inside `id` shows config key
// `key`; a click flips it, saves it and tells `changed`.
void toggle(Rml::Element* root, const char* id, const char* key, std::function<void(bool)> changed,
            const std::string& gap = {}) {
  auto* container = find_by_id(root, id);
  if (!container) return;
  auto* button = find_by_id(container, "button");
  set_checked(button, nodal_config_get_bool(key, false));
  if (!gap.empty()) {
    mark_gap(container, gap);
    return;
  }
  on_click(container, [button, key = std::string(key), changed = std::move(changed)] {
    const bool enabled = !nodal_config_get_bool(key, false);
    if (!nodal_config_set_bool(key, enabled)) return;  // the shared file refused the write: nothing changes
    set_checked(button, enabled);
    if (changed) changed(enabled);
  });
}

// ---- pages --------------------------------------------------------------------

class SkinPage final : public NodalSettingsPage {
 public:
  explicit SkinPage(NodalSettingsContext& c) : context_(c) {}
  std::string category_name() const override { return "Skin"; }
  std::string template_name() const override { return "tus_settings_skin"; }
  void create_ui(Rml::Element* root) override {
    toggle(root, "btReloadViaF5", "reloadSkinViaF5", {}, "reload via F5: the port has one embedded skin and no skin reload key");
    toggle(root, "btEnableRmlUiDebugger", "enableRmlUiDebugger", {}, "the port's RmlUi has no debugger plug-in");
    toggle(root, "btEnableMcpServer", "enableMcpServer", {}, "the port has no MCP server");
    mark_gap(find_by_id(root, "btOpenFolder"), "skin folder: the port loads only its embedded skin");
    // One skin: the embedded one, current (no Activate), exportable in the original.
    auto* entry = find_by_id(root, "entry");
    if (!entry) return;
    set_text(find_by_id(entry, "lbName"), "n2xTrancy");
    set_text(find_by_id(entry, "lbType"), "Embedded");
    set_visible(find_by_id(entry, "btActivate"), false);
    mark_gap(find_by_id(entry, "btExport"), "skin export: not built");
    entry->SetPseudoClass("current", true);
  }

 private:
  NodalSettingsContext& context_;
};

class GuiPage final : public NodalSettingsPage {
 public:
  explicit GuiPage(NodalSettingsContext& c) : context_(c) {}
  std::string category_name() const override { return "GUI"; }
  std::string template_name() const override { return "tus_settings_gui"; }
  void create_ui(Rml::Element* root) override {
    // The original reloads its skin so the renderer choice takes effect; the
    // port reloads its document too, though it always draws on CoreGraphics.
    toggle(root, "btForceSoftwareRendering", "forceSoftwareRenderer", [this](bool) {
      if (context_.post && context_.reload_document) context_.post(context_.reload_document);
    });
    for (const int scale : {50, 65, 75, 85, 100, 125, 150, 175, 200, 250, 300, 400}) {
      auto* container = find_by_id(root, "btScale" + std::to_string(scale));
      auto* button = container ? find_by_id(container, "button") : nullptr;
      if (!button) continue;
      buttons_.emplace_back(scale, button);
      on_click(container, [this, scale] {
        if (context_.set_scale_percent) context_.set_scale_percent(scale);
        update();
      });
    }
    update();
  }

 private:
  void update() {
    const int current = context_.scale_percent ? static_cast<int>(std::lround(context_.scale_percent())) : 100;
    for (const auto& [scale, button] : buttons_) set_checked(button, scale == current);
  }
  NodalSettingsContext& context_;
  std::vector<std::pair<int, Rml::Element*>> buttons_;
};

// The original's in-place name editor over a combo: a text field covering it,
// its prompt selected. Return with a changed name calls `done`; Esc or a click
// away cancels (Esc then does not close the window).
class NameEditor {
 public:
  explicit NameEditor(NodalSettingsContext& context) : context_(context) {}
  bool is_open() const { return field_ != nullptr; }

  void open(Rml::Element* combo, std::string prompt, std::function<void(const std::string&)> done) {
    if (!combo || field_) return;
    auto* document = combo->GetOwnerDocument();
    if (!document) return;
    combo_ = combo;
    prompt_ = std::move(prompt);
    done_ = std::move(done);
    combo->SetProperty("position", "relative");
    auto input = document->CreateElement("input");
    input->SetAttribute("type", "text");
    input->SetAttribute("id", "presetNameEditor");
    input->SetProperty("display", "inline");
    input->SetProperty("position", "absolute");
    input->SetProperty("left", "0px");
    input->SetProperty("top", "0px");
    input->SetProperty("width", "100%");
    input->SetProperty("height", "100%");
    field_ = combo->AppendChild(std::move(input));
    field_->SetAttribute("value", prompt_);
    for (const auto id : {Rml::EventId::Click, Rml::EventId::Mousedown})
      LambdaListener::add(field_, id, [](Rml::Event& event) { event.StopPropagation(); });
    LambdaListener::add(field_, Rml::EventId::Change, [this](Rml::Event& event) {
      if (event.GetParameter<bool>("linebreak", false)) finish(true);
    });
    LambdaListener::add(field_, Rml::EventId::Keydown, [this](Rml::Event& event) {
      const auto key = static_cast<Rml::Input::KeyIdentifier>(event.GetParameter<int>("key_identifier", 0));
      if (key == Rml::Input::KI_ESCAPE) {
        event.StopPropagation();
        finish(false);
      } else if (key == Rml::Input::KI_RETURN || key == Rml::Input::KI_NUMPADENTER) {
        event.StopPropagation();
        finish(true);
      }
    });
    LambdaListener::add(field_, Rml::EventId::Blur, [this](Rml::Event&) { finish(false); });
    field_->Focus(true);
    if (auto* text = dynamic_cast<Rml::ElementFormControlInput*>(field_))
      text->SetSelectionRange(0, static_cast<int>(prompt_.size()));
  }

 private:
  void finish(bool commit) {
    if (!field_) return;
    auto* field = field_;
    field_ = nullptr;
    const auto name = field->GetAttribute<Rml::String>("value", "");
    // the field goes once its event is over
    context_.post([combo = combo_->GetObserverPtr(), input = field->GetObserverPtr()] {
      if (combo && input) combo->RemoveChild(input.get());
    });
    if (commit && !name.empty() && name != prompt_ && done_) done_(name);
  }

  NodalSettingsContext& context_;
  Rml::Element* combo_ = nullptr;
  Rml::Element* field_ = nullptr;
  std::string prompt_;
  std::function<void(const std::string&)> done_;
};

// Writes `text` to `path` through a temporary file and a rename. A file that
// is replaced is copied aside first, once per process (as the settings file is).
bool write_config_text(const std::filesystem::path& path, const std::string& text) {
  static std::vector<std::filesystem::path> backed_up;
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (std::filesystem::exists(path, ec) &&
      std::find(backed_up.begin(), backed_up.end(), path) == backed_up.end()) {
    const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch()).count();
    std::filesystem::copy_file(path, path.string() + ".pulp-backup-" + std::to_string(stamp),
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) return false;
    backed_up.push_back(path);
  }
  const auto temporary = path.string() + ".pulp-tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out.flush()) return false;
  }
  std::filesystem::rename(temporary, path, ec);
  if (ec) std::filesystem::remove(temporary, ec);
  return !ec;
}

class MidiPage final : public NodalSettingsPage {
 public:
  explicit MidiPage(NodalSettingsContext& c) : context_(c), editor_(c) {}
  std::string category_name() const override { return "MIDI"; }
  std::string template_name() const override { return "tus_settings_midi"; }
  void create_ui(Rml::Element* root) override {
    auto& engine = *context_.engine;
    // The port combos: the skin's MIDI port combo behaviour (nodal_rml_midi_menu),
    // which recognises these ids.
    const auto action = [&](const char* id, NodalSettingsControl control, std::function<void()> fn,
                            const char* gap) {
      auto* button = find_by_id(root, id);
      if (!engine.supports(control)) mark_gap(button, gap);
      else on_click(button, std::move(fn));
    };
    action("btPanicAllNotesOff", NodalSettingsControl::PanicAllNotesOff,
           [&engine] { engine.panic_all_notes_off(); }, "panic: the engine offers none");
    action("btPanicNoteOffEveryNote", NodalSettingsControl::PanicNoteOffEveryNote,
           [&engine] { engine.panic_note_off_every_note(); }, "panic: the engine offers none");
    action("btPanicReboot", NodalSettingsControl::RebootDevice, [&engine] { engine.reboot_device(); },
           "reboot: the device cannot be restarted now");

    // The matrix: one table per event type, cloned from the first as the original does.
    static constexpr std::pair<NodalMidiEventType, const char*> kTypes[] = {
        {NodalMidiEventType::Note, "Note On/Off"},
        {NodalMidiEventType::SysEx, "System Exclusive"},
        {NodalMidiEventType::Controller, "Controller"},
        {NodalMidiEventType::PolyPressure, "Poly Pressure"},
        {NodalMidiEventType::Aftertouch, "Aftertouch"},
        {NodalMidiEventType::PitchBend, "Pitch Bend"},
        {NodalMidiEventType::ProgramChange, "Program Change"},
        {NodalMidiEventType::Other, "Other"}};
    auto* first = find_by_id(root, "matrix");
    if (!first) return;
    const bool routing = engine.supports(NodalSettingsControl::MidiRoutingMatrix);
    for (std::size_t t = 0; t < std::size(kTypes); ++t) {
      auto* matrix = t == 0 ? first : first->GetParentNode()->AppendChild(first->Clone());
      set_text(find_by_id(matrix, "matrixHeadline"), kTypes[t].second);
      std::vector<Rml::Element*> cells;
      find_all_by_id(matrix, "cell", cells);
      for (std::size_t i = 0; i < 4 && cells.size() >= 16; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
          auto* cell = cells[i * 4 + j];
          const auto source = static_cast<NodalMidiSource>(i), dest = static_cast<NodalMidiSource>(j);
          const auto type = kTypes[t].first;
          cells_.push_back({cell, source, dest, type});
          // a source never routes to itself: the diagonal is greyed, as in the original
          cell->SetPseudoClass("disabled", i == j);
          cell->SetProperty("pointer-events", i != j && routing ? "auto" : "none");
          if (routing && i != j)
            on_click(cell, [&engine, cell, source, dest, type] {
              const bool enable = !engine.routing_enabled(source, dest, type);
              engine.set_routing_enabled(source, dest, type, enable);
              set_checked(cell, enable);
            });
        }
      }
      if (!routing) mark_gap(matrix, "MIDI routing matrix: the engine does not route by matrix");
    }
    refresh_cells();

    // Matrix presets: "Default" (the matrix a new instance has) and the .mmcfg
    // files in the config folder, the original's own.
    preset_list_ = find_by_id(root, "presetList");
    if (!routing) {
      for (const char* id : {"presetList", "btPresetSave", "btPresetSaveAs", "btPresetDelete"})
        mark_gap(find_by_id(root, id), "routing matrix presets: with the routing matrix");
      return;
    }
    if (preset_list_)
      LambdaListener::add(preset_list_, Rml::EventId::Change, [this](Rml::Event& event) {
        event.StopPropagation();
        select_preset(event.GetParameter<int>("value", -1));
      });
    on_click(find_by_id(root, "btPresetSave"), [this] {
      const auto index = nodal_rml_page_combo_selected(preset_list_);
      if (index >= 0 && static_cast<std::size_t>(index) < presets_.size())
        save_preset(presets_[static_cast<std::size_t>(index)].first, false);
    });
    on_click(find_by_id(root, "btPresetSaveAs"), [this] {
      editor_.open(preset_list_, "Enter name...", [this](const std::string& name) {
        if (name == kDefault) {
          warn("Cannot use reserved preset name '" + std::string(kDefault) + "'.");
          return;
        }
        save_preset(name, true);
      });
    });
    on_click(find_by_id(root, "btPresetDelete"), [this] { delete_preset(); });
    fill_presets();
  }

 private:
  static constexpr const char* kDefault = "Default";
  struct Cell {
    Rml::Element* element;
    NodalMidiSource source, dest;
    NodalMidiEventType type;
  };

  static std::filesystem::path preset_file(const std::string& name) {
    return nodal_config_folder() / (name + ".mmcfg");
  }
  static std::optional<synthLib::MidiRoutingMatrix> parse(const std::string& text) {
    NodalRoutingMatrix matrix;
    if (!matrix.from_text(text)) return std::nullopt;
    return matrix.snapshot();
  }

  void refresh_cells() {
    for (const auto& c : cells_) set_checked(c.element, context_.engine->routing_enabled(c.source, c.dest, c.type));
  }

  // "Default" first, then the readable .mmcfg files; the one equal to the matrix in force is shown.
  void fill_presets() {
    presets_.clear();
    presets_.emplace_back(kDefault, NodalRoutingMatrix{}.to_text());
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(nodal_config_folder(), ec))
      if (entry.is_regular_file(ec) && entry.path().extension() == ".mmcfg") files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
      std::ifstream in(file, std::ios::binary);
      std::stringstream text;
      text << in.rdbuf();
      if (parse(text.str())) presets_.emplace_back(file.stem().string(), text.str());
    }
    std::vector<std::string> names;
    for (const auto& p : presets_) names.push_back(p.first);
    const auto current = parse(context_.engine->routing_matrix_text());
    int selected = -1;
    for (std::size_t i = 0; i < presets_.size() && current; ++i)
      if (const auto m = parse(presets_[i].second); m && *m == *current) {
        selected = static_cast<int>(i);
        break;
      }
    nodal_rml_page_combo_set(preset_list_, names, selected);
  }

  void select_preset(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= presets_.size()) return;
    (void)context_.engine->set_routing_matrix_text(presets_[static_cast<std::size_t>(index)].second);
    refresh_cells();
  }

  void save_preset(const std::string& name, bool confirm_overwrite) {
    const auto file = preset_file(name);
    const auto save = [this, file] {
      if (!write_config_text(file, context_.engine->routing_matrix_text()))
        warn("Failed to write preset to file " + file.string());
      fill_presets();
    };
    std::error_code ec;
    if (!confirm_overwrite || !std::filesystem::exists(file, ec)) {
      save();
      return;
    }
    dialogs::show_message(dialogs::Type::YesNo, "NodalRed2x", "Preset already exists. Overwrite?",
                          [save](bool yes) { if (yes) save(); });
  }

  void delete_preset() {
    const auto index = nodal_rml_page_combo_selected(preset_list_);
    if (index < 0 || static_cast<std::size_t>(index) >= presets_.size()) return;
    const auto name = presets_[static_cast<std::size_t>(index)].first;
    if (name == kDefault) return;
    dialogs::show_message(dialogs::Type::YesNo, "NodalRed2x", "Delete preset '" + name + "'?", [this, name](bool yes) {
      if (!yes) return;
      std::error_code ec;
      if (!std::filesystem::remove(preset_file(name), ec)) warn("Failed to delete preset file " + preset_file(name).string());
      else fill_presets();
    });
  }

  void warn(const std::string& message) {
    dialogs::show_message(dialogs::Type::Ok, "NodalRed2x", message, [](bool) {});
  }

  NodalSettingsContext& context_;
  NameEditor editor_;
  Rml::Element* preset_list_ = nullptr;
  std::vector<Cell> cells_;
  std::vector<std::pair<std::string, std::string>> presets_;
};

// MIDI Learn (the original's SettingsMidiLearn): the mappings in force, a
// preset combo ("Current" and the saved presets) to preview, apply, create or
// delete presets, per-mapping channel, part, mode, invert and remove, and which
// MIDI learns and gets feedback. A previewed preset that was not applied is
// undone when the window closes.
class MidiLearnPage final : public NodalSettingsPage {
 public:
  explicit MidiLearnPage(NodalSettingsContext& c)
      : context_(c), host_(*c.midi_learn), original_(host_.runtime().preset()), editor_(c) {}
  ~MidiLearnPage() override {
    auto& runtime = host_.runtime();
    if (!(original_.name.empty() && original_.mappings.empty()) &&
        !(runtime.preset().mappings == original_.mappings && runtime.preset().name == original_.name))
      runtime.set_preset(original_);
  }
  std::string category_name() const override { return "MIDI Learn"; }
  std::string template_name() const override { return "tus_settings_midilearn"; }

  void create_ui(Rml::Element* root) override {
    root_ = root;
    preset_list_ = find_by_id(root, "presetList");
    if (preset_list_)
      LambdaListener::add(preset_list_, Rml::EventId::Change, [this](Rml::Event& event) {
        event.StopPropagation();
        on_preset_selected(event.GetParameter<int>("value", -1));
      });
    on_click(find_by_id(root, "btPresetCreate"), [this] { begin_create(); });
    on_click(find_by_id(root, "btPresetDelete"), [this] { delete_selected(); });
    apply_button_ = find_by_id(root, "btPresetApply");
    on_click(apply_button_, [this] { apply_selected(); });
    on_click(find_by_id(root, "btBrowsePresets"), [] {
      std::error_code ec;
      std::filesystem::create_directories(nodal_learn_folder(), ec);
      dialogs::reveal(nodal_learn_folder().string());
    });
    if (auto* row = find_by_id(root, "mappingRow")) {
      table_ = row->GetParentNode();
      row_template_ = table_->RemoveChild(row);
    }
    input_host_ = find_by_id(root, "cbInputHost");
    input_physical_ = find_by_id(root, "cbInputPhysical");
    on_click(input_host_, [this] { toggle_input(kNodalLearnSourceHost); });
    on_click(input_physical_, [this] { toggle_input(kNodalLearnSourcePhysical); });
    feedback_host_ = find_by_id(root, "cbFeedbackHost");
    feedback_physical_ = find_by_id(root, "cbFeedbackPhysical");
    on_click(feedback_host_, [this] { toggle_feedback(kNodalLearnSourceHost, kNodalLearnFeedbackHost); });
    on_click(feedback_physical_, [this] { toggle_feedback(kNodalLearnSourcePhysical, kNodalLearnFeedbackPhysical); });
    fill_preset_list();
  }

  void on_selected() override { refresh(); }

 private:
  static constexpr const char* kCurrent = "Current";

  bool current_selected() const { return nodal_rml_page_combo_selected(preset_list_) <= 0; }

  // "Current" first, then the saved presets; the one whose mappings are in force is shown.
  void fill_preset_list() {
    names_ = {kCurrent};
    for (auto& name : nodal_learn_preset_names()) names_.push_back(std::move(name));
    const auto current = host_.runtime().preset();
    int selected = 0;
    for (std::size_t i = 1; i < names_.size(); ++i) {
      NodalLearnPreset saved;
      if (nodal_learn_load_preset(nodal_learn_preset_file(names_[i]), saved) &&
          nodal_learn_same_mappings(current, saved)) {
        selected = static_cast<int>(i);
        break;
      }
    }
    nodal_rml_page_combo_set(preset_list_, names_, selected);
    refresh();
  }

  void on_preset_selected(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= names_.size()) return;
    auto& runtime = host_.runtime();
    if (index == 0) {
      if (!(original_.name.empty() && original_.mappings.empty())) runtime.set_preset(original_);
      refresh();
      return;
    }
    NodalLearnPreset preset;
    if (!nodal_learn_load_preset(nodal_learn_preset_file(names_[static_cast<std::size_t>(index)]), preset)) {
      warn("Failed to load preset '" + names_[static_cast<std::size_t>(index)] + "'.");
      return;
    }
    if (preset.name.empty()) preset.name = names_[static_cast<std::size_t>(index)];
    runtime.set_preset(std::move(preset));  // a preview until applied
    refresh();
  }

  void apply_selected() {
    if (current_selected()) return;
    const auto index = static_cast<std::size_t>(nodal_rml_page_combo_selected(preset_list_));
    if (index >= names_.size()) return;
    dialogs::show_message(dialogs::Type::YesNo, "NodalRed2x",
                          "Apply preset '" + names_[index] + "'?\n\nThis will overwrite the current mappings.",
                          [this](bool yes) {
                            if (!yes) return;
                            // the previewed preset is now the one in force
                            original_ = host_.runtime().preset();
                            refresh();
                          });
  }

  void delete_selected() {
    if (current_selected()) return;
    const auto index = static_cast<std::size_t>(nodal_rml_page_combo_selected(preset_list_));
    if (index >= names_.size()) return;
    const auto name = names_[index];
    dialogs::show_message(dialogs::Type::YesNo, "NodalRed2x", "Delete preset '" + name + "'?", [this, name](bool yes) {
      if (!yes) return;
      if (nodal_learn_delete_preset(name)) fill_preset_list();
      else warn("Failed to delete preset '" + name + "'.");
    });
  }

  // Create: the name editor over the preset combo; Return creates a preset of
  // the mappings in force under the typed name.
  void begin_create() {
    editor_.open(preset_list_, "Enter preset name...", [this](const std::string& name) { create(name); });
  }

  void create(const std::string& name) {
    if (std::find(names_.begin(), names_.end(), name) != names_.end()) {
      warn("Preset '" + name + "' already exists.");
      return;
    }
    auto preset = host_.runtime().preset();
    preset.name = name;
    if (!nodal_learn_preset_name_valid(name) ||
        !nodal_learn_save_preset(nodal_learn_preset_file(name), preset)) {
      warn("Failed to create preset '" + name + "'.");
      return;
    }
    fill_preset_list();
    for (std::size_t i = 0; i < names_.size(); ++i)
      if (names_[i] == name) nodal_rml_page_combo_set(preset_list_, names_, static_cast<int>(i));
    refresh();
  }

  // An edit of the mappings in force: published, written back to the preset's
  // own file (the default's for the mappings the session keeps), and the new
  // baseline while "Current" is shown.
  void commit(NodalLearnPreset preset, const char* failure) {
    auto& runtime = host_.runtime();
    runtime.set_preset(preset);
    bool saved = true;
    if (preset.name.empty() || preset.name == kNodalLearnDefaultPresetName) host_.save_default();
    else saved = nodal_learn_save_preset(nodal_learn_preset_file(preset.name), preset);
    if (current_selected()) original_ = preset;
    if (!saved) warn(failure);
  }

  void edit_mapping(std::size_t index, const std::function<void(NodalLearnMapping&)>& change,
                    const char* failure) {
    auto preset = host_.runtime().preset();
    if (index >= preset.mappings.size()) return;
    change(preset.mappings[index]);
    commit(std::move(preset), failure);
  }

  void toggle_input(uint8_t bit) {
    auto& runtime = host_.runtime();
    runtime.set_input_sources(static_cast<uint8_t>(runtime.input_sources() ^ bit));
    refresh_checkboxes();
  }

  // The preset's default (as the original stores it: one bit per MIDI source)
  // and every mapping's feedback target follow the box.
  void toggle_feedback(uint8_t source_bit, uint8_t target_bit) {
    auto preset = host_.runtime().preset();
    const bool on = !(preset.default_feedback_targets & source_bit);
    preset.default_feedback_targets = on ? (preset.default_feedback_targets | source_bit)
                                         : (preset.default_feedback_targets & ~source_bit);
    for (auto& mapping : preset.mappings)
      mapping.feedback_targets = on ? (mapping.feedback_targets | target_bit) : (mapping.feedback_targets & ~target_bit);
    commit(std::move(preset), "Failed to save feedback change.");
    refresh_checkboxes();
  }

  void refresh() {
    if (apply_button_) apply_button_->SetProperty("display", current_selected() ? "none" : "inline-block");
    refresh_rows();
    refresh_checkboxes();
  }

  void refresh_checkboxes() {
    const auto snapshot = host_.runtime().snapshot();
    set_checked(input_host_, snapshot->sources & kNodalLearnSourceHost);
    set_checked(input_physical_, snapshot->sources & kNodalLearnSourcePhysical);
    set_checked(feedback_host_, snapshot->preset.default_feedback_targets & kNodalLearnSourceHost);
    set_checked(feedback_physical_, snapshot->preset.default_feedback_targets & kNodalLearnSourcePhysical);
  }

  void refresh_rows() {
    if (!table_ || !row_template_) return;
    while (table_->GetNumChildren() > 1) table_->RemoveChild(table_->GetChild(1));
    const auto preset = host_.runtime().preset();
    for (std::size_t i = 0; i < preset.mappings.size(); ++i) {
      const auto& mapping = preset.mappings[i];
      auto* row = table_->AppendChild(row_template_->Clone());
      static constexpr std::pair<NodalLearnType, const char*> kTypes[] = {
          {NodalLearnType::ControlChange, "CC"}, {NodalLearnType::PolyPressure, "Poly Press"},
          {NodalLearnType::ChannelPressure, "Chan Press"}, {NodalLearnType::PitchBend, "Pitch Bend"},
          {NodalLearnType::Nrpn, "NRPN"}};
      for (const auto& [type, text] : kTypes)
        if (mapping.type == type) set_text(find_by_id(row, "type"), text);
      std::vector<std::string> channels{"All"};
      for (int ch = 1; ch <= 16; ++ch) channels.push_back(std::to_string(ch));
      bind_combo(find_by_id(row, "channelCombo"), channels,
                 mapping.channel == kNodalLearnAllChannels ? 0 : mapping.channel + 1, [this, i](int value) {
                   edit_mapping(i, [value](NodalLearnMapping& m) {
                     m.channel = value == 0 ? kNodalLearnAllChannels : static_cast<uint8_t>(value - 1);
                   }, "Failed to save channel change.");
                 });
      std::vector<std::string> parts{"Auto"};
      for (uint8_t p = 0; p < host_.part_count(); ++p) parts.push_back(std::to_string(p + 1));
      bind_combo(find_by_id(row, "partCombo"), parts, mapping.part == kNodalLearnAutoPart ? 0 : mapping.part + 1,
                 [this, i](int value) {
                   edit_mapping(i, [value](NodalLearnMapping& m) {
                     m.part = value == 0 ? kNodalLearnAutoPart : static_cast<uint8_t>(value - 1);
                   }, "Failed to save part change.");
                 });
      const std::vector<std::string> modes{std::string(nodal_learn_mode_name(NodalLearnMode::Absolute)),
                                           std::string(nodal_learn_mode_name(NodalLearnMode::RelativeSigned)),
                                           std::string(nodal_learn_mode_name(NodalLearnMode::RelativeOffset))};
      bind_combo(find_by_id(row, "modeCombo"), modes, static_cast<int>(mapping.mode), [this, i](int value) {
        edit_mapping(i, [value](NodalLearnMapping& m) { m.mode = static_cast<NodalLearnMode>(value); },
                     "Failed to save mode change.");
      });
      const bool no_controller = mapping.type == NodalLearnType::ChannelPressure || mapping.type == NodalLearnType::PitchBend;
      set_text(find_by_id(row, "controller"),
               no_controller ? std::string("-")
                             : std::to_string(mapping.type == NodalLearnType::Nrpn ? mapping.nrpn : mapping.controller));
      auto* invert = find_by_id(row, "cbInvert");
      set_checked(invert, mapping.invert);
      on_click(invert, [this, i] {
        edit_mapping(i, [](NodalLearnMapping& m) { m.invert = !m.invert; }, "Failed to save invert change.");
        post_refresh();
      });
      set_text(find_by_id(row, "parameter"), mapping.param);
      on_click(find_by_id(row, "btRemove"), [this, i] {
        auto preset = host_.runtime().preset();
        if (i >= preset.mappings.size()) return;
        preset.mappings.erase(preset.mappings.begin() + static_cast<std::ptrdiff_t>(i));
        commit(std::move(preset), "Failed to save preset changes.");
        post_refresh();
      });
    }
  }

  void bind_combo(Rml::Element* combo, const std::vector<std::string>& options, int selected,
                  std::function<void(int)> changed) {
    if (!combo) return;
    nodal_rml_page_combo_set(combo, options, selected);
    LambdaListener::add(combo, Rml::EventId::Change, [changed = std::move(changed)](Rml::Event& event) {
      event.StopPropagation();
      changed(event.GetParameter<int>("value", -1));
    });
  }

  // Rows are rebuilt after the click that changed them has finished.
  void post_refresh() {
    if (context_.post) context_.post([this] { refresh(); });
    else refresh();
  }

  void warn(const std::string& message) {
    dialogs::show_message(dialogs::Type::Ok, "NodalRed2x", message, [](bool) {});
  }

  NodalSettingsContext& context_;
  NodalMidiLearnSettingsHost& host_;
  NodalLearnPreset original_;
  NameEditor editor_;
  std::vector<std::string> names_;
  Rml::Element* root_ = nullptr;
  Rml::Element* preset_list_ = nullptr;
  Rml::Element* apply_button_ = nullptr;
  Rml::Element* table_ = nullptr;
  Rml::ElementPtr row_template_;
  Rml::Element* input_host_ = nullptr;
  Rml::Element* input_physical_ = nullptr;
  Rml::Element* feedback_host_ = nullptr;
  Rml::Element* feedback_physical_ = nullptr;
};

class DspAudioPage final : public NodalSettingsPage {
 public:
  explicit DspAudioPage(NodalSettingsContext& c) : context_(c) {}
  std::string category_name() const override { return "DSP & Audio"; }
  std::string template_name() const override { return "tus_settings_dspaudio"; }
  void create_ui(Rml::Element* root) override {
    auto& engine = *context_.engine;
    // Latency in extra blocks.
    const bool latency = engine.supports(NodalSettingsControl::LatencyBlocks);
    for (const uint32_t blocks : {0u, 1u, 2u, 4u, 8u}) {
      auto* container = find_by_id(root, "btLatency" + std::to_string(blocks));
      auto* button = container ? find_by_id(container, "button") : nullptr;
      if (!button) continue;
      latency_.emplace_back(blocks, button);
      if (!latency) {
        mark_gap(container, "latency blocks: the worker reports no added latency and has no setting yet");
        continue;
      }
      on_click(container, [this, &engine, blocks] {
        (void)engine.set_latency_blocks(blocks);
        update();
        dialogs::show_message(dialogs::Type::Ok, "Warning",
                              "Most hosts cannot handle if a plugin changes its latency while being in use.\n"
                              "It is advised to save, close & reopen the project to prevent synchronization issues.",
                              [](bool) {});
      });
    }
    // The DSP clock: n2x cannot change it, so the original hides the section.
    if (!engine.supports(NodalSettingsControl::DspClock))
      set_visible(find_by_id(root, "containerDspClock"), false);
    // Output gain, -24..+24 dB, double-click resets to 0 dB.
    auto* slider = find_by_id(root, "sliderGain");
    auto* label = find_by_id(root, "labelGain");
    if (slider && label) {
      const float db = std::round(20.0f * std::log10(std::max(engine.output_gain(), 1e-6f)));
      slider->SetAttribute("value", std::to_string(db));
      set_text(label, db_label(db));
      if (!engine.supports(NodalSettingsControl::OutputGain)) {
        mark_gap(slider->GetParentNode(), "output gain: no gain stage in the worker yet");
      } else {
        LambdaListener::add(slider, Rml::EventId::Change, [&engine, slider, label](Rml::Event& event) {
          event.StopPropagation();
          const float value = slider->GetAttribute<float>("value", 0.0f);
          engine.set_output_gain(std::pow(10.0f, value / 20.0f));
          set_text(label, db_label(value));
        });
        LambdaListener::add(slider, Rml::EventId::Dblclick, [&engine, slider, label](Rml::Event& event) {
          event.StopPropagation();
          slider->SetAttribute("value", std::string("0.000000"));
          engine.set_output_gain(1.0f);
          set_text(label, db_label(0.0f));
        });
      }
    }
    // Resampler.
    const bool resampler = engine.supports(NodalSettingsControl::ResamplerMode);
    static constexpr std::pair<NodalResamplerMode, const char*> kModes[] = {
        {NodalResamplerMode::Legacy, "btResamplerLegacy"},
        {NodalResamplerMode::MameHq, "btResamplerHq"},
        {NodalResamplerMode::MameLofi, "btResamplerLofi"}};
    for (const auto& [mode, id] : kModes) {
      auto* container = find_by_id(root, id);
      auto* button = container ? find_by_id(container, "button") : nullptr;
      if (!button) continue;
      modes_.emplace_back(mode, button);
      if (!resampler) {
        // the worker's own linear interpolation is none of the three
        mark_gap(container, "resampler modes: the worker uses its own linear resampler, none of these");
        continue;
      }
      on_click(container, [this, &engine, mode] {
        // a click is also the default new instances start with; the engine stores it
        engine.set_resampler_mode(mode);
        update();
      });
    }
    update();
  }

 private:
  static std::string db_label(float db) {
    const int value = static_cast<int>(std::lround(db));
    if (value > 0) return "+" + std::to_string(value) + " dB";
    if (value < 0) return std::to_string(value) + " dB";
    return "0 dB";
  }
  void update() {
    auto& engine = *context_.engine;
    const bool latency = engine.supports(NodalSettingsControl::LatencyBlocks);
    for (const auto& [blocks, button] : latency_) set_checked(button, latency && engine.latency_blocks() == blocks);
    const bool resampler = engine.supports(NodalSettingsControl::ResamplerMode);
    for (const auto& [mode, button] : modes_) set_checked(button, resampler && engine.resampler_mode() == mode);
  }
  NodalSettingsContext& context_;
  std::vector<std::pair<uint32_t, Rml::Element*>> latency_;
  std::vector<std::pair<NodalResamplerMode, Rml::Element*>> modes_;
};

// ---- probe ----------------------------------------------------------------------

std::string json(const std::string& v) {
  std::string r = "\"";
  for (const char c : v) {
    if (c == '"' || c == '\\') { r += '\\'; r += c; }
    else if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); r += b; }
    else r += c;
  }
  return r + "\"";
}

std::string text_of(Rml::Element* e) {
  std::string text;
  bool in_tag = false;
  for (const char c : e->GetInnerRML()) {
    if (c == '<') in_tag = true;
    else if (c == '>') in_tag = false;
    else if (!in_tag) text += c;
  }
  const auto start = text.find_first_not_of(" \t\n\r");
  if (start == std::string::npos) return {};
  const auto end = text.find_last_not_of(" \t\n\r");
  return text.substr(start, end - start + 1);
}

bool shown(Rml::Element* e) {
  for (auto* p = e; p; p = p->GetParentNode())
    if (p->GetComputedValues().display() == Rml::Style::Display::None) return false;
  return true;
}

std::string box_of(Rml::Element* e) {
  const auto p = e->GetAbsoluteOffset(Rml::BoxArea::Border);
  const auto s = e->GetBox().GetSize(Rml::BoxArea::Border);
  char b[96];
  std::snprintf(b, sizeof b, "[%.1f,%.1f,%.1f,%.1f]", p.x, p.y, s.x, s.y);
  return b;
}

std::string gap_of(Rml::Element* e) {
  for (auto* p = e; p; p = p->GetParentNode())
    if (const auto* gap = p->GetAttribute("data-pulp-gap")) return gap->Get<Rml::String>();
  return {};
}

// Every control of a page: the id'd checkboxes, buttons, combos and sliders, in
// document order, with what they show.
void controls_json(Rml::Element* root, std::string& out, bool& first) {
  for (int i = 0; i < root->GetNumChildren(); ++i) {
    auto* e = root->GetChild(i);
    const auto& id = e->GetId();
    const auto& tag = e->GetTagName();
    const bool control = !id.empty() && id != "button" &&
                         (e->IsClassSet("settings-checkboxwithlabel") || tag == "button" || tag == "combo" ||
                          tag == "input" || id == "entry");
    if (control) {
      auto* checkbox = e->IsClassSet("settings-checkboxwithlabel") ? find_by_id(e, "button") : (tag == "button" ? e : nullptr);
      out += first ? "" : ",";
      first = false;
      out += "{\"id\":" + json(id) + ",\"tag\":" + json(tag) + ",\"text\":" + json(text_of(e)) +
             ",\"checked\":" + (checkbox && checkbox->IsPseudoClassSet("checked") ? "true" : "false") +
             ",\"disabled\":" + (e->IsPseudoClassSet("disabled") || (checkbox && checkbox->IsPseudoClassSet("disabled")) ? "true" : "false") +
             ",\"shown\":" + (shown(e) ? "true" : "false") + ",\"gap\":" + json(gap_of(e)) +
             ",\"value\":" + json(e->GetAttribute<Rml::String>("value", "")) + ",\"box\":" + box_of(e) + "}";
    }
    controls_json(e, out, first);
  }
}

}  // namespace

// ---- the window -------------------------------------------------------------------

std::vector<NodalSettingsPageFactory> NodalSettingsWindow::page_factories() {
  return {
      [](NodalSettingsContext& c) { return std::make_unique<SkinPage>(c); },
      [](NodalSettingsContext& c) { return std::make_unique<GuiPage>(c); },
      [](NodalSettingsContext& c) { return std::make_unique<MidiPage>(c); },
      [](NodalSettingsContext& c) -> std::unique_ptr<NodalSettingsPage> {
        if (!c.midi_learn) return nullptr;
        return std::make_unique<MidiLearnPage>(c);
      },
      [](NodalSettingsContext& c) { return std::make_unique<DspAudioPage>(c); },
  };
}

NodalSettingsWindow::NodalSettingsWindow(Rml::ElementDocument* document, Services services)
    : document_(document), services_(std::move(services)) {
  context_.document = document_;
  context_.engine = services_.engine ? services_.engine : &no_engine_;
  context_.midi_learn = services_.midi_learn;
  context_.scale_percent = services_.scale_percent;
  context_.set_scale_percent = services_.set_scale_percent;
  context_.reload_document = services_.reload_document;
  context_.post = [this](std::function<void()> fn) { posted_.push_back(std::move(fn)); };
  if (const auto* dir = std::getenv("PULP_GUI_PROBE_PM"); dir && *dir) probe_dir_ = dir;
}

NodalSettingsWindow::~NodalSettingsWindow() {
  // the document may already be gone with its elements; only drop the pages
  categories_.clear();
}

// RmlUi (6.1) works out an element's transform while rendering it, and a page
// that turns visible draws its first frame before the document's fit transform
// has reached it, at twice its size; the next frame is right. The editor
// repaints only on a change, so after showing a page keep asking for frames for
// a moment rather than leaving that first frame on screen.
void NodalSettingsWindow::settle_frames() {
  settle_until_ = (Rml::GetSystemInterface() ? Rml::GetSystemInterface()->GetElapsedTime() : 0.0) + 0.1;
}

bool NodalSettingsWindow::tick() {
  bool changed = false;
  if (settle_until_ > 0) {
    const double now = Rml::GetSystemInterface() ? Rml::GetSystemInterface()->GetElapsedTime() : 0.0;
    if (now < settle_until_) changed = true;
    else settle_until_ = 0;
  }
  if (pending_ != Pending::none) {
    const auto pending = pending_;
    pending_ = Pending::none;
    if (pending == Pending::open && !root_) open_now();
    else if (pending == Pending::close && root_) close_now();
    changed = true;
  }
  if (!posted_.empty()) {
    auto posted = std::move(posted_);
    posted_.clear();
    for (auto& fn : posted) fn();
    changed = true;
  }
  if (!probe_dir_.empty()) {
    const double now = Rml::GetSystemInterface() ? Rml::GetSystemInterface()->GetElapsedTime() : 0.0;
    if (changed || now >= next_probe_) {
      next_probe_ = now + 0.1;
      write_probe();
    }
  }
  return changed;
}

void NodalSettingsWindow::open_now() {
  if (!document_) return;
  root_ = instance_template(document_, "settings");
  if (!root_ || !find_by_id(root_, "pageContainer")) {
    if (root_) document_->RemoveChild(root_);
    root_ = nullptr;
    std::fprintf(stderr, "Nodal settings: the settings template is not available\n");
    return;
  }
  auto* page_template = find_by_id(root_, "btPage");
  auto* page_parent = find_by_id(root_, "pageContainer");
  set_visible(page_template, false);
  for (auto& factory : page_factories()) {
    auto page = factory(context_);
    if (!page) continue;
    auto* body = instance_template(page_parent, page->template_name());
    if (!body) {
      std::fprintf(stderr, "Nodal settings: no template %s\n", page->template_name().c_str());
      continue;
    }
    auto clone = page_template->Clone();
    clone->SetId("");
    clone->SetInnerRML(Rml::StringUtilities::EncodeRml(page->category_name()));
    clone->RemoveProperty("display");
    auto* button = page_template->GetParentNode()->InsertBefore(std::move(clone), page_template);
    page->create_ui(body);
    const auto index = categories_.size();
    categories_.push_back({std::move(page), button, body});
    on_click(button, [this, index] { select(index); });
  }
  on_click(find_by_id(root_, "btSettingsClose"), [this] { request_close(); });

  // Enable Advanced Options: turning it on asks first.
  auto* advanced = find_by_id(root_, "btEnableAdvancedOptions");
  auto* advanced_button = advanced ? find_by_id(advanced, "button") : nullptr;
  const bool allow = nodal_config_get_bool("allow_advanced_options", false);
  enable_advanced_options(allow);
  set_checked(advanced_button, allow);
  on_click(advanced, [this, advanced_button] {
    if (nodal_config_get_bool("allow_advanced_options", false)) {
      enable_advanced_options(false);
      set_checked(advanced_button, false);
      (void)nodal_config_set_bool("allow_advanced_options", false);
      return;
    }
    dialogs::show_message(dialogs::Type::OkCancel, "Warning",
                          "Changing these settings may cause instability of the plugin.\n\nPlease confirm to continue.",
                          [this, advanced_button](bool ok) {
                            if (!ok || !root_) return;
                            enable_advanced_options(true);
                            set_checked(advanced_button, true);
                            (void)nodal_config_set_bool("allow_advanced_options", true);
                          });
  });
  // the original selects the first category once the window is built
  if (!categories_.empty()) select(0);
}

void NodalSettingsWindow::close_now() {
  // the elements go first (their listeners with them), then the pages
  if (root_ && root_->GetParentNode()) root_->GetParentNode()->RemoveChild(root_);
  root_ = nullptr;
  categories_.clear();
}

// As the original: every page is kept and all but the selected one hidden.
void NodalSettingsWindow::select(std::size_t index) {
  for (std::size_t i = 0; i < categories_.size(); ++i) {
    auto& c = categories_[i];
    c.button->SetPseudoClass("checked", i == index);
    set_visible(c.body, i == index);
  }
  categories_[index].page->on_selected();
  settle_frames();
}

void NodalSettingsWindow::enable_advanced_options(bool enable) {
  if (!root_) return;
  std::vector<Rml::Element*> stack{root_};
  while (!stack.empty()) {
    auto* e = stack.back();
    stack.pop_back();
    if (e->IsClassSet("settings-advanced")) e->SetPseudoClass("disabled", !enable);
    for (int i = 0; i < e->GetNumChildren(); ++i) stack.push_back(e->GetChild(i));
  }
}

void NodalSettingsWindow::write_probe() {
  std::string s = "{\"open\":" + std::string(root_ ? "true" : "false");
  if (root_) {
    s += ",\"root\":" + box_of(find_by_id(root_, "settings-root") ? find_by_id(root_, "settings-root") : root_);
    s += ",\"close\":" + box_of(find_by_id(root_, "btSettingsClose"));
    auto* advanced = find_by_id(root_, "btEnableAdvancedOptions");
    auto* advanced_button = advanced ? find_by_id(advanced, "button") : nullptr;
    s += ",\"advanced\":{\"checked\":" + std::string(advanced_button && advanced_button->IsPseudoClassSet("checked") ? "true" : "false") +
         ",\"box\":" + (advanced ? box_of(advanced) : std::string("[]")) + "}";
    s += ",\"categories\":[";
    for (std::size_t i = 0; i < categories_.size(); ++i) {
      const auto& c = categories_[i];
      bool first = true;
      std::string controls;
      if (c.button->IsPseudoClassSet("checked")) controls_json(c.body, controls, first);  // the shown page
      s += (i ? "," : "") + std::string("{\"name\":") + json(c.page->category_name()) + ",\"template\":" +
           json(c.page->template_name()) + ",\"selected\":" + (c.button->IsPseudoClassSet("checked") ? "true" : "false") +
           ",\"button\":" + box_of(c.button) + ",\"controls\":[" + controls + "]}";
    }
    s += "]";
    // MIDI Learn's mapping rows as they read, and the name editor when open
    for (const auto& c : categories_) {
      if (!c.button->IsPseudoClassSet("checked")) continue;
      std::vector<Rml::Element*> rows;
      find_all_by_id(c.body, "mappingRow", rows);
      if (c.page->template_name() == "tus_settings_midilearn") {
        s += ",\"learn_rows\":[";
        for (std::size_t r = 0; r < rows.size(); ++r) {
          const auto text = [&](const char* id) {
            auto* e = find_by_id(rows[r], id);
            if (!e) return std::string();
            if (e->GetTagName() == "combo") {
              for (int i = 0; i < e->GetNumChildren(); ++i)
                if (e->GetChild(i)->GetTagName() == "combotext") return e->GetChild(i)->GetInnerRML();
            }
            return e->GetInnerRML();
          };
          auto* invert = find_by_id(rows[r], "cbInvert");
          s += std::string(r ? "," : "") + "{\"type\":" + json(text("type")) + ",\"channel\":" + json(text("channelCombo")) +
               ",\"part\":" + json(text("partCombo")) + ",\"controller\":" + json(text("controller")) +
               ",\"mode\":" + json(text("modeCombo")) + ",\"invert\":" +
               (invert && invert->IsPseudoClassSet("checked") ? "true" : "false") + ",\"parameter\":" +
               json(text("parameter")) + "}";
        }
        s += "]";
        auto* editor = find_by_id(c.body, "presetNameEditor");
        s += ",\"name_editor\":" + std::string(editor ? "true" : "false");
      }
    }
    // an open combo popup's choices
    if (document_) {
      Rml::ElementList items;
      document_->GetElementsByClassName(items, "menuitem");
      std::string popup;
      for (auto* item : items) {
        if (!item->HasAttribute("data-pulp-combo-value") || !shown(item)) continue;
        popup += std::string(popup.empty() ? "" : ",") + "{\"text\":" + json(item->GetInnerRML()) + ",\"value\":" +
                 std::to_string(item->GetAttribute<int>("data-pulp-combo-value", -1)) + ",\"box\":" + box_of(item) + "}";
      }
      s += ",\"popup\":[" + popup + "]";
    }
    // the gain slider's dB label (a label, so not among the controls)
    for (const auto& c : categories_)
      if (auto* label = c.button->IsPseudoClassSet("checked") ? find_by_id(c.body, "labelGain") : nullptr)
        s += ",\"gain_label\":" + json(label->GetInnerRML());
  }
  s += ",\"config_error\":" + json(nodal_shared_config_log().last_error) + "}";
  if (s == last_probe_) return;
  last_probe_ = s;
  const auto path = std::filesystem::path(probe_dir_) / "settings.json";
  const auto temporary = path.string() + ".tmp";
  { std::ofstream(temporary, std::ios::trunc) << s; }
  std::error_code error;
  std::filesystem::rename(temporary, path, error);
}

}  // namespace pulp_importer_native_nodal
