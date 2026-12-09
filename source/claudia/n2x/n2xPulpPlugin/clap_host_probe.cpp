#include "nodal_host_surface.hpp"
#include <clap/entry.h>
#include <clap/factory/plugin-factory.h>
#include <clap/process.h>
#include <clap/ext/gui.h>
#include <clap/ext/latency.h>
#include <clap/ext/params.h>
#include <clap/ext/state.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <numeric>
#include <cmath>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <atomic>
#include <cstdint>
#include <vector>
#include <thread>
#include <chrono>

namespace {
void restart(const clap_host_t*) {}
void process(const clap_host_t*) {}
void callback(const clap_host_t*) {}
bool fail(const char* message) { std::fprintf(stderr, "native Nodal CLAP probe: FAIL: %s\n", message); return false; }

struct EventList {
  const clap_event_header_t* event = nullptr;
};
struct MemoryStream { std::vector<uint8_t> bytes; std::size_t offset = 0; };
int64_t stream_write(const clap_ostream_t* stream, const void* buffer, uint64_t size) {
  auto* sink = static_cast<MemoryStream*>(stream->ctx);
  const auto* bytes = static_cast<const uint8_t*>(buffer);
  sink->bytes.insert(sink->bytes.end(), bytes, bytes + size);
  return static_cast<int64_t>(size);
}
int64_t stream_read(const clap_istream_t* stream, void* buffer, uint64_t size) {
  auto* source = static_cast<MemoryStream*>(stream->ctx);
  const auto remaining = source->bytes.size() - source->offset;
  const auto n = std::min<std::size_t>(remaining, static_cast<std::size_t>(size));
  if (n == 0) return 0;
  std::memcpy(buffer, source->bytes.data() + source->offset, n);
  source->offset += n;
  return static_cast<int64_t>(n);
}
uint32_t event_count(const clap_input_events_t* list) {
  return static_cast<const EventList*>(list->ctx)->event ? 1u : 0u;
}
const clap_event_header_t* event_get(const clap_input_events_t* list, uint32_t index) {
  return index == 0 ? static_cast<const EventList*>(list->ctx)->event : nullptr;
}
// Collects what the plug-in sends to the host (CLAP output events), by kind.
struct OutCollector {
  uint32_t midi = 0, sysex = 0, note = 0, other = 0;
  uint32_t first_midi_status = 0;
};
bool out_try_push(const clap_output_events_t* list, const clap_event_header_t* event) {
  auto* out = static_cast<OutCollector*>(list->ctx);
  if (event->space_id != CLAP_CORE_EVENT_SPACE_ID) { ++out->other; return true; }
  switch (event->type) {
  case CLAP_EVENT_MIDI:
    if (!out->midi) out->first_midi_status = reinterpret_cast<const clap_event_midi_t*>(event)->data[0];
    ++out->midi; break;
  case CLAP_EVENT_MIDI_SYSEX: ++out->sysex; break;
  case CLAP_EVENT_NOTE_ON: case CLAP_EVENT_NOTE_OFF: ++out->note; break;
  default: ++out->other; break;
  }
  return true;
}
OutCollector g_out;
clap_output_events_t g_out_events{&g_out, out_try_push};
}

