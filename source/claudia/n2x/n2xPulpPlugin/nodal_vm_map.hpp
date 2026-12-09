#pragma once

#include "nodal_rml_host_access.hpp"
#include "nodal_parameter_text.hpp"
#include <algorithm>

namespace pulp_importer_native_nodal {

// A suffix alone is not a binding: both upstream parameter descriptions must
// exist, and callers must additionally find both controls in the loaded skin.
inline std::string nodal_vm_base(std::string_view parameter) {
  const auto base = parameter.ends_with("Sens")
                        ? parameter.substr(0, parameter.size() - 4) : parameter;
  if (!nodal_parameter_description(base) ||
      !nodal_parameter_description(std::string(base) + "Sens")) return {};
  return std::string(base);
}

inline std::optional<int> nodal_vm_value(const NodalRmlHostAccess& access,
                                       std::string_view base) {
  const auto value = access.rml_read_parameter(base);
  const auto offset = access.rml_read_parameter(std::string(base) + "Sens");
  if (!value || !offset) return {};
  const auto* spec = nodal_parameter_description(base);
  if (!spec) return {};
  return std::clamp(*value + *offset, spec->minimum, spec->maximum);
}

inline bool nodal_vm_write(NodalRmlHostAccess& access, std::string_view base,
                           int displayed_value) {
  const auto value = access.rml_read_parameter(base);
  return value && access.rml_write_parameter(std::string(base) + "Sens",
                                             displayed_value - *value);
}

}  // namespace pulp_importer_native_nodal
