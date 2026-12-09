// MIDI Learn on a headless processor: what a learned mapping does to the
// parameters and the device, what a learning gesture takes, what feedback goes
// out and what it never does, and what a saved state brings back. The editor is
// not involved; the overlay clicks are the ones the view makes
// (rml_midi_learn_click) and the mappings of the first scenarios come from the
// default file the processor reads at construction. Needs PULP_NODAL_ROM;
// skips (77) without it. TUS_DATA_FOLDER is set by the caller to an empty folder.
#include "nodal_host_surface.hpp"
#include "nodal_menu_model.hpp"
#include "nodal_midi_learn_runtime.hpp"
#include "nodal_midi_state.hpp"
#include "nodal_param_regions.hpp"
#include "nodal_rml_host_access.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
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
  std::printf("MIDI_LEARN %s %s\n", yes ? "ok  " : "FAIL", label);
  std::fflush(stdout);
  if (!yes) ++failures;
}

NodalLearnMapping mapping(uint8_t controller, const char* param, uint8_t channel = kNodalLearnAllChannels,
                          uint8_t part = kNodalLearnAutoPart) {
  NodalLearnMapping m;
  m.controller = controller;
  m.param = param;
  m.channel = channel;
  m.part = part;
  return m;
}

struct Rig {
  std::unique_ptr<pulp::format::HeadlessHost> host;
  NodalRmlHostAccess* access = nullptr;
  std::array<std::array<float, 64>, 4> audio{};
  std::array<float*, 4> channels{};
  std::vector<pulp::midi::MidiEvent> out;  // what the host would have received, all blocks so far

  explicit Rig() {
    host = std::make_unique<pulp::format::HeadlessHost>(create_native_nodal_proof);
    host->prepare(98304, 64, 0, 4);
    access = dynamic_cast<NodalRmlHostAccess*>(host->processor());
    for (unsigned i = 0; i < 4; ++i) channels[i] = audio[i].data();
  }

  void run(unsigned blocks, const std::vector<pulp::midi::MidiEvent>& events = {}) {
    pulp::audio::BufferView<float> output(channels.data(), 4, 64);
    pulp::audio::BufferView<const float> input(nullptr, 0, 64);
    for (unsigned i = 0; i < blocks; ++i) {
      pulp::midi::MidiBuffer in, returned;
      in.reserve(512);
      if (i == 0)
        for (const auto& event : events) in.add(event);
      pulp::format::ProcessContext context;
      context.process_mode = pulp::format::ProcessMode::Realtime;
      host->process(output, input, in, returned, context);
      for (const auto& event : returned) out.push_back(event);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  std::optional<uint32_t> id_of(uint8_t part, std::string_view source) const {
    for (const auto& spec : kNodalHostSurface)
      if (spec.part == part && spec.source == source) return spec.id;
    return std::nullopt;
  }
  int value(uint8_t part, std::string_view source) const {
    return static_cast<int>(std::lround(host->state().get_value(*id_of(part, source))));
  }
  void set_host(uint8_t part, std::string_view source, int v) {
    host->state().set_value(*id_of(part, source), static_cast<float>(v));
  }
  bool act(NodalMenuAction::Kind kind, uint8_t part, uint8_t other, const char* name) {
    NodalMenuAction action;
    action.kind = kind;
    action.part = part;
    action.other_part = other;
    action.parameter = name;
    return access->rml_run_menu_action(action);
  }
  // What the device holds for a parameter of a part: its own dump, which only
  // what reached the device changes.
  std::optional<int> device_value(uint8_t part, std::string_view name) const {
    const auto bytes = host->processor()->serialize_plugin_state();
    const auto decoded = nodal_decode_midi_state(bytes);
    if (decoded.error != NodalMidiStateError::None || decoded.dsp.size() < n2x::g_multiDumpSize) return std::nullopt;
    n2x::State::MultiDump multi{};
    std::copy_n(decoded.dsp.begin(), multi.size(), multi.begin());
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, multi, part);
    return nodal_read_param(single, name);
  }
  // the feedback messages received so far for a controller
  std::vector<int> fed_back(uint8_t controller) const {
    std::vector<int> values;
    for (const auto& event : out)
      if (event.size() == 3 && (event.data()[0] & 0xf0) == 0xb0 && event.data()[1] == controller)
        values.push_back(event.data()[2]);
    return values;
  }
};

pulp::midi::MidiEvent cc(uint8_t channel, uint8_t controller, uint8_t value) {
  return pulp::midi::MidiEvent::cc(channel, controller, value);
}
bool near(int a, int b, int tolerance = 1) { return std::abs(a - b) <= tolerance; }

void settle_channels(Rig& rig) {
  rig.set_host(4, "PerfMidiChannelA", 0);
  rig.set_host(4, "PerfMidiChannelB", 1);
  rig.set_host(4, "PerfMidiChannelC", 2);
  rig.set_host(4, "PerfMidiChannelD", 3);
  rig.run(20);
}
}  // namespace