int main(int argc, char** argv) {
  if (argc < 2 || argc > 8)
    return fail("usage: native_nodal_clap_probe <CLAP executable> [frames sample_rate [sleep_us [load_threads [blocks [descriptor_id]]]]]") ? 0 : 1;
  const uint32_t frames = argc > 2 ? static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 10)) : 64u;
  const double sample_rate = argc > 3 ? std::strtod(argv[3], nullptr) : 98304.0;
  const uint32_t sleep_us = argc > 4 ? static_cast<uint32_t>(std::strtoul(argv[4], nullptr, 10)) : 1000u;
  const uint32_t load_threads = argc > 5 ? static_cast<uint32_t>(std::strtoul(argv[5], nullptr, 10)) : 0u;
  const uint32_t block_count = argc > 6 ? static_cast<uint32_t>(std::strtoul(argv[6], nullptr, 10)) : 4096u;
  const char* descriptor_id = argc > 7 ? argv[7] : "com.pulp.importer.native-nodal-proof";
  if (frames == 0 || frames > 1024 || sample_rate < 8000.0)
    return fail("invalid frames/sample_rate") ? 0 : 1;
  const auto bundled_rom = std::filesystem::path(argv[1]).parent_path().parent_path()
                           / "Resources" / "nord_lead_2x.bin";
  if (std::filesystem::is_regular_file(bundled_rom))
    setenv("PULP_NODAL_ROM", bundled_rom.c_str(), 1);
  void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!handle) return fail(dlerror());
  auto close = [&] { dlclose(handle); };
  auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(handle, "clap_entry"));
  if (!entry || !entry->init(argv[1])) { close(); return fail("entry init failed") ? 0 : 1; }
  auto finish = [&] { entry->deinit(); close(); };
  auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  if (!factory || factory->get_plugin_count(factory) != 1) { finish(); return fail("factory/count") ? 0 : 1; }
  auto* descriptor = factory->get_plugin_descriptor(factory, 0);
  if (!descriptor || std::strcmp(descriptor->id, descriptor_id) != 0) {
    finish(); return fail("descriptor id") ? 0 : 1;
  }
  clap_host_t host{};
  host.clap_version = CLAP_VERSION; host.name = "Pulp Nodal proof host";
  host.vendor = "Pulp Importer"; host.version = "1";
  host.request_restart = restart; host.request_process = process; host.request_callback = callback;
  auto* plugin = factory->create_plugin(factory, &host, descriptor->id);
  if (!plugin || !plugin->init(plugin)) {
    if (plugin) plugin->destroy(plugin); finish(); return fail("plugin init") ? 0 : 1;
  }
  auto* gui = static_cast<const clap_plugin_gui_t*>(
      plugin->get_extension(plugin, CLAP_EXT_GUI));
  const bool gui_cocoa = gui &&
      gui->is_api_supported(plugin, CLAP_WINDOW_API_COCOA, false);
  const bool gui_floating = gui &&
      gui->is_api_supported(plugin, CLAP_WINDOW_API_COCOA, true);
  auto* params = static_cast<const clap_plugin_params_t*>(
      plugin->get_extension(plugin, CLAP_EXT_PARAMS));
  const uint32_t parameter_count = params ? params->count(plugin) : 0u;
  // 146 hidden editor parameters, the source host surface, and the bypass.
  constexpr uint32_t kEditorCount = 146u;
  const auto& surface = pulp_importer_native_nodal::kNodalHostSurface;
  const uint32_t expected_count = kEditorCount + static_cast<uint32_t>(surface.size()) + 1u;
  if (!params || parameter_count != expected_count) {
    plugin->destroy(plugin); finish();
    std::fprintf(stderr, "native Nodal CLAP probe: parameter_count=%u expected=%u\n", parameter_count, expected_count);
    return fail("parameter count is not editor + host surface + bypass") ? 0 : 1;
  }
  for (uint32_t index = 0; index < kEditorCount; ++index) {
    clap_param_info_t info{};
    if (!params->get_info(plugin, index, &info) || info.id != 100u + index ||
        info.name[0] == '\0' || !(info.flags & CLAP_PARAM_IS_HIDDEN)) {
      plugin->destroy(plugin); finish();
      return fail("editor parameter schema/id/name/hidden mismatch") ? 0 : 1;
    }
  }
  std::size_t text_checked = 0;
  for (std::size_t k = 0; k < surface.size(); ++k) {
    const auto& spec = surface[k];
    clap_param_info_t info{};
    if (!params->get_info(plugin, kEditorCount + static_cast<uint32_t>(k), &info) || info.id != spec.id ||
        std::string_view(info.name) != spec.name || (info.flags & CLAP_PARAM_IS_HIDDEN) ||
        info.min_value != spec.minimum || info.max_value != spec.maximum ||
        info.default_value != spec.default_value) {
      plugin->destroy(plugin); finish();
      std::fprintf(stderr, "native Nodal CLAP probe: host parameter %zu mismatch (id=%u name=%s)\n", k, info.id, info.name);
      return fail("host surface schema mismatch") ? 0 : 1;
    }
    for (int value = spec.minimum; value <= spec.maximum; ++value) {
      char text[256] = {};
      double parsed = -1.0;
      const auto expected = pulp_importer_native_nodal::nodal_host_text(spec, value);
      if (!params->value_to_text(plugin, spec.id, value, text, sizeof(text)) ||
          std::string_view(text) != expected ||
          !params->text_to_value(plugin, spec.id, text, &parsed) ||
          pulp_importer_native_nodal::nodal_host_text(spec, static_cast<int>(parsed)) != expected) {
        plugin->destroy(plugin); finish();
        std::fprintf(stderr, "native Nodal CLAP probe: text mismatch %s value=%d text=%s expected=%.*s parsed=%f\n",
                     info.name, value, text, static_cast<int>(expected.size()), expected.data(), parsed);
        return fail("host surface text mismatch") ? 0 : 1;
      }
      ++text_checked;
    }
  }
  std::printf("CLAP_HOST_SURFACE parameters=%zu text_round_trips=%zu\n", surface.size(), text_checked);
  uint32_t selected_part_id = 0;
  uint32_t slot_active_c_id = 0;
  for (uint32_t index = 0; index < parameter_count; ++index) {
    clap_param_info_t info{};
    if (!params->get_info(plugin, index, &info)) continue;
    if (std::strcmp(info.name, "selected_part") == 0) selected_part_id = info.id;
    if (std::strcmp(info.name, "perf_slot_active_c") == 0) slot_active_c_id = info.id;
  }
  const bool activated = plugin->activate(plugin, sample_rate, 1, frames);
  // CLAP latency extension: what a host reads for delay compensation once
  // the plug-in is active.
  if (activated)
    if (auto* latency = static_cast<const clap_plugin_latency_t*>(
            plugin->get_extension(plugin, CLAP_EXT_LATENCY)))
      std::printf("CLAP_LATENCY samples=%u\n", latency->get(plugin));
  if (!activated ||
      !plugin->start_processing(plugin)) {
    if (plugin) plugin->destroy(plugin); finish(); return fail("plugin lifecycle") ? 0 : 1;
  }
  std::atomic<bool> load_stop{false};
  std::vector<std::thread> load_workers;
  for (uint32_t i = 0; i < load_threads; ++i)
    load_workers.emplace_back([&] { while (!load_stop.load(std::memory_order_relaxed)) std::this_thread::yield(); });
  std::vector<float> left(frames, 0.0f);
  std::vector<float> right(frames, 0.0f);
  std::vector<float> cd_left(frames, 0.0f);
  std::vector<float> cd_right(frames, 0.0f);
  float* channel_data_ab[] = {left.data(), right.data()};
  float* channel_data_cd[] = {cd_left.data(), cd_right.data()};
  // PR 49 declares two CLAP output buses.  Passing only the main bus makes
  // the adapter reject every process block as a malformed layout (it returns
  // CONTINUE after zeroing), which in turn hides parameter events from the
  // state mutation oracle. Keep the host topology identical to the descriptor.
  clap_audio_buffer_t audio[] = {{}, {}};
  audio[0].data32 = channel_data_ab;
  audio[0].channel_count = 2;
  audio[1].data32 = channel_data_cd;
  audio[1].channel_count = 2;
  clap_event_midi_t note{};
  note.header = {sizeof(note), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, CLAP_EVENT_IS_LIVE};
  note.port_index = 0;
  note.data[0] = 0x90; note.data[1] = 60; note.data[2] = 100;
  EventList event_context{&note.header};
  clap_input_events_t event_list{&event_context, event_count, event_get};
  auto* state = static_cast<const clap_plugin_state_t*>(
      plugin->get_extension(plugin, CLAP_EXT_STATE));
  if (!state) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("missing CLAP state extension") ? 0 : 1;
  }
  MemoryStream saved;
  clap_ostream_t saved_out{.ctx = &saved, .write = stream_write};
  if (!state->save(plugin, &saved_out) || saved.bytes.empty()) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("state save") ? 0 : 1;
  }
  // Exercise the ordinary single-part controls through the real CLAP event
  // path. These IDs previously had no feedback admission and could be
  // overwritten by an older worker snapshot under host automation.
  auto send_param_value = [&](uint32_t id, double value) {
    clap_event_param_value_t event{};
    event.header = {sizeof(event), 0, CLAP_CORE_EVENT_SPACE_ID,
                    CLAP_EVENT_PARAM_VALUE, CLAP_EVENT_IS_LIVE};
    event.param_id = id;
    event.value = value;
    EventList context{&event.header};
    clap_input_events_t events{&context, event_count, event_get};
    clap_process_t proc{};
    proc.frames_count = frames;
    proc.audio_outputs = audio;
    proc.audio_outputs_count = 2;
    proc.in_events = &events;
    proc.out_events = &g_out_events;
    return plugin->process(plugin, &proc) != CLAP_PROCESS_ERROR;
  };
  if (!send_param_value(104, 111.0) || !send_param_value(125, 111.0) ||
      !send_param_value(174, 7.0)) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("ordinary automation process") ? 0 : 1;
  }
  double lfo1_level_value = 0.0, filter_env_attack_value = 0.0,
         detune_value = 0.0;
  if (!params->get_value(plugin, 104, &lfo1_level_value) ||
      !params->get_value(plugin, 125, &filter_env_attack_value) ||
      !params->get_value(plugin, 174, &detune_value) ||
      std::abs(lfo1_level_value - 111.0) > 0.01 ||
      std::abs(filter_env_attack_value - 111.0) > 0.01 ||
      std::abs(detune_value - 7.0) > 0.01) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("ordinary automation host readback") ? 0 : 1;
  }
  std::fprintf(stdout, "ordinary_automation=PASS lfo1_level=%.3f filter_env_attack=%.3f detune=%.3f\n",
               lfo1_level_value, filter_env_attack_value, detune_value);
  clap_event_param_value_t mutation{};
  mutation.header = {sizeof(mutation), 0, CLAP_CORE_EVENT_SPACE_ID,
                     CLAP_EVENT_PARAM_VALUE, CLAP_EVENT_IS_LIVE};
  // Exercise a signed single-part sensitivity route (-1 -> raw 0xff).
  // O2PitchSens is the first appended sensitivity control at ParamID 143.
  mutation.param_id = 143;
  mutation.value = -1.0;
  EventList mutation_context{&mutation.header};
  clap_input_events_t mutation_list{&mutation_context, event_count, event_get};
  std::fill(left.begin(), left.end(), 0.0f);
  std::fill(right.begin(), right.end(), 0.0f);
  clap_process_t mutation_process{};
  mutation_process.frames_count = frames;
  mutation_process.audio_outputs = audio;
  mutation_process.audio_outputs_count = 2;
  mutation_process.in_events = &mutation_list;
  mutation_process.out_events = &g_out_events;
  if (plugin->process(plugin, &mutation_process) == CLAP_PROCESS_ERROR) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("parameter mutation process") ? 0 : 1;
  }
  MemoryStream mutated;
  clap_ostream_t mutated_out{.ctx = &mutated, .write = stream_write};
  if (!state->save(plugin, &mutated_out) || mutated.bytes == saved.bytes) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("parameter mutation did not change serialized state") ? 0 : 1;
  }
  MemoryStream restore_source{saved.bytes};
  clap_istream_t restore_in{.ctx = &restore_source, .read = stream_read};
  if (!state->load(plugin, &restore_in)) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("state restore") ? 0 : 1;
  }
  MemoryStream restored;
  clap_ostream_t restored_out{.ctx = &restored, .write = stream_write};
  if (!state->save(plugin, &restored_out) || restored.bytes != saved.bytes) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("state bytes changed after restore") ? 0 : 1;
  }
  // PerfSlotActiveC is the source's third independent slot-enable parameter
  // (host ID 244 after the existing 142 product parameters). Verify its host
  // value and serialized state path, then restore the baseline before audio.
  mutation.param_id = 244;
  mutation.value = 1.0;
  if (plugin->process(plugin, &mutation_process) == CLAP_PROCESS_ERROR) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("slot active mutation process") ? 0 : 1;
  }
  double slot_active_c = 0.0;
  if (!params->get_value(plugin, 244, &slot_active_c) || slot_active_c != 1.0) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("slot active C host value") ? 0 : 1;
  }
  MemoryStream slot_active_saved;
  clap_ostream_t slot_active_out{.ctx = &slot_active_saved, .write = stream_write};
  if (!state->save(plugin, &slot_active_out) || slot_active_saved.bytes == saved.bytes) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("slot active C state save") ? 0 : 1;
  }
  MemoryStream slot_active_restore_source{slot_active_saved.bytes};
  clap_istream_t slot_active_restore_in{.ctx = &slot_active_restore_source, .read = stream_read};
  if (!state->load(plugin, &slot_active_restore_in) ||
      !params->get_value(plugin, 244, &slot_active_c) || slot_active_c != 1.0) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("slot active C state restore") ? 0 : 1;
  }
  restore_source.offset = 0;
  if (!state->load(plugin, &restore_in) ||
      !params->get_value(plugin, 244, &slot_active_c) || slot_active_c != 0.0) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("slot active C state reset") ? 0 : 1;
  }
  // Ring Mod is appended at ID 241. Check the real host parameter and state
  // path, then restore the original state before the audio probe.
  mutation.param_id = 241;
  mutation.value = 1.0;
  if (plugin->process(plugin, &mutation_process) == CLAP_PROCESS_ERROR) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("ring mod mutation process") ? 0 : 1;
  }
  double ring_mod_value = 0.0;
  if (!params->get_value(plugin, 241, &ring_mod_value) || ring_mod_value != 1.0) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("ring mod host value") ? 0 : 1;
  }
  MemoryStream ring_mod_saved;
  clap_ostream_t ring_mod_out{.ctx = &ring_mod_saved, .write = stream_write};
  if (!state->save(plugin, &ring_mod_out) || ring_mod_saved.bytes == saved.bytes) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("ring mod state save") ? 0 : 1;
  }
  MemoryStream ring_mod_restore_source{ring_mod_saved.bytes};
  clap_istream_t ring_mod_restore_in{.ctx = &ring_mod_restore_source, .read = stream_read};
  if (!state->load(plugin, &ring_mod_restore_in) ||
      !params->get_value(plugin, 241, &ring_mod_value) || ring_mod_value != 1.0) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("ring mod state restore") ? 0 : 1;
  }
  restore_source.offset = 0;
  if (!state->load(plugin, &restore_in) ||
      !params->get_value(plugin, 241, &ring_mod_value) || ring_mod_value != 0.0) {
    plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
    return fail("ring mod state reset") ? 0 : 1;
  }
  // The Cocoa Browser probe can save a selected patch. Loading that exact
  // host state here lets the ordinary MIDI/audio path measure the selected
  // program, rather than inferring sound from the Browser label or SysEx.
  if (const char* audio_state_path = std::getenv("PULP_NODAL_AUDIO_STATE_PATH");
      audio_state_path && *audio_state_path) {
    std::ifstream input(audio_state_path, std::ios::binary);
    MemoryStream audio_state;
    if (input) audio_state.bytes.assign(std::istreambuf_iterator<char>(input),
                                        std::istreambuf_iterator<char>());
    clap_istream_t audio_state_in{.ctx = &audio_state, .read = stream_read};
    if (audio_state.bytes.empty() || !state->load(plugin, &audio_state_in)) {
      plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
      return fail("selected Browser patch state load") ? 0 : 1;
    }
  }
  // Optional active-C proof: a valid single-program dump can be sent
  // through the real CLAP SysEx path after selecting and enabling slot C.
  // This is opt-in so the ordinary ROM/MIDI probe remains deterministic.
  bool cd_proof_requested = false;
  if (const char* cd_sysex_path = std::getenv("PULP_NODAL_CD_SYSEX_PATH");
      cd_sysex_path && *cd_sysex_path) {
    cd_proof_requested = true;
    if (!selected_part_id || !slot_active_c_id) {
      plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
      return fail("active-C proof parameter IDs missing") ? 0 : 1;
    }
    std::ifstream input(cd_sysex_path, std::ios::binary);
    std::vector<uint8_t> sysex_bytes{std::istreambuf_iterator<char>(input), {}};
    if (sysex_bytes.size() < 2 || sysex_bytes.front() != 0xf0 || sysex_bytes.back() != 0xf7) {
      plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
      return fail("active-C proof SysEx is not F0...F7") ? 0 : 1;
    }
    auto send_param = [&](uint32_t id, double value) {
      clap_event_param_value_t event{};
      event.header = {sizeof(event), 0, CLAP_CORE_EVENT_SPACE_ID,
                      CLAP_EVENT_PARAM_VALUE, CLAP_EVENT_IS_LIVE};
      event.param_id = id; event.value = value;
      EventList context{&event.header};
      clap_input_events_t events{&context, event_count, event_get};
      mutation_process.in_events = &events;
      mutation_process.out_events = &g_out_events;
      return plugin->process(plugin, &mutation_process) != CLAP_PROCESS_ERROR;
    };
    if (!send_param(selected_part_id, 2.0) || !send_param(slot_active_c_id, 1.0)) {
      plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
      return fail("active-C proof parameter process") ? 0 : 1;
    }
    {
      clap_event_midi_sysex_t event{};
      event.header = {sizeof(event), 0, CLAP_CORE_EVENT_SPACE_ID,
                      CLAP_EVENT_MIDI_SYSEX, CLAP_EVENT_IS_LIVE};
      event.buffer = sysex_bytes.data();
      event.size = sysex_bytes.size();
      EventList context{&event.header};
      clap_input_events_t events{&context, event_count, event_get};
      mutation_process.in_events = &events;
      mutation_process.out_events = &g_out_events;
      if (plugin->process(plugin, &mutation_process) == CLAP_PROCESS_ERROR) {
        plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
        return fail("active-C proof SysEx process") ? 0 : 1;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    // Save the post-dump state, restore the pre-dump baseline, then reload the
    // saved state. This proves host parameter recall around the CD render.
    MemoryStream cd_saved;
    clap_ostream_t cd_saved_out{.ctx = &cd_saved, .write = stream_write};
    if (!state->save(plugin, &cd_saved_out) || cd_saved.bytes.empty()) {
      plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
      return fail("active-C proof state save") ? 0 : 1;
    }
    MemoryStream cd_baseline_source{saved.bytes};
    clap_istream_t cd_baseline_in{.ctx = &cd_baseline_source, .read = stream_read};
    double baseline_active_c = 1.0;
    if (!state->load(plugin, &cd_baseline_in) ||
        !params->get_value(plugin, slot_active_c_id, &baseline_active_c) ||
        baseline_active_c != 0.0) {
      plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
      return fail("active-C proof baseline restore") ? 0 : 1;
    }
    MemoryStream cd_restore_source{cd_saved.bytes};
    clap_istream_t cd_restore_in{.ctx = &cd_restore_source, .read = stream_read};
    double recalled_active_c = 0.0;
    if (!state->load(plugin, &cd_restore_in) ||
        !params->get_value(plugin, slot_active_c_id, &recalled_active_c) ||
        recalled_active_c != 1.0) {
      plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
      return fail("active-C proof state restore") ? 0 : 1;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  double energy = 0.0;
  double cd_energy = 0.0;
  double square_energy = 0.0;
  uint32_t first_nonzero_block = UINT32_MAX;
  uint32_t nonzero_blocks = 0;
  if (block_count == 0 || block_count > 65536)
    return fail("invalid block count") ? 0 : 1;
  for (uint32_t block = 0; block < block_count; ++block) {
    std::fill(left.begin(), left.end(), 0.0f);
    std::fill(right.begin(), right.end(), 0.0f);
    std::fill(cd_left.begin(), cd_left.end(), 0.0f);
    std::fill(cd_right.begin(), cd_right.end(), 0.0f);
    event_context.event = block == 0 ? &note.header : nullptr;
    clap_process_t proc{};
    proc.steady_time = static_cast<int64_t>(block) * frames;
    proc.frames_count = frames;
    proc.audio_outputs = audio;
    proc.audio_outputs_count = 2;
    proc.in_events = &event_list;
    proc.out_events = &g_out_events;
    if (plugin->process(plugin, &proc) == CLAP_PROCESS_ERROR) {
      plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
      return fail("process returned error") ? 0 : 1;
    }
    // The native proof deliberately isolates the emulator behind a worker;
    // give that worker a bounded scheduling window before the next host block.
    std::this_thread::sleep_for(std::chrono::microseconds(sleep_us));
    for (size_t i = 0; i < frames; ++i) {
      if (!std::isfinite(left[i]) || !std::isfinite(right[i])) {
        plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
        return fail("non-finite audio output") ? 0 : 1;
      }
      if (!std::isfinite(cd_left[i]) || !std::isfinite(cd_right[i])) {
        plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
        return fail("non-finite CD audio output") ? 0 : 1;
      }
      energy += std::abs(static_cast<double>(left[i])) + std::abs(static_cast<double>(right[i]));
      cd_energy += std::abs(static_cast<double>(cd_left[i])) + std::abs(static_cast<double>(cd_right[i]));
      square_energy += static_cast<double>(left[i]) * left[i] +
                       static_cast<double>(right[i]) * right[i];
    }
    const double block_energy = std::accumulate(left.begin(), left.end(), 0.0,
                                                [](double sum, float v) { return sum + std::abs(static_cast<double>(v)); }) +
                                std::accumulate(right.begin(), right.end(), 0.0,
                                                [](double sum, float v) { return sum + std::abs(static_cast<double>(v)); });
    if (block_energy > 0.0) {
      ++nonzero_blocks;
      if (first_nonzero_block == UINT32_MAX)
        first_nonzero_block = block;
    }
  }
  load_stop.store(true, std::memory_order_release);
  for (auto& worker : load_workers) worker.join();
  plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); finish();
  if (energy <= 0.0) return fail("MIDI note-on produced no audio") ? 0 : 1;
  const auto zero_fraction = static_cast<double>(block_count - nonzero_blocks) /
                             static_cast<double>(block_count);
  if (zero_fraction > 0.10) {
    std::fprintf(stderr,
                 "native Nodal CLAP probe: FAIL: underrun threshold exceeded "
                 "(sample_rate=%.0f zero_blocks=%u/%u)\n",
                 sample_rate, block_count - nonzero_blocks, block_count);
    return 1;
  }
  if (cd_proof_requested && cd_energy <= 0.0)
    return fail("active-C proof produced no CD audio") ? 0 : 1;
  // The host's MIDI output: editor changes (the automation above) and device
  // MIDI, where the plug-in's routing matrix sends them.
  std::printf("CLAP_HOST_OUT midi=%u sysex=%u note=%u other=%u first_midi_status=0x%02X\n",
              g_out.midi, g_out.sysex, g_out.note, g_out.other, g_out.first_midi_status);
  std::printf("native Nodal CLAP probe: PASS (params=146, state_roundtrip=PASS, ring_mod_roundtrip=PASS, slot_active_c_roundtrip=PASS, frames=%u sample_rate=%.0f sleep_us=%u load_threads=%u blocks=%u, GUI cocoa embedded=%s floating=%s, MIDI AB energy=%.3f, MIDI CD energy=%.3f, MIDI rms=%.6f, first_nonzero_block=%u, nonzero_blocks=%u, zero_blocks=%u)\n",
              frames, sample_rate, sleep_us, load_threads, block_count,
              gui_cocoa ? "yes" : "no", gui_floating ? "yes" : "no",
              energy, cd_energy, std::sqrt(square_energy / (2.0 * frames * block_count)),
              first_nonzero_block, nonzero_blocks, block_count - nonzero_blocks);
  return 0;
}
