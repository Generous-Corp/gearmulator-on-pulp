// Linked parameters on a headless processor: how soon a linked part follows an
// edit, and what a ring of links does. The editor is not involved; the edit is
// the one the document's controls make (rml_write_parameter) and the link is
// the one the parameter menu makes (rml_run_menu_action). Needs PULP_NODAL_ROM;
// skips (77) without it.
#include "nodal_host_surface.hpp"
#include "nodal_menu_model.hpp"
#include "nodal_rml_host_access.hpp"

#include <array>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <pulp/format/headless.hpp>
#include <string_view>

namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
}
using namespace pulp_importer_native_nodal;

namespace {
int failures = 0;
void check(bool yes, const char* label) {
  std::printf("LINK_BEHAVIOUR %s %s\n", yes ? "ok  " : "FAIL", label);
  std::fflush(stdout);
  if (!yes) ++failures;
}
}  // namespace

int main() {
  if (!std::getenv("PULP_NODAL_ROM")) {
    std::puts("SKIP PULP_NODAL_ROM unset");
    return 77;
  }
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
  const auto id_of = [](uint8_t part, std::string_view source) -> std::optional<uint32_t> {
    for (const auto& spec : kNodalHostSurface)
      if (spec.part == part && spec.source == source) return spec.id;
    return std::nullopt;
  };
  const auto value = [&](uint8_t part, std::string_view source) {
    return static_cast<int>(std::lround(host.state().get_value(*id_of(part, source))));
  };
  const auto set_host = [&](uint8_t part, std::string_view source, int v) {
    host.state().set_value(*id_of(part, source), static_cast<float>(v));
  };
  const auto act = [&](NodalMenuAction::Kind kind, uint8_t part, uint8_t other, const char* name) {
    NodalMenuAction action;
    action.kind = kind;
    action.part = part;
    action.other_part = other;
    action.parameter = name;
    return access->rml_run_menu_action(action);
  };
  using Kind = NodalMenuAction::Kind;

  run(300);  // adopt the device's values
  for (uint8_t part = 1; part < 4; ++part) set_host(part, "Cutoff", 20);
  check(access->rml_write_parameter("Cutoff", 20), "source part takes a cutoff");
  run(40);
  check(value(0, "Cutoff") == 20 && value(1, "Cutoff") == 20, "parts start together");

  // An edit in the editor reaches a linked part before the next audio block.
  check(act(Kind::LinkParameter, 0, 1, "Cutoff"), "link part 1 to part 2");
  check(!act(Kind::LinkParameter, 1, 0, "Cutoff"), "the direct reverse is refused");
  check(access->rml_write_parameter("Cutoff", 35), "editor edit +15");
  check(value(1, "Cutoff") == 35, "linked part follows before any audio block");
  check(value(2, "Cutoff") == 20, "an unlinked part stays");
  run(40);
  check(value(1, "Cutoff") == 35 && value(0, "Cutoff") == 35, "and it holds after the blocks");

  // Control: a host edit of the source is noticed by the audio thread, so the
  // linked part waits for a block.
  set_host(0, "Cutoff", 45);
  check(value(1, "Cutoff") == 35, "a host edit has not reached the linked part yet");
  run(40);
  check(value(1, "Cutoff") == 45, "after the block it has");

  // A ring of three parts is allowed, and a step goes round it once.
  check(act(Kind::LinkParameter, 1, 2, "Cutoff"), "link part 2 to part 3");
  check(act(Kind::LinkParameter, 2, 0, "Cutoff"), "close the ring with part 3 to part 1");
  check(!act(Kind::LinkParameter, 2, 1, "Cutoff"), "but a direct reverse inside it is refused");
  run(340);
  check(value(2, "Cutoff") == 45 && value(0, "Cutoff") == 45, "linking gave the parts the source value");
  check(access->rml_write_parameter("Cutoff", 55), "editor edit +10 on a ring");
  check(value(1, "Cutoff") == 55 && value(2, "Cutoff") == 55, "the other parts took the step");
  check(value(0, "Cutoff") == 65, "the step came back to the source once");
  run(200);
  check(value(0, "Cutoff") == 65 && value(1, "Cutoff") == 55 && value(2, "Cutoff") == 55,
        "and nothing keeps circulating");
  check(access->rml_read_parameter("Cutoff") == 65, "the editor shows the source's final value");

  std::printf("LINK_BEHAVIOUR %s\n", failures ? "FAIL" : "PASS");
  std::fflush(stdout);
  std::_Exit(failures ? 1 : 0);
}
