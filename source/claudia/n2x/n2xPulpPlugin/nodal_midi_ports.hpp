#pragma once
#include <string>
#include <vector>
namespace pulp_importer_native_nodal {
enum class NodalMidiDirection { Input, Output };
struct NodalMidiPort { std::string id, name; };
struct NodalMidiPorts {
  std::vector<NodalMidiPort> ports;
  std::string selected_id, error;
};
} // namespace pulp_importer_native_nodal
