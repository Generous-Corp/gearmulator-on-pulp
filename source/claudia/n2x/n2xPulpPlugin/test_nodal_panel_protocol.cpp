#include "nodal_panel_protocol.hpp"

#include <cstdio>
#include <cstdlib>

using namespace pulp_importer_native_nodal;

namespace {
void require(bool condition, const char* message) {
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(1);
  }
}
}

int main() {
  const auto panic = nodal_emulator_button_sysex(n2x::EmuPanic);
  const auto hold = nodal_emulator_button_sysex(n2x::EmuArpHold);
  require((panic == std::array<uint8_t, 7>{0xf0, 0x33, 0x0f, 0x04, 94, 0, 0xf7}), "panic bytes");
  require((hold == std::array<uint8_t, 7>{0xf0, 0x33, 0x0f, 0x04, 95, 0, 0xf7}), "hold bytes");
  require(!nodal_arp_hold_feedback(panic), "reject wrong feedback type");
  for (uint8_t part = 0; part < 4; ++part) {
    // n2x::State::createArpHoldSysex uses this exact source protocol.
    const std::array<uint8_t, 7> feedback{
        0xf0, 0x33, 0x0f, 0x04, 96, static_cast<uint8_t>(1u << part), 0xf7};
    require(!nodal_arp_hold_feedback(std::span<const uint8_t>(feedback).first(6)),
            "reject truncated feedback");
    auto wrong_device = feedback;
    wrong_device[n2x::IdxDevice] = 0x0e;
    require(!nodal_arp_hold_feedback(wrong_device), "reject foreign device feedback");
    const auto mask = nodal_arp_hold_feedback(feedback);
    require(mask && *mask == static_cast<uint8_t>(1u << part), "parse selected part");
    for (uint8_t selected = 0; selected < 4; ++selected)
      require(nodal_arp_hold_for_part(*mask, selected) == (selected == part),
              "A-D selected-part mask");
  }
  require(!nodal_arp_hold_for_part(0xff, 4), "reject part beyond D");
  std::puts("native Nodal panel protocol: PASS (Panic, Hold feedback, A-D selection)");
}
