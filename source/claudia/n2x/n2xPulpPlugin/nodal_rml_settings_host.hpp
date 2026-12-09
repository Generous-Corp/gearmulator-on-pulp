#pragma once

// What the RmlUi view needs from the product's Settings window, without
// depending on it: whether it is open (then it owns all pointer input, like a
// popup), a per-frame tick that carries out a pending open or close, and
// closing it from the view (Esc). The product supplies it through
// NodalRmlHostAccess::rml_settings_host(); hosts without one have no Settings.

namespace pulp_importer_native_nodal {

class NodalRmlSettingsHost {
 public:
  virtual ~NodalRmlSettingsHost() = default;
  virtual bool is_open() const = 0;
  // Open (or close) the window at the next tick, outside any RmlUi event.
  virtual void request_open() = 0;
  virtual void request_close() = 0;
  // true when the tick changed the document, so that a frame is needed
  virtual bool tick() = 0;
};

}  // namespace pulp_importer_native_nodal
