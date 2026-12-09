#include "nodal_feedback.hpp"
#include "nodal_feedback_sysex.hpp"
#include "n2xLib/n2xstate.h"
#include <vector>
#include <cstdint>
#include <iostream>

using Watermarks = pulp_importer_native_nodal::NodalFeedbackWatermarks<3, 2>;
static int failures = 0;
static void require(bool value, const char* name) { if (!value) { ++failures; std::cerr << "FAIL " << name << "\n"; } }
int main() {
  Watermarks marks;
  marks.admit(1, 0); require(marks.ui_current(0, 0, 1), "first admitted");
  // An ordinary audio block has no feedback admission and cannot advance A.
  require(marks.ui_current(0, 0, 1), "ordinary block leaves watermark");
  marks.admit(2, 0); require(!marks.ui_current(0, 0, 1), "A superseded");
  require(marks.ui_current(0, 0, 2), "B current");
  // This is a supersession test, not a queue-capacity test.
  marks.admit(18, 0);
  require(marks.ui_current(0, 0, 18), "latest identity current");
  marks.admit(19, 1);
  require(marks.ui_current(1, 1, 19), "part B current");
  require(marks.ui_current(0, 1, 18), "part A isolated");
  require(marks.performance_current(0, 19), "global current");
  require(marks.slot_current(3, 19), "active current");
  marks.admit_selector(20); require(marks.selector_current(20), "selector current");
  marks.reset();
  require(!marks.ui_current(1, 1, 19), "restore invalidates UI");
  require(!marks.performance_current(0, 19), "restore invalidates global");
  require(!marks.selector_current(20), "restore invalidates selector");
  using namespace pulp_importer_native_nodal;
  const auto packet = [](std::size_t size, uint8_t type, uint8_t part) {
    std::vector<uint8_t> bytes(size, 0);
    bytes[0] = 0xf0; bytes[1] = 0x33; bytes[2] = 0x0f; bytes[3] = 0x04;
    bytes[4] = type; bytes[5] = part; bytes.back() = 0xf7;
    return bytes;
  };
  for (uint8_t part = 0; part < 4; ++part) {
    const auto valid = packet(139, 0, part);
    require(nodal_feedback_dump(valid) == NodalFeedbackDump::Single, "single A-D valid");
    for (const auto index : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 138u}) {
      auto bad = valid;
      bad[index] = 0xff;
      require(nodal_feedback_dump(bad) == NodalFeedbackDump::None, "bad single header/data/footer rejected");
    }
    auto bad_device = valid;
    bad_device[2] = 16;
    require(nodal_feedback_dump(bad_device) == NodalFeedbackDump::None, "device above 15 rejected");
    auto named = packet(149, 0, part);
    require(nodal_feedback_dump(named) == NodalFeedbackDump::Single, "named single valid");
    named[138] = 0xf7; named.back() = 0;
    require(nodal_feedback_dump(named) == NodalFeedbackDump::None, "missing final terminator rejected");
  }
  for (uint8_t part = 0; part < 4; ++part) {
    n2x::State::SingleDump upstream{};
    n2x::State::createDefaultSingle(upstream, part);
    std::vector<uint8_t> bytes(upstream.begin(), upstream.begin() + 139);
    require(nodal_feedback_dump(bytes) == NodalFeedbackDump::Single, "upstream default single accepted");
    bytes.insert(bytes.end() - 1, 10, 'X');
    require(nodal_feedback_dump(bytes) == NodalFeedbackDump::Single, "upstream named single accepted");
  }
  n2x::State::MultiDump upstream_multi{};
  n2x::State::createDefaultMulti(upstream_multi);
  std::vector<uint8_t> upstream_bytes(upstream_multi.begin(), upstream_multi.begin() + 715);
  require(nodal_feedback_dump(upstream_bytes) == NodalFeedbackDump::Multi, "upstream default multi accepted");
  upstream_bytes.insert(upstream_bytes.end() - 1, 10, 'X');
  require(nodal_feedback_dump(upstream_bytes) == NodalFeedbackDump::Multi, "upstream named multi accepted");
  auto multi = packet(715, 30, 0);
  require(nodal_feedback_dump(multi) == NodalFeedbackDump::Multi, "multi valid");
  multi[5] = 1;
  require(nodal_feedback_dump(multi) == NodalFeedbackDump::None, "multi invalid program");
  for (std::size_t size : {0u, 6u, 138u, 140u, 714u, 716u, 1024u}) {
    std::vector<uint8_t> bytes(size);
    require(nodal_feedback_dump(bytes) == NodalFeedbackDump::None, "invalid length rejected");
  }
  marks.admit(21, 2, 1 | 32);
  require(marks.ui_current(2, 0, 21) && marks.selector_current(21), "route71 refreshes selected UI");
  marks.admit_all_parts(22, 1 | 2 | 4 | 8);
  for (uint8_t part = 0; part < 4; ++part)
    require(marks.ui_current(part, 0, 22), "multi invalidates all part projections");
  if (failures) return 1;
  std::cout << "native Nodal feedback watermarks: PASS\n";
  return 0;
}
