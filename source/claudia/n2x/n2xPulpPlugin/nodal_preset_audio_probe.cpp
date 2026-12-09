// Isolated real Rml host-access actions -> processor -> audio proof.
// Deliberately no GUI or realtime-performance claim.
#include "dsp56kBase/logging.h"
#include "n2xLib/n2xdevice.h"
#include "nodal_midi_state.hpp"
#include "nodal_preset_catalog.hpp"
#include "nodal_rml_host_access.hpp"
#include "nodal_ui_manifest.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <pulp/format/headless.hpp>
#include <thread>
namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
}
using namespace pulp_importer_native_nodal;
namespace {
constexpr unsigned rate = 98304, frames = 64, second = rate / frames;
constexpr std::array<unsigned, 8> pattern{0, 0, 1, 0, 1, 0, 1, 0};
void fail(const char *text) {
  std::cerr << text << std::endl;
  std::_Exit(1);
}
std::vector<uint8_t> patch(unsigned octave) {
  n2x::State::SingleDump dump{};
  n2x::State::createDefaultSingle(dump, 0);
  for (const auto [parameter, value] :
       std::array<std::pair<n2x::SingleParam, uint8_t>, 8>{
           {{n2x::Mix, 0},
            {n2x::Cutoff, 127},
            {n2x::Resonance, 0},
            {n2x::AmpEnvS, 127},
            {n2x::AmpEnvD, 0},
            {n2x::Lfo1Level, 0},
            {n2x::ModEnvLevel, 0},
            {n2x::OctaveShift, static_cast<uint8_t>(octave)}}})
    n2x::State::changeSingleParameter(dump, parameter, value);
  return {dump.begin(), dump.end()};
}
void write(const std::filesystem::path &file, const void *bytes,
           std::size_t size) {
  std::ofstream output(file, std::ios::binary);
  output.write(static_cast<const char *>(bytes), size);
  output.close();
  if (!output)
    fail("write failed");
}
} // namespace
int main(int argc, char **argv) {
  if (argc < 4)
    fail("usage: preset_probe core|product fixture-directory capture.f32 "
         "[options]");
  bool warmup = false, reprepare = false;
  int preinit_octave = -1;
  for (int i = 4; i < argc; ++i) {
    const std::string_view option(argv[i]);
    if (option == "--warmup")
      warmup = true;
    else if (option == "--reprepare")
      reprepare = true;
    else if (option == "--preinit-octave" && i + 1 < argc)
      preinit_octave = std::atoi(argv[++i]);
    else
      fail("unknown option");
  }
  if (preinit_octave != -1 && preinit_octave != 2 && preinit_octave != 3)
    fail("invalid initial octave");
  if (preinit_octave != -1 && warmup)
    fail("preinit test must remain cold");
  const char *rom = std::getenv("PULP_NODAL_ROM");
  if (!rom)
    fail("private ROM required");
  const bool multi_original = std::string_view(argv[1]) == "core_multi";
  const bool original = std::string_view(argv[1]) == "core" || multi_original;
  if (!original && std::string_view(argv[1]) != "product")
    fail("unknown mode");
  const std::filesystem::path directory(argv[2]);
  std::filesystem::create_directories(directory);
  const std::array dumps{patch(2), patch(3)};
  write(directory / "A-low.syx", dumps[0].data(), dumps[0].size());
  write(directory / "B-high.syx", dumps[1].data(), dumps[1].size());
  setenv("PULP_NODAL_PRESET_DIR", directory.c_str(), 1);
  std::array<std::array<float, frames>, 4> storage{};
  std::array<float *, 12> channels{};
  for (unsigned i = 0; i < 4; ++i)
    channels[i] = storage[i].data();
  std::array<const float *, 4> inputs{};
  std::vector<float> capture;
  std::unique_ptr<n2x::Device> device;
  std::unique_ptr<pulp::format::HeadlessHost> host;
  NodalRmlHostAccess *access = nullptr;
  std::array<uint32_t, 2> rows{};
  Logging::setLogFunc([](const std::string &) {});
  if (original) {
    std::ifstream input(rom, std::ios::binary);
    synthLib::DeviceCreateParams params;
    params.romData = {std::istreambuf_iterator<char>(input), {}};
    params.romName = rom;
    params.preferredSamplerate = rate;
    params.hostSamplerate = rate;
    device = std::make_unique<n2x::Device>(params);
    if (!device->isValid())
      fail("original core invalid");
    const auto master =
        n2x::State::createKnobSysex(n2x::KnobType::MasterVol, 255);
    device->setState(std::vector<uint8_t>(master.begin(), master.end()),
                     synthLib::StateTypeGlobal);
  } else {
    host =
        std::make_unique<pulp::format::HeadlessHost>(create_native_nodal_proof);
    if (preinit_octave != -1)
      for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i)
        if (std::string_view(kNodalUiManifest[i].id) == "octave_shift")
          host->state().set_value(static_cast<pulp::state::ParamID>(100 + i),
                                  preinit_octave);
    host->prepare(rate, frames, 0, 4);
    access = dynamic_cast<NodalRmlHostAccess *>(host->processor());
    if (!access || !access->rml_select_part(0))
      fail("Rml host access unavailable");
    const auto catalog = access->rml_browser_catalog();
    unsigned found = 0;
    for (const auto &row : catalog.rows) {
      if (row.name == "A-low") {
        rows[0] = row.row;
        ++found;
      }
      if (row.name == "B-high") {
        rows[1] = row.row;
        ++found;
      }
    }
    if (found != 2 || rows[0] < 5 || rows[1] != rows[0] + 1)
      fail("controlled catalog not exact adjacent A/B");
  }
  // Hosts normally process before opening their editor. Keep cold recall as
  // the default diagnostic and make settled-host proof an explicit mode.
  if (warmup)
    for (unsigned block = 0; block < second; ++block) {
      if (device) {
        std::vector<synthLib::SMidiEvent> events, returned;
        if (block == 0)
          if (const auto *mode = std::getenv("NODAL_CORE_WARM_CC")) {
            const std::string_view group(mode);
            if (group == "raw" || group == "wrapped") {
              synthLib::SMidiEvent event(synthLib::MidiEventSource::Editor,
                                         synthLib::M_CONTROLCHANGE, 19, 10, 0);
              if (group == "wrapped")
                n2x::State::createPartCC(0, event);
              events.push_back(std::move(event));
            } else {
              for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i) {
                const auto &spec = kNodalUiManifest[i];
                if (spec.single_param >= 25 ||
                    std::string_view(spec.id) == "filter_type")
                  continue;
                if (group == "low" && i >= kNodalUiManifest.size() / 2)
                  continue;
                if (group == "high" && i < kNodalUiManifest.size() / 2)
                  continue;
                synthLib::SMidiEvent event(
                    synthLib::MidiEventSource::Editor,
                    synthLib::M_CONTROLCHANGE, spec.cc,
                    static_cast<uint8_t>(spec.default_value), 0);
                n2x::State::createPartCC(0, event);
                events.push_back(std::move(event));
              }
              if (group != "low") {
                synthLib::SMidiEvent event(synthLib::MidiEventSource::Editor,
                                           synthLib::M_CONTROLCHANGE, 35, 0, 0);
                n2x::State::createPartCC(0, event);
                events.push_back(std::move(event));
              }
            }
          }
        device->process(inputs, channels, frames, events, returned);
      } else {
        pulp::audio::BufferView<float> output(channels.data(), 4, frames);
        pulp::audio::BufferView<const float> input(nullptr, 0, frames);
        pulp::midi::MidiBuffer midi, returned;
        host->process(output, input, midi, returned);
        std::this_thread::sleep_for(std::chrono::microseconds(1000));
      }
    }
  if (reprepare && host) {
    host->processor()->release();
    host->prepare(rate, frames, 0, 4);
  }
  for (unsigned phase = 0; phase < pattern.size(); ++phase) {
    if (access) {
      const bool accepted =
          phase >= 6   ? (access->rml_write_parameter("OctaveShift",
                                                      pattern[phase] + 2) &&
                          access->rml_write_parameter("PerfUnisonDetune",
                                                      phase == 6 ? 4 : 0))
          : phase == 2 ? access->rml_step_preset(true)
          : phase == 3
              ? access->rml_step_preset(false)
              : access->rml_select_row(
                    rows[phase == 0 && preinit_octave == 2 ? 1
                                                           : pattern[phase]],
                    true);
      if (!accepted)
        fail("preset action rejected");
    }
    for (unsigned block = 0; block < 3 * second; ++block) {
      for (auto &channel : storage)
        channel.fill(0);
      if (device) {
        std::vector<synthLib::SMidiEvent> events, returned;
        if (block == 0) {
          synthLib::SMidiEvent dump(synthLib::MidiEventSource::Host);
          dump.sysex =
              dumps[phase == 0 && preinit_octave != -1 ? preinit_octave - 2
                                                       : pattern[phase]];
          if (multi_original) {
            std::vector<uint8_t> state;
            device->getState(state, synthLib::StateTypeGlobal);
            n2x::State::MultiDump multi{};
            const auto count = std::min(state.size(), multi.size());
            std::copy_n(state.begin(), count, multi.begin());
            nodal_apply_preset_to_multi(multi, dump.sysex, 0);
            nodal_apply_program_channel_policy(multi, 0);
            std::copy_n(multi.begin(), count, state.begin());
            device->setState(state, synthLib::StateTypeGlobal);
          } else
            events.push_back(std::move(dump));
          events.emplace_back(synthLib::MidiEventSource::Host,
                              synthLib::M_NOTEOFF, 69, 0, 0);
        }
        if (block == second)
          events.emplace_back(synthLib::MidiEventSource::Host,
                              synthLib::M_NOTEON, 69, 100, 0);
        device->process(inputs, channels, frames, events, returned);
      } else {
        pulp::audio::BufferView<float> output(channels.data(), 4, frames);
        pulp::audio::BufferView<const float> input(nullptr, 0, frames);
        pulp::midi::MidiBuffer midi, returned;
        if (block == 0)
          midi.add(pulp::midi::MidiEvent::note_off(0, 69, 0));
        if (block == second)
          midi.add(pulp::midi::MidiEvent::note_on(0, 69, 100));
        host->process(output, input, midi, returned);
        std::this_thread::sleep_for(std::chrono::microseconds(1000));
      }
      if (block >= 2 * second)
        for (float value : storage[0]) {
          if (!std::isfinite(value))
            fail("nonfinite audio");
          capture.push_back(value);
        }
    }
    if (access) {
      const auto serialized = host->processor()->serialize_plugin_state();
      const auto decoded = nodal_decode_midi_state(serialized);
      n2x::State::MultiDump multi{};
      n2x::State::SingleDump single{};
      if (decoded.error != NodalMidiStateError::None ||
          decoded.dsp.size() < n2x::g_multiDumpSize) {
        std::cerr << "diagnostic state total=" << serialized.size()
                  << " decoded=" << decoded.dsp.size()
                  << " expected=" << multi.size()
                  << " error=" << int(decoded.error) << std::endl;
        fail("state diagnostics unavailable");
      }
      std::copy_n(decoded.dsp.begin(),
                  std::min(decoded.dsp.size(), multi.size()), multi.begin());
      n2x::State::extractSingleFromMulti(single, multi, 0);
      std::cout << "phase " << phase
                << " label=" << access->rml_display_state().patch_name
                << " state_octave="
                << unsigned(
                       n2x::State::getSingleParam(single, n2x::OctaveShift, 0))
                << " state_mix="
                << unsigned(n2x::State::getSingleParam(single, n2x::Mix, 0))
                << std::endl;
    }
    std::cout << "completed phase " << phase << std::endl;
  }
  write(argv[3], capture.data(), capture.size() * sizeof(float));
  // Legacy core teardown is isolated; child exits after flushing its evidence.
  std::_Exit(0);
}
