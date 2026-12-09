#pragma once

// Renderer-neutral action contract shared by the private RmlUi compatibility
// element and the product host adapter.  The callback is deliberately
// synchronous: a true result means the host accepted the request and read
// back the authoritative state before the element changes its DOM state.

#include <functional>
#include <optional>
#include <string_view>

namespace pulp_importer_rml {

struct ControlAction final {
  std::string_view parameter;
  int value = 0;
};

using ControlActionCallback = std::function<bool(const ControlAction&)>;
using ControlValueReader =
    std::function<std::optional<int>(std::string_view parameter)>;
using ButtonActionCallback = std::function<bool(std::string_view id)>;
using TabActionCallback =
    std::function<bool(std::string_view group, std::string_view page)>;

}  // namespace pulp_importer_rml
