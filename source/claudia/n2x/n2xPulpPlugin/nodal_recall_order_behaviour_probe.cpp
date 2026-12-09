// Patch recall versus a knob edit that has not reached the device yet, on a
// headless processor. The device applies an edit only when audio renders, so
// in a stopped DAW an edit and a following recall can reach the same block.
// The original applies them in the order the user made them: a recall
// replaces the part's values, including an edit made before it, and an edit
// made after the recall still applies on top. Needs PULP_NODAL_ROM; skips
// (77) without it. The patches come from a preset folder the probe writes
// (argv[1]): two single programs whose cutoffs differ.
#include "nodal_host_surface.hpp"
#include "nodal_rml_host_access.hpp"
#include "n2xLib/n2xmiditypes.h"
#include "n2xLib/n2xstate.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <pulp/format/headless.hpp>
#include <string_view>
#include <thread>

namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
}
using namespace pulp_importer_native_nodal;

namespace {
int failures = 0;
void check(bool yes, const char* label) {
  std::printf("RECALL_ORDER %s %s\n", yes ? "ok  " : "FAIL", label);
  std::fflush(stdout);
  if (!yes) ++failures;
}
}  // namespace

constexpr int kCutoffA = 29, kCutoffB = 90;

bool write_presets(const std::filesystem::path& dir) {
  std::error_code error;
  std::filesystem::remove_all(dir, error);
  std::filesystem::create_directories(dir);
  std::ofstream out(dir / "recall-order.syx", std::ios::binary);
  const int cutoffs[] = {kCutoffA, kCutoffB};
  for (uint8_t program = 0; program < 2; ++program) {
    n2x::State::SingleDump single{};
    n2x::State::createDefaultSingle(single, program, n2x::SingleDumpBankA);
    n2x::State::changeSingleParameter(single, n2x::Cutoff, static_cast<uint8_t>(cutoffs[program]));
    out.write(reinterpret_cast<const char*>(single.data()), n2x::g_singleDumpSize);
  }
  return static_cast<bool>(out);
}

