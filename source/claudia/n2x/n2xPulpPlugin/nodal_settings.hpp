#pragma once

// The Settings window: the original's tus_settings template (category buttons,
// close button, "Enable Advanced Options") over the skin document, with one
// page per category (nodal_settings_page.hpp). Opened from the general menu's
// "Settings...", closed by its X button or Esc, rebuilt on every open, as in
// the original (jucePluginEditorLib Settings / SettingsCategories). The C++
// here is the port's own; the templates and style sheets are the original's,
// unchanged.
//
// Pages, in the original's order: Skin, GUI, MIDI, MIDI Learn (when the
// processor has MIDI learn), DSP & Audio. DSP Bridge is not built (an open gap:
// remote DSP needs its own security review).
//
// Opt-in probe: with PULP_GUI_PROBE_PM=<dir> the window writes what it shows to
// <dir>/settings.json (open, categories, every control with its state and
// border box in document coordinates, the gaps) for the real-event AU probe.

#include "nodal_rml_settings_host.hpp"
#include "nodal_settings_page.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Rml {
class Element;
class ElementDocument;
}  // namespace Rml

namespace pulp_importer_native_nodal {

class NodalSettingsWindow final : public NodalRmlSettingsHost {
 public:
  struct Services {
    NodalSettingsEngine* engine = nullptr;  // null: no engine-backed control works yet
    NodalMidiLearnSettingsHost* midi_learn = nullptr;
    std::function<double()> scale_percent;
    std::function<void(double)> set_scale_percent;
    std::function<void()> reload_document;
  };

  NodalSettingsWindow(Rml::ElementDocument* document, Services services);
  ~NodalSettingsWindow() override;

  bool is_open() const override { return root_ != nullptr; }
  void request_open() override { pending_ = Pending::open; }
  void request_close() override { pending_ = Pending::close; }
  bool tick() override;

  // The page factories in category order. Exposed for tests.
  static std::vector<NodalSettingsPageFactory> page_factories();

 private:
  enum class Pending { none, open, close };
  struct Category {
    std::unique_ptr<NodalSettingsPage> page;
    Rml::Element* button = nullptr;
    Rml::Element* body = nullptr;
  };

  void open_now();
  void close_now();
  void select(std::size_t index);
  void enable_advanced_options(bool enable);
  void write_probe();

  Rml::ElementDocument* document_;
  Services services_;
  NodalSettingsEngineNone no_engine_;
  NodalSettingsContext context_;
  Rml::Element* root_ = nullptr;
  std::vector<Category> categories_;
  std::vector<std::function<void()>> posted_;
  Pending pending_ = Pending::none;
  std::string probe_dir_;
  std::string last_probe_;
  double next_probe_ = 0;
  // frames keep being requested until this time (see settle_frames())
  double settle_until_ = 0;
  void settle_frames();
};

}  // namespace pulp_importer_native_nodal
