// Isolated original-core / installed-CLAP MasterVolume capture.
// The Python driver evaluates RMS energy, never phase-sensitive sample deltas.
#include "n2xLib/n2xdevice.h"
#include "dsp56kBase/logging.h"
#include <clap/entry.h>
#include <clap/factory/plugin-factory.h>
#include <clap/ext/params.h>
#include <clap/process.h>
#include <dlfcn.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

namespace {
constexpr unsigned frames = 64, rate = 98304, blocks_per_second = rate / frames;
void fail(const char* text) { std::cerr << text << std::endl; std::_Exit(1); }
void noop(const clap_host_t*) {}
uint32_t count(const clap_input_events_t* e) { return e->ctx ? 1 : 0; }
const clap_event_header_t* get(const clap_input_events_t* e, uint32_t i) {
  return i == 0 ? static_cast<const clap_event_header_t*>(e->ctx) : nullptr;
}
std::vector<uint8_t> patch() {
  n2x::State::SingleDump dump{};
  n2x::State::createDefaultSingle(dump, 0);
  // Original factory initialization, narrowed to one unmodulated oscillator.
  for (const auto [param, value] : std::array<std::pair<n2x::SingleParam, uint8_t>, 8>{{
      {n2x::Mix, 0}, {n2x::Cutoff, 127}, {n2x::Resonance, 0},
      {n2x::AmpEnvS, 127}, {n2x::AmpEnvD, 0}, {n2x::Lfo1Level, 0},
      {n2x::ModEnvLevel, 0}, {n2x::OctaveShift, 2}}})
    n2x::State::changeSingleParameter(dump, param, value);
  return {dump.begin(), dump.end()};
}
void append(std::vector<float>& out, const std::array<std::array<float, frames>, 4>& audio) {
  for (auto x : audio[0]) {
    if (!std::isfinite(x)) fail("nonfinite capture");
    out.push_back(x);
  }
}
}
int main(int argc, char** argv) {
  if (argc != 3) fail("usage: probe core|CLAP-executable output.f32");
  constexpr int note = 60;
  const auto dump = patch();
  std::vector<float> capture;
  std::array<std::array<float, frames>, 4> audio{};
  if (std::strcmp(argv[1], "core") == 0) {
    const char* rom_path = std::getenv("PULP_NODAL_ROM");
    if (!rom_path) fail("PULP_NODAL_ROM required");
    std::ifstream input(rom_path, std::ios::binary);
    synthLib::DeviceCreateParams params;
    params.romData = {std::istreambuf_iterator<char>(input), {}};
    params.romName = rom_path;
    params.preferredSamplerate = rate; params.hostSamplerate = rate;
    Logging::setLogFunc([](const std::string&) {});
    n2x::Device device(params);
    if (!device.isValid()) fail("core invalid");
    std::array<const float*, 4> inputs{};
    std::array<float*, 12> outputs{};
    for (unsigned c = 0; c < 4; ++c) outputs[c] = audio[c].data();
    for (unsigned b = 0; b < 9 * blocks_per_second; ++b) {
      std::vector<synthLib::SMidiEvent> events, returned;
      if (b == 0) {
        synthLib::SMidiEvent e(synthLib::MidiEventSource::Host); e.sysex = dump; events.push_back(e);
      }
      if (b == blocks_per_second / 2 || b == 3 * blocks_per_second ||
          b == 5 * blocks_per_second || b == 7 * blocks_per_second) {
        synthLib::SMidiEvent event(synthLib::MidiEventSource::Host);
        event.sysex = n2x::State::createKnobSysex(n2x::KnobType::MasterVol,
            b == 5 * blocks_per_second ? 0 : 255);
        events.push_back(std::move(event));
      }
      if (b == blocks_per_second)
        events.emplace_back(synthLib::MidiEventSource::Host, synthLib::M_NOTEON, note, 100, 0);
      device.process(inputs, outputs, frames, events, returned);
      if (b / blocks_per_second >= 2 && (b / blocks_per_second) % 2 == 0) append(capture, audio);
    }
    // Legacy emulator teardown is isolated by process exit after output.
    std::ofstream output(argv[2], std::ios::binary);
    output.write(reinterpret_cast<const char*>(capture.data()), capture.size() * sizeof(float));
    output.close(); if (!output) fail("capture write failed");
    std::_Exit(0);
  }
  void* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!library) fail(dlerror());
  auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(library, "clap_entry"));
  if (!entry || !entry->init(argv[1])) fail("CLAP entry failed");
  auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  if (!factory || factory->get_plugin_count(factory) != 1) fail("CLAP factory invalid");
  clap_host_t host{}; host.clap_version = CLAP_VERSION; host.name = "MasterVolume audio gate";
  host.vendor = "Pulp"; host.version = "1"; host.request_restart = noop;
  host.request_process = noop; host.request_callback = noop;
  auto* plugin = factory->create_plugin(factory, &host, factory->get_plugin_descriptor(factory, 0)->id);
  if (!plugin || !plugin->init(plugin)) fail("CLAP init failed");
  auto* parameters = static_cast<const clap_plugin_params_t*>(plugin->get_extension(plugin, CLAP_EXT_PARAMS));
  clap_id master_id = CLAP_INVALID_ID;
  if (parameters) for (unsigned i = 0; i < parameters->count(plugin); ++i) {
    clap_param_info_t info{};
    if (parameters->get_info(plugin, i, &info) && std::strcmp(info.name, "master_volume") == 0)
      master_id = info.id;
  }
  if (master_id == CLAP_INVALID_ID) fail("master parameter missing");
  if (!plugin->activate(plugin, rate, frames, frames) || !plugin->start_processing(plugin)) fail("CLAP activate failed");
  float* ab[]{audio[0].data(), audio[1].data()}, *cd[]{audio[2].data(), audio[3].data()};
  clap_audio_buffer_t buses[2]{};
  buses[0].data32 = ab; buses[1].data32 = cd;
  buses[0].channel_count = buses[1].channel_count = 2;
  clap_event_midi_sysex_t sysex{};
  sysex.header = {sizeof(sysex), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI_SYSEX, 0};
  sysex.buffer = dump.data(); sysex.size = dump.size();
  clap_event_param_value_t change{};
  change.header = {sizeof(change), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
  change.param_id = master_id; change.value = 255;
  change.note_id = -1; change.port_index = -1; change.channel = -1; change.key = -1;
  clap_event_midi_t midi{};
  midi.header = {sizeof(midi), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
  midi.data[0] = 0x90; midi.data[1] = note; midi.data[2] = 100;
  for (unsigned b = 0; b < 9 * blocks_per_second; ++b) {
    clap_input_events_t events{nullptr, count, get};
    if (b == 0) events.ctx = &sysex.header;
    if (b == blocks_per_second / 2 || b == 3 * blocks_per_second ||
        b == 5 * blocks_per_second || b == 7 * blocks_per_second) {
      change.value = b == 5 * blocks_per_second ? 0 : 255;
      events.ctx = &change.header;
    }
    if (b == blocks_per_second) events.ctx = &midi.header;
    for (auto& channel : audio) channel.fill(0);
    clap_process_t process{};
    process.steady_time = b * frames; process.frames_count = frames;
    process.audio_outputs = buses; process.audio_outputs_count = 2; process.in_events = &events;
    if (plugin->process(plugin, &process) == CLAP_PROCESS_ERROR) fail("CLAP process failed");
    // Bounded worker scheduling allowance: this is not a realtime benchmark.
    std::this_thread::sleep_for(std::chrono::microseconds(1000));
    if (b / blocks_per_second >= 2 && (b / blocks_per_second) % 2 == 0) append(capture, audio);
  }
  plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin);
  entry->deinit(); dlclose(library);
  std::ofstream output(argv[2], std::ios::binary);
  output.write(reinterpret_cast<const char*>(capture.data()), capture.size() * sizeof(float));
  output.close(); if (!output) fail("capture write failed");
}
