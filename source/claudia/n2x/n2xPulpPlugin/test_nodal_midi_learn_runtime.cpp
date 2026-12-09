#include "nodal_midi_learn_runtime.hpp"
#include "nodal_test_require.hpp"

#include <thread>

using namespace pulp_importer_native_nodal;

namespace {
NodalMidiMessage cc(uint8_t channel, uint8_t controller, uint8_t value) {
  return {static_cast<uint8_t>(0xb0 | channel), controller, value};
}
NodalLearnMapping mapping(uint8_t controller, const char* param) {
  NodalLearnMapping m;
  m.controller = controller;
  m.param = param;
  return m;
}

void test_mappings_and_sources() {
  NodalMidiLearnRuntime runtime;
  NodalLearnPreset preset;
  preset.mappings = {mapping(74, "Cutoff")};
  runtime.set_preset(preset);
  runtime.begin_block();
  int applied = 0;
  std::string last;
  const auto apply = [&](const NodalLearnMapping& m, const NodalMidiMessage&) { ++applied; last = m.param; };
  NODAL_REQUIRE(runtime.handle(cc(0, 74, 9), true, apply) == NodalLearnVerdict::Consumed);
  NODAL_REQUIRE(applied == 1 && last == "Cutoff");
  // an event nothing maps goes on to the device
  NODAL_REQUIRE(runtime.handle(cc(0, 75, 9), true, apply) == NodalLearnVerdict::Pass);
  NODAL_REQUIRE(applied == 1);
  // a source that is switched off is left alone, mapped or not
  runtime.set_input_sources(kNodalLearnSourcePhysical);
  runtime.begin_block();
  NODAL_REQUIRE(runtime.handle(cc(0, 74, 9), true, apply) == NodalLearnVerdict::Pass);
  NODAL_REQUIRE(runtime.handle(cc(0, 74, 9), false, apply) == NodalLearnVerdict::Consumed);
  runtime.set_input_sources(0);
  runtime.begin_block();
  NODAL_REQUIRE(runtime.handle(cc(0, 74, 9), false, apply) == NodalLearnVerdict::Pass);
  NODAL_REQUIRE(applied == 2);
  // changes reach the audio thread only at the start of a block
  runtime.set_input_sources(kNodalLearnDefaultSources);
  NODAL_REQUIRE(runtime.handle(cc(0, 74, 9), true, apply) == NodalLearnVerdict::Pass);
  runtime.begin_block();
  NODAL_REQUIRE(runtime.handle(cc(0, 74, 9), true, apply) == NodalLearnVerdict::Consumed);
}

void test_learning() {
  NodalMidiLearnRuntime runtime;
  NodalLearnPreset preset;
  preset.mappings = {mapping(74, "Cutoff")};
  runtime.set_preset(preset);
  int applied = 0;
  const auto apply = [&](const NodalLearnMapping&, const NodalMidiMessage&) { ++applied; };
  runtime.start_learning("Mix");
  NODAL_REQUIRE(runtime.learning() && runtime.learning_param() == "Mix");
  runtime.begin_block();
  // while learning every event is taken, mapped or not, notes included, and none applies
  NODAL_REQUIRE(runtime.handle(cc(1, 74, 10), true, apply) == NodalLearnVerdict::Consumed);
  NODAL_REQUIRE(runtime.handle(NodalMidiMessage{0x91, 60, 100}, true, apply) == NodalLearnVerdict::Consumed);
  NODAL_REQUIRE(applied == 0 && runtime.learning() && !runtime.take_learned());
  NODAL_REQUIRE(runtime.handle(cc(1, 74, 40), true, apply) == NodalLearnVerdict::Consumed);
  NODAL_REQUIRE(!runtime.learning());
  const auto learned = runtime.take_learned();
  NODAL_REQUIRE(learned && learned->param == "Mix" && learned->controller == 74 && learned->channel == 1);
  NODAL_REQUIRE(!runtime.take_learned());
  // the gesture is over for the audio thread at its next block
  runtime.begin_block();
  NODAL_REQUIRE(runtime.handle(cc(0, 74, 9), true, apply) == NodalLearnVerdict::Consumed && applied == 1);
  // a cancelled gesture teaches nothing, and so does leaving the mode
  runtime.start_learning("Gain");
  runtime.cancel_learning();
  NODAL_REQUIRE(!runtime.learning() && !runtime.take_learned());
  runtime.set_mode(true);
  runtime.start_learning("Gain");
  runtime.set_mode(false);
  NODAL_REQUIRE(!runtime.learning() && !runtime.mode());
  // a disabled source is not listened to while learning either
  runtime.set_input_sources(kNodalLearnSourcePhysical);
  runtime.start_learning("Gain");
  runtime.begin_block();
  NODAL_REQUIRE(runtime.handle(cc(1, 5, 10), true, apply) == NodalLearnVerdict::Pass);
}

void test_files() {
  const auto folder = std::filesystem::path("nodal-learn-runtime-test") / "midilearn";
  std::error_code ec;
  std::filesystem::remove_all("nodal-learn-runtime-test", ec);
  NodalLearnPreset preset;
  preset.name = "__default";
  preset.mappings = {mapping(74, "Cutoff"), mapping(7, "Gain")};
  NODAL_REQUIRE(nodal_learn_save_preset(folder / "__default.json", preset));
  NODAL_REQUIRE(!std::filesystem::exists(folder / "__default.json.tmp"));
  NodalLearnPreset back;
  NODAL_REQUIRE(nodal_learn_load_preset(folder / "__default.json", back) && back.mappings == preset.mappings);
  NodalLearnPreset untouched = preset;
  NODAL_REQUIRE(!nodal_learn_load_preset(folder / "missing.json", untouched) && untouched.mappings == preset.mappings);
  {
    std::ofstream(folder / "bad.json") << "{ not json";
  }
  NODAL_REQUIRE(!nodal_learn_load_preset(folder / "bad.json", untouched) && untouched.mappings == preset.mappings);
  std::filesystem::remove_all("nodal-learn-runtime-test", ec);
}

// The UI thread replaces the preset while the audio thread handles events: each
// event sees one whole preset, never a mix of two.
void test_threads() {
  NodalMidiLearnRuntime runtime;
  std::atomic<bool> stop{false};
  std::atomic<int> torn{0};
  std::thread ui([&] {
    for (int i = 0; i < 4000; ++i) {
      NodalLearnPreset preset;
      const bool a = i % 2 == 0;
      preset.mappings = {mapping(a ? 1 : 2, a ? "A" : "B"), mapping(a ? 3 : 4, a ? "A" : "B")};
      runtime.set_preset(std::move(preset));
      if (i % 7 == 0) runtime.start_learning("X");
      if (i % 11 == 0) runtime.cancel_learning();
    }
    stop = true;
  });
  const auto apply = [&](const NodalLearnMapping& m, const NodalMidiMessage&) {
    const bool a = m.param == "A";
    if ((a && m.controller != 1 && m.controller != 3) || (!a && m.controller != 2 && m.controller != 4)) ++torn;
  };
  while (!stop) {
    runtime.begin_block();
    for (uint8_t controller = 1; controller <= 4; ++controller) (void)runtime.handle(cc(0, controller, 1), true, apply);
  }
  ui.join();
  NODAL_REQUIRE(torn == 0);
}
}  // namespace

int main() {
  test_mappings_and_sources();
  test_learning();
  test_files();
  test_threads();
  std::puts("native_nodal_midi_learn_runtime: PASS");
  return 0;
}
