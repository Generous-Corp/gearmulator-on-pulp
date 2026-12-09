// MIDI-bank program changes into the Nodal CLAP with no editor, as a host sends
// them: bank select MSB/LSB and a program change on a channel. The probe never
// creates a GUI. It turns the main run loop between blocks, so the plug-in's own
// main-thread work (its patch manager) runs as it would in a host.
//
// The preset folder (PULP_NODAL_PRESET_DIR) must be a data source of the scratch
// patch database (TUS_DATA_FOLDER) with MIDI bank PULP_PM_MIDI_BANK assigned
// (nodal_pm_register_folder --midi-bank). For a bank with a data source, the
// channel's part must then hold the single with that program number from the
// folder; a bank without one is the device's own program change (control).
//
// Usage: nodal_clap_program_change_probe <CLAP executable>
//        nodal_clap_program_change_probe --write-fixture <folder>
//          a bank file of twelve singles, programs 0-11, each with its own oscillator settings

#include <clap/entry.h>
#include <clap/ext/state.h>
#include <clap/factory/plugin-factory.h>
#include <clap/process.h>

#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>

#include "n2xLib/n2xmiditypes.h"
#include "n2xLib/n2xstate.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;

void noop(const clap_host_t*) {}

struct Events {
  std::vector<clap_event_midi_t> midi;
};
uint32_t event_count(const clap_input_events_t* list) {
  return static_cast<uint32_t>(static_cast<const Events*>(list->ctx)->midi.size());
}
const clap_event_header_t* event_get(const clap_input_events_t* list, uint32_t index) {
  return &static_cast<const Events*>(list->ctx)->midi[index].header;
}
bool push_out(const clap_output_events_t*, const clap_event_header_t*) { return true; }

int64_t stream_write(const clap_ostream_t* stream, const void* buffer, uint64_t size) {
  auto* sink = static_cast<Bytes*>(stream->ctx);
  const auto* bytes = static_cast<const uint8_t*>(buffer);
  sink->insert(sink->end(), bytes, bytes + size);
  return static_cast<int64_t>(size);
}

// The device's multi dump inside a saved state: F0 33 <dev> 04 <type> <spec> ... F7, 715 bytes.
const uint8_t* find_multi(const Bytes& state) {
  for (std::size_t i = 0; i + 715 <= state.size(); ++i)
    if (state[i] == 0xf0 && state[i + 1] == 0x33 && state[i + 3] == 0x04 && state[i + 714] == 0xf7)
      return state.data() + i;
  return nullptr;
}

// The singles of the folder by their program number (header byte 5, which is
// also their position in the fixture's bank file).
std::vector<Bytes> singles(const std::filesystem::path& dir) {
  std::vector<Bytes> out(128);
  for (const auto& e : std::filesystem::recursive_directory_iterator(dir)) {
    if (!e.is_regular_file()) continue;
    std::ifstream in(e.path(), std::ios::binary);
    Bytes b{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    for (std::size_t i = 0; i < b.size();) {
      const auto s = std::find(b.begin() + static_cast<std::ptrdiff_t>(i), b.end(), uint8_t{0xf0});
      if (s == b.end()) break;
      const auto t = std::find(s, b.end(), uint8_t{0xf7});
      if (t == b.end()) break;
      Bytes d(s, t + 1);
      if (d.size() == 139 && d[5] < 128 && out[d[5]].empty()) out[d[5]] = d;
      i = static_cast<std::size_t>(t - b.begin()) + 1;
    }
  }
  return out;
}

int fail(const char* what) {
  std::fprintf(stderr, "CLAP_PROGRAM_CHANGE FAIL %s\n", what);
  return 1;
}

}  // namespace

// One bank file: the database numbers a file's patches by their position in it,
// and a MIDI bank's program N is the patch numbered N.
int write_fixture(const std::filesystem::path& dir) {
  std::filesystem::create_directories(dir);
  std::ofstream out(dir / "bank.syx", std::ios::binary);
  for (uint8_t program = 0; program < 12; ++program) {
    n2x::State::SingleDump single{};
    n2x::State::createDefaultSingle(single, program, n2x::SingleDumpBankA);
    n2x::State::changeSingleParameter(single, n2x::Sync, static_cast<uint8_t>(program / 4));
    n2x::State::changeSingleParameter(single, n2x::O1Waveform, static_cast<uint8_t>(program % 4));
    out.write(reinterpret_cast<const char*>(single.data()), n2x::g_singleDumpSize);
  }
  return out ? 0 : 1;
}

