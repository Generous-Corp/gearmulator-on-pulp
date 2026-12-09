#include "nodal_control_audit.hpp"
#include "nodal_performance_manifest.hpp"
#include "nodal_rml_host_access.hpp"
#include "nodal_ui_manifest.hpp"
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <pulp/format/headless.hpp>
#include <thread>
namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
}
using namespace pulp_importer_native_nodal;
void require(bool yes, const char *label) {
  if (!yes) {
    std::cerr << "FAIL " << label << std::endl;
    std::_Exit(1);
  }
}
int main() {
  require(std::getenv("PULP_NODAL_ROM"), "private ROM required");
  pulp::format::HeadlessHost host(create_native_nodal_proof);
  host.prepare(98304, 64, 0, 4);
  auto *access = dynamic_cast<NodalRmlHostAccess *>(host.processor());
  auto *audit = dynamic_cast<NodalControlAuditAccess *>(host.processor());
  require(access && audit, "interfaces");
  require(access->rml_select_part(0), "part");
  std::array<std::array<float, 64>, 4> audio{};
  std::array<float *, 4> channels{};
  for (unsigned i = 0; i < 4; ++i)
    channels[i] = audio[i].data();
  pulp::audio::BufferView<float> output(channels.data(), 4, 64);
  pulp::audio::BufferView<const float> input(nullptr, 0, 64);
  pulp::midi::MidiBuffer empty, full, returned;
  for (unsigned i = 0; i < 128; ++i)
    full.add(
        pulp::midi::MidiEvent{choc::midi::ShortMessage(0xb0, 1, 0), 0, 0.0});
  const auto run = [&](unsigned blocks, bool paced, bool saturated = false) {
    for (unsigned i = 0; i < blocks; ++i) {
      pulp::format::ProcessContext context;
      context.process_mode = pulp::format::ProcessMode::Realtime;
      host.process(output, input, saturated ? full : empty, returned, context);
      if (paced)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };
  constexpr auto ring_id = static_cast<pulp::state::ParamID>(
      100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2);
  run(300, true);
  const auto baseline = audit->nodal_control_audit_snapshot();
  require(access->rml_write_parameter("Cutoff", 61), "first cutoff");
  host.state().set_value(ring_id, 1);
  run(300, true, true);
  const auto sent = audit->nodal_control_audit_snapshot();
  require(sent.cc[74] - baseline.cc[74] == 1,
          "one cutoff despite full MIDI input");
  require(sent.ring - baseline.ring == 1, "one ring despite full MIDI input");
  run(300, true);
  const auto idle = audit->nodal_control_audit_snapshot();
  require(idle.cc[74] == sent.cc[74] && idle.ring == sent.ring,
          "unchanged controls not replayed");
  run(10000, false);
  const auto full_queue = audit->nodal_control_audit_snapshot();
  require(full_queue.rejected_submissions > idle.rejected_submissions,
          "queue saturation observed");
  require(access->rml_write_parameter("Cutoff", 62), "pending cutoff");
  host.state().set_value(ring_id, 0);
  run(1000, false, true);
  run(500, true);
  const auto settled = audit->nodal_control_audit_snapshot();
  require(settled.cc[74] > idle.cc[74] && settled.ring > idle.ring,
          "rejected edits eventually processed");
  const auto state = access->rml_snapshot();
  require(state && state->cutoff_value == 62, "worker final cutoff");
  run(300, true, true);
  const auto after = audit->nodal_control_audit_snapshot();
  require(after.cc[74] == settled.cc[74] && after.ring == settled.ring,
          "settled edits remain acknowledged under full MIDI input");
  std::cout << "CONTROL_ADMISSION_PASS cutoff=" << after.cc[74]
            << " ring=" << after.ring
            << " rejected=" << after.rejected_submissions << std::endl;
  std::_Exit(0);
}
