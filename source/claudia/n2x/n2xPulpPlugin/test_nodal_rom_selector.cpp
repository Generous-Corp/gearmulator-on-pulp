#include "nodal_rom_selector.hpp"

#include <iostream>
#include <string_view>

bool expect(bool condition, std::string_view message) {
  if (condition) return true;
  std::cerr << "native Nodal ROM selector contract: FAIL: " << message << '\n';
  return false;
}

int main() {
  using pulp_importer_native_nodal::kNodalRomSelectorInteractive;
  using pulp_importer_native_nodal::nodal_rom_selector_text;

  bool valid = true;
  valid &= expect(!kNodalRomSelectorInteractive, "selector must be disabled");
  valid &= expect(nodal_rom_selector_text(0, {}) == "<No ROM found>",
                 "missing ROM text");
  valid &= expect(nodal_rom_selector_text(1, "invalid.bin") == "<Invalid ROM>",
                 "invalid ROM text");
  valid &= expect(nodal_rom_selector_text(2, "nord_lead_2x.bin") ==
                     "nord_lead_2x.bin",
                 "valid ROM basename");
  valid &= expect(nodal_rom_selector_text(2, "custom.bin") == "custom.bin",
                 "stable valid basename");
  if (!valid) return 1;

  std::cout << "native Nodal ROM selector contract: PASS\n";
}
