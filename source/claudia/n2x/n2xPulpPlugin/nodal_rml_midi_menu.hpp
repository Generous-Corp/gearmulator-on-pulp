#pragma once
#include "nodal_rml_host_access.hpp"
#include <optional>
namespace pulp_importer_native_nodal {
// Hardware options are not parameter values. Capture IDs on open so hotplug or
// equal display names cannot redirect a later click to another device.
class NodalRmlMidiMenu {
 public:
  static std::optional<NodalMidiDirection> direction(std::string_view id) {
    // the skin's port combos, and the Settings window's MIDI page's
    if (id == "MidiIn" || id == "midiInput") return NodalMidiDirection::Input;
    if (id == "MidiOut" || id == "midiOutput") return NodalMidiDirection::Output;
    return {};
  }
  void open(NodalRmlHostAccess& host, NodalMidiDirection direction) {
    direction_ = direction;
    options_ = host.rml_midi_ports(direction, true);
  }
  int maximum() const { return static_cast<int>(options_.ports.size()); }
  std::string label(int index) const {
    if (index == 0) return "<none>";
    return index > 0 && index <= maximum() ? options_.ports[index - 1].name : std::string{};
  }
  int selected(NodalRmlHostAccess& host) const {
    const auto selected_id = host.rml_midi_ports(direction_, false).selected_id;
    for (std::size_t i = 0; i < options_.ports.size(); ++i)
      if (options_.ports[i].id == selected_id) return static_cast<int>(i + 1);
    return 0;
  }
  bool select(NodalRmlHostAccess& host, int index) {
    if (index < 0 || index > maximum()) return false;
    return host.rml_select_midi_port(direction_, index == 0 ? std::string_view{} : options_.ports[index - 1].id);
  }
  static std::string display(const NodalMidiPorts& state) {
    for (const auto& port : state.ports)
      if (port.id == state.selected_id) return port.name;
    return "<none>";
  }
 private:
  NodalMidiDirection direction_ = NodalMidiDirection::Input;
  NodalMidiPorts options_;
};
} // namespace pulp_importer_native_nodal
