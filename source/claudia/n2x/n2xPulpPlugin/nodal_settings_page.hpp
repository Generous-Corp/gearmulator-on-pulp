#pragma once

// One page of the Settings window (category button + page body), the port's
// counterpart of the original's settings plug-in pages. The shell
// (nodal_settings.hpp) instances each page's RML template, unchanged from the
// original's jucePluginData, into its page container and hands the page the
// template's root to wire up.
//
// Lifetime: the window is rebuilt on every open, as in the original, so a page
// object lives from the open to the close of one window. It must not keep
// element pointers beyond that.

#include "nodal_settings_engine.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace Rml {
class Element;
class ElementDocument;
}  // namespace Rml

namespace pulp_importer_native_nodal {

class NodalMidiLearnRuntime;

// What the MIDI Learn page needs from the processor's learn support.
class NodalMidiLearnSettingsHost {
 public:
  virtual ~NodalMidiLearnSettingsHost() = default;
  virtual NodalMidiLearnRuntime& runtime() = 0;
  // Writes the mappings in force as the default the next session starts with.
  virtual void save_default() = 0;
  // How many parts a mapping can name (the Part combo offers Auto and 1..n).
  virtual uint8_t part_count() const = 0;
};

// What a page may use. Valid while the window is open.
struct NodalSettingsContext {
  Rml::ElementDocument* document = nullptr;
  // the product's audio engine; never null (NodalSettingsEngineNone when the
  // processor offers none)
  NodalSettingsEngine* engine = nullptr;
  // MIDI learn, for the MIDI Learn page; null when the processor has none
  // (the window then shows no MIDI Learn category)
  NodalMidiLearnSettingsHost* midi_learn = nullptr;
  // the editor scale: current value, and choosing one (applied at once and
  // remembered, like the editor menu's GUI Scale)
  std::function<double()> scale_percent;
  std::function<void(double)> set_scale_percent;
  // reload the skin document (what the original does after the renderer
  // toggle); the window is rebuilt on the new document, on its first category
  std::function<void()> reload_document;
  // run on the UI thread after the current RmlUi event has finished
  std::function<void(std::function<void()>)> post;
};

class NodalSettingsPage {
 public:
  virtual ~NodalSettingsPage() = default;
  // the category button's title ("MIDI Learn")
  virtual std::string category_name() const = 0;
  // the RML template to instance ("tus_settings_midilearn")
  virtual std::string template_name() const = 0;
  // Called once, on the UI thread, right after the template was instanced.
  // `page_root` is the template's root; the page owns nothing else.
  virtual void create_ui(Rml::Element* page_root) = 0;
  // the page became the selected category
  virtual void on_selected() {}
};

using NodalSettingsPageFactory =
    std::function<std::unique_ptr<NodalSettingsPage>(NodalSettingsContext&)>;


}  // namespace pulp_importer_native_nodal
