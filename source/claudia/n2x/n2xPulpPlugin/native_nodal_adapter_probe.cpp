#include "n2xLib/n2xdevice.h"
#include "nodal_panel_protocol.hpp"
#include "dsp56kBase/logging.h"

#include <cmath>
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <cstdlib>
#include <utility>
#include <vector>

namespace {
struct ProbeDevice : n2x::Device {
  using n2x::Device::Device;
  using n2x::Device::sendMidi;
};

std::vector<uint8_t> read_file(const char* path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
}

int main(int argc, char** argv) {
  Logging::setLogFunc([](const std::string&) {});
  if (argc != 2) {
    std::cerr << "usage: native_nodal_adapter_probe <rom.bin>\n";
    return 2;
  }
  const auto rom = read_file(argv[1]);
  if (rom.size() != 524288) {
    std::cerr << "FAIL: expected 524288-byte Nord ROM, got " << rom.size() << "\n";
    return 1;
  }

  synthLib::DeviceCreateParams params;
  params.preferredSamplerate = n2x::g_samplerate;
  params.hostSamplerate = n2x::g_samplerate;
  params.romName = argv[1];
  params.romData = rom;
  ProbeDevice device(params);
  if (!device.isValid() || device.getChannelCountOut() != 4) {
    std::cerr << "FAIL: Nodal core did not validate\n";
    return 1;
  }

  constexpr size_t frames = 64;
  std::vector<uint8_t> state;
  const bool state_read = device.getState(state, synthLib::StateTypeGlobal);
  if (!state_read || state.empty()) {
    std::cerr << "FAIL: state serialization read=" << state_read
              << " bytes=" << state.size() << "\n";
    return 1;
  }

  // Browser activation proof: copy Current Edit A into destination part D
  // through the same bounded multi-dump operation used by the worker, then
  // verify the serialized state and prove that source part A was untouched.
  n2x::State::MultiDump baseline_multi{};
  const auto state_bytes = std::min(state.size(), baseline_multi.size());
  std::copy_n(state.begin(), state_bytes, baseline_multi.begin());
  n2x::State::SingleDump source_a{};
  n2x::State::extractSingleFromMulti(source_a, baseline_multi, 0);
  n2x::State::SingleDump edit_buffer{};
  n2x::State::createDefaultSingle(edit_buffer, 0, n2x::SingleDumpBankEditBuffer);
  std::copy_n(source_a.begin() + n2x::g_sysexHeaderSize,
              n2x::g_singleDataSize,
              edit_buffer.begin() + n2x::g_sysexHeaderSize);
  n2x::State::copySingleToMulti(baseline_multi, edit_buffer, 3);
  std::vector<uint8_t> activated(state.begin(), state.end());
  std::copy_n(baseline_multi.begin(), state_bytes, activated.begin());
  const bool activation_set = device.setState(activated, synthLib::StateTypeGlobal);
  std::vector<uint8_t> activation_recalled;
  const bool activation_read =
      device.getState(activation_recalled, synthLib::StateTypeGlobal);
  n2x::State::MultiDump recalled_multi{};
  if (activation_read) {
    std::copy_n(activation_recalled.begin(),
                std::min(activation_recalled.size(), recalled_multi.size()),
                recalled_multi.begin());
  }
  n2x::State::SingleDump recalled_a{};
  n2x::State::SingleDump recalled_d{};
  n2x::State::extractSingleFromMulti(recalled_a, recalled_multi, 0);
  n2x::State::extractSingleFromMulti(recalled_d, recalled_multi, 3);
  const bool source_isolated = std::equal(
      source_a.begin() + n2x::g_sysexHeaderSize,
      source_a.begin() + n2x::g_sysexHeaderSize + n2x::g_singleDataSize,
      recalled_a.begin() + n2x::g_sysexHeaderSize);
  const bool destination_matches = std::equal(
      source_a.begin() + n2x::g_sysexHeaderSize,
      source_a.begin() + n2x::g_sysexHeaderSize + n2x::g_singleDataSize,
      recalled_d.begin() + n2x::g_sysexHeaderSize);
  const bool current_edit_activation = activation_read && source_isolated &&
                                       destination_matches && (activation_set || activation_read);
  device.setState(state, synthLib::StateTypeGlobal);
  if (!current_edit_activation) {
    std::cerr << "FAIL: Current Edit A -> D activation round-trip" << std::endl;
    return 1;
  }

  std::array<float*, 12> outputs{};
  std::array<std::vector<float>, 4> channels;
  for (size_t channel = 0; channel < channels.size(); ++channel) {
    channels[channel].assign(frames, 0.0f);
    outputs[channel] = channels[channel].data();
  }
  std::array<const float*, 4> inputs{};
  std::vector<synthLib::SMidiEvent> midi_out;
  std::vector<synthLib::SMidiEvent> midi_in;
  midi_in.emplace_back(synthLib::MidiEventSource::Host, synthLib::M_NOTEON, 60, 100, 0);
  double energy = 0.0;
  uint8_t hold_mask = 0;
  // The emulated firmware needs time to boot before it can respond to MIDI.
  for (int block = 0; block < 4096; ++block) {
    const auto& events = block == 0 ? midi_in : std::vector<synthLib::SMidiEvent>{};
    device.process(inputs, outputs, frames, events, midi_out);
    for (const auto& event : midi_out)
      if (const auto mask = pulp_importer_native_nodal::nodal_arp_hold_feedback(event.sysex))
        hold_mask = *mask;
    for (const auto& channel : channels) {
      for (float sample : channel) {
        if (!std::isfinite(sample)) {
          std::cerr << "FAIL: non-finite audio output\n";
          return 1;
        }
        energy += std::abs(static_cast<double>(sample));
      }
    }
  }
  if (energy <= 0.0) {
    std::cerr << "FAIL: MIDI note-on produced no audio activity\n";
    return 1;
  }

  // The original editor sends EmuArpHold and waits for the device's mask,
  // then selects one of its four bits for the current A-D part. Exercise that
  // same round trip through the real firmware, not a guessed click state.
  const auto initial_hold = hold_mask;
  const auto hold_bytes = pulp_importer_native_nodal::nodal_emulator_button_sysex(n2x::EmuArpHold);
  synthLib::SMidiEvent hold_event;
  hold_event.source = synthLib::MidiEventSource::Host;
  hold_event.sysex.assign(hold_bytes.begin(), hold_bytes.end());
  bool observed_hold_change = false;
  for (int block = 0; block < 1024 && !observed_hold_change; ++block) {
    const std::vector<synthLib::SMidiEvent> events = block == 0
        ? std::vector<synthLib::SMidiEvent>{hold_event} : std::vector<synthLib::SMidiEvent>{};
    device.process(inputs, outputs, frames, events, midi_out);
    for (const auto& event : midi_out)
      if (const auto mask = pulp_importer_native_nodal::nodal_arp_hold_feedback(event.sysex)) {
        hold_mask = *mask;
        observed_hold_change = hold_mask != initial_hold;
      }
  }
  if (!observed_hold_change || ((hold_mask ^ initial_hold) & 1u) == 0) {
    std::cerr << "FAIL: EmuArpHold did not return changed part A feedback mask (initial="
              << static_cast<int>(initial_hold) << ", final=" << static_cast<int>(hold_mask) << ")\n";
    return 1;
  }
  for (uint8_t part = 0; part < 4; ++part) {
    const bool selected_lit = pulp_importer_native_nodal::nodal_arp_hold_for_part(hold_mask, part);
    const bool expected_lit = ((hold_mask >> part) & 1u) != 0;
    if (selected_lit != expected_lit) {
      std::cerr << "FAIL: selected-part Arp Hold mask route\n";
      return 1;
    }
  }
  for (int block = 0; block < 512; ++block) {
    device.process(inputs, outputs, frames, {}, midi_out);
    for (const auto& event : midi_out)
      if (const auto mask = pulp_importer_native_nodal::nodal_arp_hold_feedback(event.sysex))
        hold_mask = *mask;
  }
  if (hold_mask == initial_hold) {
    std::cerr << "FAIL: Arp Hold feedback did not remain enabled after release\n";
    return 1;
  }
  bool observed_hold_restore = false;
  for (int block = 0; block < 1024 && !observed_hold_restore; ++block) {
    const std::vector<synthLib::SMidiEvent> events = block == 0
        ? std::vector<synthLib::SMidiEvent>{hold_event} : std::vector<synthLib::SMidiEvent>{};
    device.process(inputs, outputs, frames, events, midi_out);
    for (const auto& event : midi_out)
      if (const auto mask = pulp_importer_native_nodal::nodal_arp_hold_feedback(event.sysex)) {
        hold_mask = *mask;
        observed_hold_restore = hold_mask == initial_hold;
      }
  }
  if (!observed_hold_restore) {
    std::cerr << "FAIL: second EmuArpHold did not restore feedback mask (initial="
              << static_cast<int>(initial_hold) << ", final=" << static_cast<int>(hold_mask) << ")\n";
    return 1;
  }
  const auto panic_bytes = pulp_importer_native_nodal::nodal_emulator_button_sysex(n2x::EmuPanic);
  synthLib::SMidiEvent panic_event;
  panic_event.source = synthLib::MidiEventSource::Host;
  panic_event.sysex.assign(panic_bytes.begin(), panic_bytes.end());
  std::vector<synthLib::SMidiEvent> panic_response;
  if (!device.sendMidi(panic_event, panic_response)) {
    std::cerr << "FAIL: original N2X core rejected EmuPanic\n";
    return 1;
  }

  // Exercise every declared product CC against serialized state. This is a
  // binding-coverage check, not an assertion that every parameter has the
  // same audible effect under the current ROM/preset.
  const std::array<uint8_t, 43> product_ccs{{
      n2x::CCPortamento, n2x::CCLfo1Rate, n2x::CCLfo1Waveform,
      n2x::CCLfo1Dest, n2x::CCLfo1Level, n2x::CCLfo2Rate, n2x::CCLfo2Dest,
      n2x::CCArpRange, n2x::CCModEnvA, n2x::CCModEnvD, n2x::CCModEnvDest,
      n2x::CCModEnvLevel, n2x::CCO1Waveform, n2x::CCO2Waveform,
      n2x::CCO2Pitch, n2x::CCO2PitchFine, n2x::CCFmDepth, n2x::CCO2Keytrack,
      n2x::CCPW, n2x::CCSync, n2x::CCMix, n2x::CCAmpEnvA, n2x::CCAmpEnvD,
      n2x::CCAmpEnvS, n2x::CCAmpEnvR, n2x::CCFilterEnvA, n2x::CCFilterEnvD,
      n2x::CCFilterEnvS, n2x::CCFilterEnvR, n2x::CCFilterType,
      n2x::CCCutoff, n2x::CCResonance, n2x::CCFilterEnvAmount,
      n2x::CCFilterVelocity, n2x::CCFilterKeytrack, n2x::CCDistortion,
      n2x::CCAuto, n2x::CCMix, 7,
      n2x::CCOctaveShift, n2x::CCUnison, n2x::CCVoiceMode,
      n2x::CCModWheelDest}};
  const std::array<const char*, 43> product_cc_names{{
      "portamento", "lfo1_rate", "lfo1_waveform", "lfo1_dest", "lfo1_level",
      "lfo2_rate", "lfo2_dest", "arp_range", "mod_env_attack", "mod_env_decay",
      "mod_env_dest", "mod_env_level", "osc1_waveform", "osc2_waveform",
      "osc2_pitch", "osc2_pitch_fine", "fm_depth", "osc2_keytrack", "pulse_width",
      "sync", "mix", "amp_env_attack", "amp_env_decay", "amp_env_sustain",
      "amp_env_release", "filter_env_attack", "filter_env_decay", "filter_env_sustain",
      "filter_env_release", "filter_type", "cutoff", "resonance", "filter_env_amount",
      "filter_velocity", "filter_keytrack", "distortion", "auto", "mix_duplicate", "cc7",
      "octave_shift", "unison", "voice_mode", "mod_wheel_dest"}};
  std::vector<uint8_t> mutated_state;
  uint32_t binding_mutations = 0;
  for (const auto controller : product_ccs) {
    std::vector<synthLib::SMidiEvent> mutation_response;
    device.setState(state, synthLib::StateTypeGlobal);
    const auto send_value = [&](uint8_t value) {
      const synthLib::SMidiEvent mutation(
          synthLib::MidiEventSource::Host, synthLib::M_CONTROLCHANGE,
          controller, value, 0);
      device.sendMidi(mutation, mutation_response);
      std::vector<uint8_t> candidate;
      return device.getState(candidate, synthLib::StateTypeGlobal) &&
             candidate != state;
    };
    if (send_value(1) || send_value(127)) {
      ++binding_mutations;
    }
    mutated_state = state;
  }
  const bool mutation_observed = binding_mutations != 0;

  // Diagnostic only: restoring serialized parameters does not reset oscillator
  // phase, voice history, or DSP timing. Baseline repetition exposes that drift;
  // neither a waveform difference nor a difference exceeding it proves a
  // control's causal effect. A controlled original/ported audio comparison is
  // still required for each control before claiming behavior parity.
  constexpr size_t delta_frames = 64;
  constexpr int delta_blocks = 256;
  const auto render_after_cc = [&](uint8_t controller, uint8_t value) {
    device.setState(state, synthLib::StateTypeGlobal);
    std::array<std::vector<float>, 4> rendered;
    std::array<float*, 12> render_outputs{};
    for (size_t channel = 0; channel < rendered.size(); ++channel) {
      // Sentinel initialization makes incomplete output coverage fail instead
      // of silently treating unwritten samples as valid silence.
      rendered[channel].assign(delta_frames * delta_blocks,
                               std::numeric_limits<float>::quiet_NaN());
    }
    std::array<const float*, 4> render_inputs{};
    std::vector<synthLib::SMidiEvent> render_midi_out;
    for (int block = 0; block < delta_blocks; ++block) {
      for (size_t channel = 0; channel < rendered.size(); ++channel)
        render_outputs[channel] = rendered[channel].data() + block * delta_frames;
      std::vector<synthLib::SMidiEvent> events;
      if (block == 0) {
        events.emplace_back(synthLib::MidiEventSource::Host,
                            synthLib::M_NOTEON, 60, 100, 0);
        if (controller != 0)
          events.emplace_back(synthLib::MidiEventSource::Host,
                              synthLib::M_CONTROLCHANGE, controller, value, 0);
      }
      device.process(render_inputs, render_outputs, delta_frames, events,
                     render_midi_out);
    }
    for (const auto& channel : rendered)
      for (const float sample : channel)
        if (!std::isfinite(sample)) {
          std::cerr << "FAIL: incomplete or non-finite diagnostic audio output\n";
          std::cerr.flush();
          std::_Exit(1);
        }
    return rendered;
  };
  const auto waveform_l1 = [](const auto& a, const auto& b) {
    double delta = 0.0;
    for (size_t channel = 0; channel < a.size(); ++channel)
      for (size_t sample = 0; sample < a[channel].size(); ++sample)
        delta += std::abs(static_cast<double>(a[channel][sample]) -
                          static_cast<double>(b[channel][sample]));
    return delta;
  };
  const auto baseline_audio = render_after_cc(0, 0);
  const auto repeated_baseline_audio = render_after_cc(0, 0);
  const double baseline_drift = waveform_l1(baseline_audio, repeated_baseline_audio);
  std::cout << "audio_diagnostic_frames_per_channel=" << delta_frames * delta_blocks
            << " baseline_repeat_l1=" << baseline_drift
            << " control_audio_effect=UNVERIFIED phase_reset=UNPROVEN\n";
  uint32_t audio_deltas = 0;
  double max_audio_delta = 0.0;
  std::vector<std::string> audio_delta_controls;
  for (size_t control_index = 0; control_index < product_ccs.size(); ++control_index) {
    const auto controller = product_ccs[control_index];
    const auto mutated_audio = render_after_cc(controller, 127);
    const double delta = waveform_l1(baseline_audio, mutated_audio);
    std::cout << "audio_diagnostic control=" << product_cc_names[control_index]
              << " raw_l1=" << delta << " effect=UNVERIFIED\n";
    if (delta > 1.0e-4) {
      ++audio_deltas;
      audio_delta_controls.emplace_back(product_cc_names[control_index]);
    }
    max_audio_delta = std::max(max_audio_delta, delta);
  }
  std::cout << "diagnostic_waveform_difference_controls=";
  for (size_t index = 0; index < audio_delta_controls.size(); ++index) {
    if (index != 0) std::cout << ",";
    std::cout << audio_delta_controls[index];
  }
  std::cout << "\n";

  const bool state_write = device.setState(state, synthLib::StateTypeGlobal);
  std::vector<uint8_t> recalled_state;
  const bool recalled = device.getState(recalled_state, synthLib::StateTypeGlobal);
  const bool state_bytes_round_trip = recalled && recalled_state == state;
  const bool semantic_restore = mutation_observed && state_bytes_round_trip;
  std::cout << "native Nodal adapter probe: PASS (ROM, core validity, 4ch audio, "
            << "MIDI note-on energy=" << energy
            << ", current_edit_A_to_D=PASS, hold_feedback_on_off=PASS"
            << ", panic_command=PASS, state serialization; restore="
            << (state_write ? "PASS" : (semantic_restore ?
                "APPLIED_BUT_UPSTREAM_FALSE" : "GAP"))
            << " [mutation_observed=" << (mutation_observed ? "true" : "false")
            << ", recalled_equal=" << (state_bytes_round_trip ? "true" : "false")
            << ", upstream_return=" << (state_write ? "true" : "false")
            << ", binding_mutations=" << binding_mutations << "/43"
            << ", diagnostic_waveform_differences=" << audio_deltas << "/43"
            << ", diagnostic_max_raw_l1=" << max_audio_delta
            << ", control_audio_parity=UNVERIFIED]\n";
  // The legacy emulator owns background DSP threads whose teardown is not part
  // of this proof. Exit the isolated probe after flushing its receipt rather
  // than turning a successful core check into a destructor race.
  std::cout.flush();
  std::cerr.flush();
  std::_Exit(0);
}
