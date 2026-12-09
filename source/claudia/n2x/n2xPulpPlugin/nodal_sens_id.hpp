#pragma once

#include "nodal_ui_manifest.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace pulp_importer_native_nodal {

// Manifest id for a source "<Name>Sens" (VM Map sensitivity) parameter, e.g.
// "CutoffSens" -> "cutoff_sens", or empty when the name is not one. The
// generic spelling rules (camel case to snake case, no break after a leading
// O digit pair) reproduce every sensitivity id except PW, which the source
// abbreviates. The result is accepted only when the manifest carries it, so a
// near-miss never resolves to an unrelated parameter.
inline std::string nodal_sens_manifest_id(std::string_view parameter) {
  if (!parameter.ends_with("Sens") || parameter.size() == 4) return {};
  std::string id;
  if (parameter == "PWSens") {
    id = "pw_sens";
  } else {
    for (std::size_t i = 0; i < parameter.size(); ++i) {
      const char c = parameter[i];
      if (std::isupper(static_cast<unsigned char>(c)) && i != 0 &&
          !(i == 1 && parameter[0] == 'O'))
        id.push_back('_');
      id.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
  }
  const auto it = std::find_if(kNodalUiManifest.begin(), kNodalUiManifest.end(),
                               [&id](const auto& spec) { return id == spec.id; });
  return it == kNodalUiManifest.end() ? std::string{} : id;
}

}  // namespace pulp_importer_native_nodal