int main(int argc, char** argv) {
  if (!std::getenv("PULP_NODAL_ROM")) {
    std::puts("SKIP PULP_NODAL_ROM unset");
    return 77;
  }
  if (argc != 2 || !write_presets(argv[1])) {
    std::puts("FAIL usage: nodal_recall_order_behaviour_probe <scratch preset folder>");
    return 1;
  }
  setenv("PULP_NODAL_PRESET_DIR", argv[1], 1);
  pulp::format::HeadlessHost host(create_native_nodal_proof);
  host.prepare(98304, 64, 0, 4);
  auto* access = dynamic_cast<NodalRmlHostAccess*>(host.processor());
  if (!access || !access->rml_select_part(0)) {
    std::puts("FAIL interfaces");
    std::fflush(stdout);
    return 1;
  }
  std::array<std::array<float, 64>, 4> audio{};
  std::array<float*, 4> channels{};
  for (unsigned i = 0; i < 4; ++i) channels[i] = audio[i].data();
  pulp::audio::BufferView<float> output(channels.data(), 4, 64);
  pulp::audio::BufferView<const float> input(nullptr, 0, 64);
  pulp::midi::MidiBuffer empty, returned;
  const auto run = [&](unsigned blocks) {
    for (unsigned i = 0; i < blocks; ++i) {
      pulp::format::ProcessContext context;
      context.process_mode = pulp::format::ProcessMode::Realtime;
      host.process(output, input, empty, returned, context);
      // The device runs on its own thread; paced blocks let it keep up.
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  };
  const auto cutoff_id = [] {
    for (const auto& spec : kNodalHostSurface)
      if (spec.part == 0 && std::string_view(spec.source) == "Cutoff") return spec.id;
    return uint32_t{0};
  }();
  const auto cutoff = [&] { return static_cast<int>(std::lround(host.state().get_value(cutoff_id))); };

  run(300);  // adopt the device's values
  // Imported presets follow the five built-in rows (Current Edit A-D and the
  // Current Performance), in file order.
  const auto catalog = access->rml_browser_catalog();
  std::optional<uint32_t> row_a, row_b;
  for (const auto& row : catalog.rows) {
    if (row.performance || row.row < 5) continue;
    if (!row_a) row_a = row.row;
    else if (!row_b) row_b = row.row;
  }
  check(row_a && row_b, "the written presets are listed");
  if (!row_a || !row_b) {
    std::printf("RECALL_ORDER FAIL\n");
    std::_Exit(1);
  }
  const int cutoff_a = kCutoffA;
  // Control: recalls reach the device and the two programs differ.
  check(access->rml_select_row(*row_b, true), "recall program B");
  run(200);
  check(cutoff() == kCutoffB, "program B's cutoff is shown");
  check(access->rml_select_row(*row_a, true), "recall program A");
  run(200);
  check(cutoff() == cutoff_a, "program A's cutoff is shown");
  const int edited = cutoff_a < 64 ? 120 : 5;

  // Edit, then recall, with no audio between: the recall wins.
  check(access->rml_write_parameter("Cutoff", edited), "edit the cutoff");
  check(access->rml_select_row(*row_a, true), "recall program A again before any audio block");
  run(300);
  std::printf("RECALL_ORDER edit_then_recall cutoff=%d patch=%d edit=%d\n", cutoff(), cutoff_a, edited);
  check(cutoff() == cutoff_a, "the recalled patch's cutoff replaces the earlier edit");
  check(access->rml_read_parameter("Cutoff") == cutoff_a, "the editor shows the patch's cutoff");

  // Control: the same edit with audio between edit and recall.
  check(access->rml_write_parameter("Cutoff", edited), "edit the cutoff");
  run(100);
  check(cutoff() == edited, "the edit alone reaches the device");
  check(access->rml_select_row(*row_a, true), "recall program A");
  run(300);
  check(cutoff() == cutoff_a, "a recall after a rendered edit restores the patch");

  // Recall, then edit, with no audio between: the edit still applies.
  check(access->rml_select_row(*row_a, true), "recall program A");
  check(access->rml_write_parameter("Cutoff", edited), "edit the cutoff after the recall");
  run(300);
  std::printf("RECALL_ORDER recall_then_edit cutoff=%d patch=%d edit=%d\n", cutoff(), cutoff_a, edited);
  check(cutoff() == edited, "an edit made after the recall stays");

  // The same two orders for a host's write to the part's host parameter
  // (automation in a stopped DAW). The host write reaches the editor only in
  // the next block's scan, but it keeps the time the host made it.
  const auto host_write = [&](int v) { host.state().set_value(cutoff_id, static_cast<float>(v)); };
  check(access->rml_select_row(*row_a, true), "recall program A");
  run(200);
  host_write(edited);
  check(access->rml_select_row(*row_a, true), "host writes the cutoff, then program A is recalled");
  run(300);
  std::printf("RECALL_ORDER host_write_then_recall cutoff=%d patch=%d edit=%d\n", cutoff(), cutoff_a, edited);
  check(cutoff() == cutoff_a, "the recalled patch replaces the host's earlier write");
  check(access->rml_select_row(*row_a, true), "recall program A");
  host_write(edited);
  run(300);
  std::printf("RECALL_ORDER recall_then_host_write cutoff=%d patch=%d edit=%d\n", cutoff(), cutoff_a, edited);
  check(cutoff() == edited, "a host write made after the recall stays");
  // Control: a host write with audio after it reaches the device.
  check(access->rml_select_row(*row_a, true), "recall program A");
  run(200);
  host_write(edited);
  run(200);
  check(cutoff() == edited, "a rendered host write reaches the device");

  std::printf("RECALL_ORDER %s\n", failures ? "FAIL" : "PASS");
  std::fflush(stdout);
  std::_Exit(failures ? 1 : 0);
}