int main(int argc, char** argv) {
  if (argc == 3 && std::strcmp(argv[1], "--write-fixture") == 0) return write_fixture(argv[2]);
  if (argc != 2) return fail("usage: nodal_clap_program_change_probe <CLAP executable>");
  const char* presets = std::getenv("PULP_NODAL_PRESET_DIR");
  const char* bank_text = std::getenv("PULP_PM_MIDI_BANK");
  if (!presets || !bank_text || !std::getenv("TUS_DATA_FOLDER"))
    return fail("needs PULP_NODAL_PRESET_DIR, PULP_PM_MIDI_BANK and a scratch TUS_DATA_FOLDER");
  const auto bank = static_cast<uint32_t>(std::strtoul(bank_text, nullptr, 10));
  const auto files = singles(presets);

  void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!handle) return fail(dlerror());
  auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(handle, "clap_entry"));
  if (!entry || !entry->init(argv[1])) return fail("entry");
  auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  clap_host_t host{};
  host.clap_version = CLAP_VERSION;
  host.name = "Nodal program change probe";
  host.vendor = "Pulp Importer";
  host.version = "1";
  host.request_restart = noop;
  host.request_process = noop;
  host.request_callback = noop;
  const auto* descriptor = factory && factory->get_plugin_count(factory) == 1
                               ? factory->get_plugin_descriptor(factory, 0) : nullptr;
  auto* plugin = descriptor ? factory->create_plugin(factory, &host, descriptor->id) : nullptr;
  if (!plugin || !plugin->init(plugin)) return fail("plugin");
  constexpr uint32_t frames = 512;
  if (!plugin->activate(plugin, 44100.0, 1, frames) || !plugin->start_processing(plugin)) return fail("activate");
  auto* state = static_cast<const clap_plugin_state_t*>(plugin->get_extension(plugin, CLAP_EXT_STATE));
  if (!state) return fail("state extension");

  std::vector<float> l(frames), r(frames), l2(frames), r2(frames);
  float* ab[] = {l.data(), r.data()};
  float* cd[] = {l2.data(), r2.data()};
  clap_audio_buffer_t out[2]{};
  out[0].data32 = ab;
  out[0].channel_count = 2;
  out[1].data32 = cd;
  out[1].channel_count = 2;
  Events events;
  clap_input_events_t in_events{&events, event_count, event_get};
  clap_output_events_t out_events{nullptr, push_out};
  int64_t steady = 0;
  const auto block = [&] {
    clap_process_t p{};
    p.steady_time = steady;
    p.frames_count = frames;
    p.audio_outputs = out;
    p.audio_outputs_count = 2;
    p.in_events = &in_events;
    p.out_events = &out_events;
    plugin->process(plugin, &p);
    steady += frames;
    events.midi.clear();
  };
  // real-time pace; the main run loop turns between blocks (no editor anywhere)
  const auto run = [&](double seconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000));
    while (std::chrono::steady_clock::now() < until) {
      block();
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, frames / 44100.0, true);
    }
  };
  const auto midi = [&](uint8_t a, uint8_t b, uint8_t c) {
    clap_event_midi_t e{};
    e.header = {sizeof(e), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, CLAP_EVENT_IS_LIVE};
    e.data[0] = a;
    e.data[1] = b;
    e.data[2] = c;
    events.midi.push_back(e);
  };
  const auto part_holds = [&](unsigned part, const Bytes& single) {
    Bytes saved;
    clap_ostream_t os{&saved, stream_write};
    if (single.empty() || !state->save(plugin, &os)) return false;
    const auto* multi = find_multi(saved);
    return multi && std::equal(single.begin() + 6, single.end() - 1, multi + 6 + part * 132);
  };

  struct Case { const char* name; uint8_t channel; uint32_t bank; uint8_t program; bool loads; };
  const Case cases[] = {
      {"part_a", 0, bank, 3, true},
      {"part_b", 1, bank, 7, true},
      {"part_a_again", 0, bank, 5, true},
      {"unassigned_bank", 0, bank + 1, 2, false},
  };
  bool passed = true;
  // Sent in the first block, while the database is still loading: the router
  // holds it, and the patch manager loads it on the main thread once it can.
  {
    const auto& expected = files[9];
    if (expected.empty()) return fail("the preset folder lacks program 9");
    midi(0xb2, 0, (bank >> 7) & 0x7f);
    midi(0xb2, 32, bank & 0x7f);
    midi(0xc2, 9, 0);
    run(3.0);  // the patch manager loads the database on its own
    const bool holds = part_holds(2, expected);
    std::printf("CLAP_PROGRAM_CHANGE case=while_loading channel=2 bank=%u program=9 device_holds_file_patch=%d expected=1 ok=%d\n",
                bank, holds, holds);
    passed &= holds;
  }
  for (const auto& c : cases) {
    const auto& expected = files[c.program];
    if (expected.empty()) return fail("the preset folder lacks a single with that program number");
    const bool before = part_holds(c.channel, expected);
    midi(0xb0 | c.channel, 0, (c.bank >> 7) & 0x7f);
    midi(0xb0 | c.channel, 32, c.bank & 0x7f);
    midi(0xc0 | c.channel, c.program, 0);
    run(1.0);
    const bool holds = part_holds(c.channel, expected);
    const bool ok = !before && holds == c.loads;
    std::printf("CLAP_PROGRAM_CHANGE case=%s channel=%u bank=%u program=%u held_before=%d device_holds_file_patch=%d expected=%d ok=%d\n",
                c.name, c.channel, c.bank, c.program, before, holds, c.loads, ok);
    passed &= ok;
  }
  const bool b_kept = part_holds(1, files[7]);
  std::printf("CLAP_PROGRAM_CHANGE PASS=%d editor=none part_b_kept=%d\n", passed && b_kept, b_kept);
  plugin->stop_processing(plugin);
  plugin->deactivate(plugin);
  plugin->destroy(plugin);
  entry->deinit();
  dlclose(handle);
  return passed && b_kept ? 0 : 1;
}