int main() {
  if (!std::getenv("PULP_NODAL_ROM") || !std::getenv("TUS_DATA_FOLDER")) {
    std::puts("SKIP PULP_NODAL_ROM or TUS_DATA_FOLDER unset");
    return 77;
  }
  std::error_code ec;
  std::filesystem::remove_all(nodal_learn_folder(), ec);

  // ---- mappings from the default file ----
  NodalLearnPreset preset;
  preset.name = "__default";
  auto relative = mapping(22, "Mix", kNodalLearnAllChannels, 2);
  relative.mode = NodalLearnMode::RelativeSigned;
  auto inverted = mapping(23, "Gain");
  inverted.invert = true;
  auto fed = mapping(24, "Resonance");
  fed.feedback_targets = kNodalLearnFeedbackHost;
  auto shadow = mapping(74, "Resonance");  // 74 is the device's own Cutoff controller
  preset.mappings = {mapping(21, "Cutoff"), relative, inverted, fed, shadow};
  check(nodal_learn_save_preset(nodal_learn_default_file(), preset), "default file written");

  {
    Rig rig;
    check(rig.access != nullptr, "interfaces");
    settle_channels(rig);
    rig.run(300);  // adopt the device's values

    // Absolute: the part whose channel the event is on follows, the others stay.
    const auto cutoff1_before = rig.value(1, "Cutoff");
    rig.run(1, {cc(0, 21, 100)});
    rig.run(5);
    const auto cutoff0 = rig.value(0, "Cutoff");
    check(near(cutoff0, 100), "CC21 on channel 1 sets part A's cutoff");
    check(rig.value(1, "Cutoff") == cutoff1_before, "part B is not touched");
    rig.run(1, {cc(1, 21, 40)});
    rig.run(5);
    check(near(rig.value(1, "Cutoff"), 40) && rig.value(0, "Cutoff") == cutoff0, "channel 2 reaches part B only");
    // a channel no part listens on reaches none
    rig.run(1, {cc(9, 21, 7)});
    rig.run(5);
    check(rig.value(0, "Cutoff") == cutoff0 && near(rig.value(1, "Cutoff"), 40), "an unclaimed channel changes nothing");

    // Relative signed on a specific part, whatever the channel.
    const auto mix2 = rig.value(2, "Mix");
    rig.run(1, {cc(5, 22, 1)});
    rig.run(5);
    check(rig.value(2, "Mix") == mix2 + 1, "relative +1 for the part the mapping names");
    rig.run(1, {cc(5, 22, 127)});
    rig.run(5);
    check(rig.value(2, "Mix") == mix2, "relative -1 steps back");

    // Inverted absolute.
    rig.run(1, {cc(0, 23, 127)});
    rig.run(5);
    check(rig.value(0, "Gain") == 0, "an inverted mapping turns full scale into the minimum");

    // The event is taken: the device's own mapping of CC74 (cutoff) never sees it.
    const auto device_cutoff_before = rig.device_value(0, "Cutoff");
    rig.run(1, {cc(0, 74, 90)});
    rig.run(60);
    check(near(rig.value(0, "Resonance"), 90), "CC74 learned for resonance sets resonance");
    check(device_cutoff_before && rig.device_value(0, "Cutoff") == device_cutoff_before,
          "and the device did not also take it as cutoff");
    // Control for that reading: a controller nothing learned does reach the device.
    rig.run(1, {cc(0, 43, 77)});
    int device_taken = rig.device_value(0, "FilterEnvAmount").value_or(-1);
    for (int i = 0; i < 30 && device_taken != 77; ++i) {
      rig.run(20);
      device_taken = rig.device_value(0, "FilterEnvAmount").value_or(-1);
    }
    std::printf("MIDI_LEARN info device took CC43 as %d\n", device_taken);
    check(device_taken == 77, "an unmapped controller still reaches the device");

    // Feedback. Resonance is mapped to CC24 with host feedback. MIDI-origin: none.
    rig.out.clear();
    rig.run(1, {cc(0, 24, 64)});
    rig.run(10);
    check(near(rig.value(0, "Resonance"), 64), "CC24 sets resonance");
    check(rig.fed_back(24).empty(), "a change MIDI made is not fed back");
    // automation: fed back, absolute
    rig.set_host(0, "Resonance", 30);
    rig.run(10);
    auto fed_values = rig.fed_back(24);
    check(fed_values.size() == 1 && near(fed_values[0], 30), "an automated change is fed back as an absolute value");
    // the editor
    rig.out.clear();
    check(rig.access->rml_select_part(0) && rig.access->rml_write_parameter("Resonance", 50), "editor edit");
    rig.run(10);
    fed_values = rig.fed_back(24);
    check(fed_values.size() == 1 && near(fed_values[0], 50), "an editor change is fed back");
    // part B's resonance is not what the mapping follows
    rig.out.clear();
    rig.set_host(1, "Resonance", 10);
    rig.run(10);
    check(rig.fed_back(24).empty(), "feedback follows part A's parameter only, as the original does");
    // another parameter without a mapping that asks for feedback
    rig.set_host(0, "Mix", 20);
    rig.run(10);
    check(rig.fed_back(22).empty(), "a mapping with no feedback target sends none");

    // Links: a step MIDI makes travels once, tagged as MIDI, so the linked part A hears no feedback.
    rig.set_host(0, "Resonance", 40);
    rig.set_host(1, "Resonance", 40);
    rig.run(20);
    check(rig.act(NodalMenuAction::Kind::LinkParameter, 1, 0, "Resonance"), "link part B to part A");
    rig.run(20);
    rig.out.clear();
    const auto a_before = rig.value(0, "Resonance"), b_before = rig.value(1, "Resonance");
    rig.run(1, {cc(1, 74, static_cast<uint8_t>(b_before + 5))});  // CC74: absolute, resonance on part B
    rig.run(20);
    const auto step = rig.value(1, "Resonance") - b_before;
    check(step >= 4 && step <= 5, "MIDI moved part B");
    check(rig.value(0, "Resonance") == a_before + step, "the linked part A took the step once");
    check(rig.fed_back(24).empty(), "and no feedback was sent for the MIDI-origin step");
    // control: the same step by the editor, on part B, is fed back through the link to part A
    rig.out.clear();
    check(rig.access->rml_select_part(1) && rig.access->rml_write_parameter("Resonance", b_before + 12), "editor edit on B");
    rig.run(20);
    fed_values = rig.fed_back(24);
    check(rig.value(0, "Resonance") == a_before + 12 && fed_values.size() >= 1 &&
              near(fed_values.back(), a_before + 12),
          "an editor step on B reaches A through the link and is fed back");
    check(rig.access->rml_select_part(0), "back to part A");
  }

  // ---- learning through the editor's calls, and what persists ----
  std::filesystem::remove_all(nodal_learn_folder(), ec);
  std::vector<uint8_t> saved_state;
  {
    Rig rig;
    settle_channels(rig);
    rig.run(200);
    auto& access = *rig.access;
    check(!access.rml_midi_learn_mode() && access.rml_midi_learn_overlay("Cutoff").look ==
                                               NodalMidiLearnOverlay::Look::Hidden,
          "no overlays outside the mode");
    check(!access.rml_midi_learn_click("Cutoff"), "a click outside the mode learns nothing");
    access.rml_set_midi_learn_mode(true);
    access.rml_midi_learn_tick();
    check(access.rml_midi_learn_overlay("Cutoff").look == NodalMidiLearnOverlay::Look::Unbound, "unmapped controls show unbound");
    check(access.rml_midi_learn_click("Cutoff"), "click starts learning");
    access.rml_midi_learn_tick();
    check(access.rml_midi_learn_overlay("Cutoff").look == NodalMidiLearnOverlay::Look::Listening, "the control listens");
    check(access.rml_midi_learn_overlay("Mix").look == NodalMidiLearnOverlay::Look::Unbound, "the others do not");
    // while learning, events are taken: nothing reaches the device (CC43 would set FilterEnvAmount)
    const auto before = rig.device_value(0, "FilterEnvAmount");
    rig.run(1, {cc(2, 43, 90), pulp::midi::MidiEvent::note_on(2, 60, 100)});
    rig.run(40);
    check(before && rig.device_value(0, "FilterEnvAmount") == before, "learning takes the events");
    check(access.rml_midi_learn_overlay("Cutoff").look == NodalMidiLearnOverlay::Look::Listening, "one value is not enough");
    // Part-control writes are not starved by the burst a learning gesture takes.
    std::vector<pulp::midi::MidiEvent> burst;
    for (int i = 0; i < 400; ++i) burst.push_back(cc(2, 43, static_cast<uint8_t>(10 + i % 50)));
    check(access.rml_select_part(0) && access.rml_write_parameter("Resonance", 66), "editor edit during learning");
    rig.run(1, burst);
    rig.run(20);
    check(rig.value(0, "Resonance") == 66, "the edit lands while a burst is taken");
    // a second distinct value completes the gesture: channel 3, CC 43
    rig.run(1, {cc(2, 43, 10)});
    rig.run(3);
    access.rml_midi_learn_tick();
    const auto mapped = access.rml_midi_learn_overlay("Cutoff");
    check(mapped.look == NodalMidiLearnOverlay::Look::Bound && mapped.label == "CC 43", "the control shows what it learned");
    check(std::filesystem::exists(nodal_learn_default_file()), "the default file is written");
    NodalLearnPreset on_disk;
    check(nodal_learn_load_preset(nodal_learn_default_file(), on_disk) && on_disk.mappings.size() == 1 &&
              on_disk.mappings[0].param == "Cutoff" && on_disk.mappings[0].controller == 43 &&
              on_disk.mappings[0].channel == kNodalLearnAllChannels && on_disk.mappings[0].part == kNodalLearnAutoPart,
          "learned as any channel and any part");
    // and it works: now CC43 is cutoff, on the part of its channel
    rig.run(1, {cc(0, 43, 111)});
    rig.run(5);
    rig.run(40);
    check(near(rig.value(0, "Cutoff"), 111) && near(rig.device_value(0, "Cutoff").value_or(-9), 111) &&
              rig.device_value(0, "FilterEnvAmount") == before,
          "the learned mapping is in force, and the controller no longer reaches the device");
    // clear by right click
    check(access.rml_midi_learn_context_click("Cutoff"), "right click clears");
    access.rml_midi_learn_tick();
    check(access.rml_midi_learn_overlay("Cutoff").look == NodalMidiLearnOverlay::Look::Unbound, "unbound again");
    // learn again, cancel by right click on the listening control
    check(access.rml_midi_learn_click("Cutoff"), "learn again");
    access.rml_midi_learn_tick();
    check(access.rml_midi_learn_context_click("Cutoff"), "right click on the listening control");
    access.rml_midi_learn_tick();
    check(access.rml_midi_learn_overlay("Cutoff").look == NodalMidiLearnOverlay::Look::Unbound, "cancelled, still unmapped");
    // map once more for the state scenarios
    check(access.rml_midi_learn_click("Cutoff"), "learn for the state");
    rig.run(1, {cc(0, 44, 5)});
    rig.run(1, {cc(0, 44, 60)});
    rig.run(3);
    access.rml_midi_learn_tick();
    check(access.rml_midi_learn_overlay("Cutoff").label == "CC 44", "mapped to CC 44");
    // leaving the mode hides the overlays and ends any learning
    check(access.rml_midi_learn_click("Mix"), "start learning another");
    access.rml_set_midi_learn_mode(false);
    access.rml_midi_learn_tick();
    check(access.rml_midi_learn_overlay("Mix").look == NodalMidiLearnOverlay::Look::Hidden, "overlays hidden after exit");
    rig.run(1, {cc(0, 43, 2)});  // would be learning's, if it were still on; CC43 is no longer mapped
    rig.run(60);
    check(rig.device_value(0, "FilterEnvAmount") == 2, "an exited mode does not keep taking events");
    saved_state = rig.host->save_state();
    check(!saved_state.empty(), "state saved");
  }

  // A state saved by an instance that never used MIDI Learn carries no learn chunk.
  std::filesystem::remove_all(nodal_learn_folder(), ec);
  std::vector<uint8_t> old_state;
  {
    Rig fresh;
    fresh.run(100);
    old_state = fresh.host->save_state();
  }

  // A state brings its mappings back into an instance whose default file has none.
  std::filesystem::remove_all(nodal_learn_folder(), ec);
  {
    Rig rig;
    settle_channels(rig);
    rig.run(200);
    check(rig.host->load_state(saved_state), "state loaded");
    rig.run(50);
    rig.access->rml_set_midi_learn_mode(true);
    rig.access->rml_midi_learn_tick();
    check(rig.access->rml_midi_learn_overlay("Cutoff").label == "CC 44", "the state restored the mapping");
    rig.run(1, {cc(0, 44, 77)});
    rig.run(5);
    check(near(rig.value(0, "Cutoff"), 77), "and it works");
    // An old state, with no learn chunk, leaves what is in force alone.
    check(rig.host->load_state(old_state), "a state without the chunk loads");
    rig.run(20);
    rig.access->rml_midi_learn_tick();
    check(rig.access->rml_midi_learn_overlay("Cutoff").label == "CC 44", "and keeps the mappings");
  }

  std::printf("MIDI_LEARN %s\n", failures ? "FAIL" : "PASS");
  std::fflush(stdout);
  std::_Exit(failures ? 1 : 0);
}
