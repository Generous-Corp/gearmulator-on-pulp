#include "nodal_test_require.hpp"
#include "nodal_midi_state.hpp"
#include <pulp/audio/buffer.hpp>
#include <pulp/format/headless.hpp>
#include <pulp/midi/buffer.hpp>

#include "rml_api_compat.hpp"
#include <png.h>
#include "../../../framework/pulp/pulpRmlUi/compat_element.hpp"

#include "../../../framework/pulp/pulpRmlUi/frame_recorder.hpp"
#include "../../../framework/pulp/pulpRmlUi/rml_product_datamodel_publisher.hpp"
#include "nodal_ui_manifest.hpp"
#include "nodal_rml_host_access.hpp"
#include "nodal_rml_frame_dispatch.hpp"
#include "nodal_rml_lua_bridge.hpp"
#include "n2xLib/n2xstate.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
}

namespace {
void sync_compat_controls(Rml::Element* root) {
  if (!root) return;
  if (auto* control = dynamic_cast<pulp::rml::CompatElement*>(root))
    control->SyncControlValue();
  for (int i = 0; i < root->GetNumChildren(); ++i)
    sync_compat_controls(root->GetChild(i));
}

void collect_parameter_buttons(Rml::Element* root,
                               std::vector<Rml::Element*>& out) {
  if (!root) return;
  if (root->GetTagName() == "button" && root->HasAttribute("param") &&
      root->HasAttribute("valueOn"))
    out.push_back(root);
  for (int i = 0; i < root->GetNumChildren(); ++i)
    collect_parameter_buttons(root->GetChild(i), out);
}

class FileInterface final : public Rml::FileInterface {
 public:
  explicit FileInterface(pulp::rml::CoreInstance& core, std::vector<std::filesystem::path> roots)
      : Rml::FileInterface() {
    for (auto& root : roots)
      roots_.push_back(std::filesystem::weakly_canonical(std::move(root)));
  }
  Rml::FileHandle Open(const Rml::String& path) override {
    const auto logical = std::filesystem::path(std::string(path));
    if (logical.empty() || logical.is_absolute()) return 0;
    std::vector<std::filesystem::path> candidates{logical};
    if (logical == std::filesystem::path("folder-open.png"))
      candidates.emplace_back("pm-add-folder.png");
    for (const auto& root : roots_) {
      for (const auto& candidate_name : candidates) {
        const auto candidate = std::filesystem::weakly_canonical(root / candidate_name);
        const auto relative = candidate.lexically_relative(root);
        if (relative.empty() || relative == "." ||
            relative.begin()->string() == ".." ||
            std::find(relative.begin(), relative.end(), "..") != relative.end() ||
            !std::filesystem::is_regular_file(candidate))
          continue;
        auto* file = new std::ifstream(candidate, std::ios::binary);
        if (!*file) { delete file; continue; }
        return reinterpret_cast<Rml::FileHandle>(file);
      }
    }
    return 0;
  }
  void Close(Rml::FileHandle file) override {
    delete reinterpret_cast<std::ifstream*>(file);
  }
  size_t Read(void* buffer, size_t size, Rml::FileHandle file) override {
    auto& stream = *reinterpret_cast<std::ifstream*>(file);
    stream.read(static_cast<char*>(buffer), static_cast<std::streamsize>(size));
    return static_cast<size_t>(stream.gcount());
  }
  bool Seek(Rml::FileHandle file, long offset, int origin) override {
    auto& stream = *reinterpret_cast<std::ifstream*>(file);
    const auto way = origin == SEEK_SET ? std::ios::beg :
                     origin == SEEK_END ? std::ios::end : std::ios::cur;
    stream.clear();
    stream.seekg(offset, way);
    return static_cast<bool>(stream);
  }
  size_t Tell(Rml::FileHandle file) override {
    return static_cast<size_t>(reinterpret_cast<std::ifstream*>(file)->tellg());
  }
  std::optional<std::vector<Rml::byte>> ReadAll(std::string_view logical_path) {
    const auto file = Open(Rml::String(logical_path));
    if (!file) return std::nullopt;
    std::vector<Rml::byte> bytes;
    std::array<char, 8192> chunk{};
    for (;;) {
      const auto count = Read(chunk.data(), chunk.size(), file);
      if (count == 0) break;
      bytes.insert(bytes.end(), reinterpret_cast<Rml::byte*>(chunk.data()),
                   reinterpret_cast<Rml::byte*>(chunk.data()) + count);
    }
    Close(file);
    return bytes;
  }
 private:
  std::vector<std::filesystem::path> roots_;
};

class SystemInterface final : public Rml::SystemInterface {
 public:
  explicit SystemInterface(pulp::rml::CoreInstance&) : Rml::SystemInterface() {}
  double GetElapsedTime() override { return 0.0; }
};

[[noreturn]] void fail(const char* message) {
  std::cerr << "NODAL_RML_HOST_PROBE_FAIL " << message << '\n';
  std::exit(1);
}
}  // namespace

int main() {
  const char* rom_env = std::getenv("PULP_NODAL_ROM");
  if (!rom_env || *rom_env == '\0') {
    std::cerr << "NODAL_RML_HOST_PROBE_FAIL PULP_NODAL_ROM is required\n";
    return 2;
  }
  const std::filesystem::path rom_path = rom_env;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(rom_path, ec) ||
      std::filesystem::file_size(rom_path, ec) != 524288) {
    std::cerr << "NODAL_RML_HOST_PROBE_FAIL operator ROM must be a 524288-byte file\n";
    return 2;
  }

  pulp::format::HeadlessHost host(pulp_importer_native_nodal::create_native_nodal_proof);
  host.prepare(48000.0, 64, 0, 4);
  auto* persistence_access = dynamic_cast<pulp_importer_native_nodal::NodalRmlHostAccess*>(host.processor());
  if (!persistence_access) fail("skin variable product seam missing");
  auto skin_variables = persistence_access->rml_skin_variables();
  skin_variables->set("roundtrip-int", int64_t{-42});
  skin_variables->set("roundtrip-string", std::string("007"));
  const auto expected_skin = skin_variables->snapshot();
  const auto plugin_state = host.processor()->serialize_plugin_state();
  if (plugin_state.empty()) fail("processor did not own a valid operator ROM");
  const auto saved_midi_state = pulp_importer_native_nodal::nodal_decode_midi_state(plugin_state);
  if (saved_midi_state.error != pulp_importer_native_nodal::NodalMidiStateError::None ||
      saved_midi_state.legacy) fail("versioned product state missing");
  auto rejected_state = plugin_state;
  rejected_state[8] = 3; // Unknown private envelope version must have no side effects.
  const auto generation_before_rejection = host.state().state_generation();
  if (host.processor()->deserialize_plugin_state(rejected_state) ||
      generation_before_rejection != host.state().state_generation())
    fail("malformed state partially restored");
  skin_variables->set("roundtrip-int", int64_t{99});
  skin_variables->set("transient", int64_t{1});
  const auto before_legacy = skin_variables->snapshot();
  if (!host.processor()->deserialize_plugin_state(saved_midi_state.dsp))
    fail("legacy state roundtrip failed");
  if (skin_variables->snapshot() != before_legacy)
    fail("absent SKNV chunk changed existing skin variables");
  if (!host.processor()->deserialize_plugin_state(plugin_state))
    fail("versioned state roundtrip failed");
  if (skin_variables->snapshot() != expected_skin)
    fail("processor skin variable state roundtrip failed");
  std::cout << "NODAL_SKINVARS_PROCESSOR_ROUNDTRIP_PASS\n";
  if (std::getenv("PULP_NODAL_RELEASED_STATE_ONLY")) {
    host.processor()->release();
    const auto released = host.processor()->serialize_plugin_state();
    if (released != plugin_state) fail("release changed serialized state");
    skin_variables->set("transient", int64_t{77});
    if (!host.processor()->deserialize_plugin_state(plugin_state))
      fail("released restore rejected valid state");
    if (host.processor()->serialize_plugin_state() != plugin_state)
      fail("released restore did not recover saved state");
    auto invalid_dsp = std::vector<uint8_t>(saved_midi_state.dsp.begin(), saved_midi_state.dsp.end());
    invalid_dsp.push_back(0xf0); // Valid envelope, incomplete trailing SysEx.
    const auto invalid = pulp_importer_native_nodal::nodal_encode_midi_state(invalid_dsp, "", "");
    if (!invalid || host.processor()->deserialize_plugin_state(*invalid))
      fail("released restore accepted malformed DSP tail");
    if (host.processor()->serialize_plugin_state() != plugin_state)
      fail("rejected released restore mutated saved state");
    host.prepare(48000.0, 64, 0, 4);
    if (skin_variables->snapshot() != expected_skin)
      fail("reprepare lost restored skin variables");
    std::cout << "NODAL_RELEASED_STATE_PASS save restore malformed-preservation reprepare\n";
    return 0;
  }
  if (std::getenv("PULP_NODAL_PERSISTENCE_ONLY")) return 0;

  const auto lfo_index = std::find_if(
      pulp_importer_native_nodal::kNodalUiManifest.begin(),
      pulp_importer_native_nodal::kNodalUiManifest.end(),
      [](const auto& spec) { return std::string_view(spec.id) == "lfo2_dest"; });
  if (lfo_index == pulp_importer_native_nodal::kNodalUiManifest.end())
    fail("lfo2_dest metadata missing");
  const auto lfo_id = static_cast<pulp::state::ParamID>(
      100 + std::distance(pulp_importer_native_nodal::kNodalUiManifest.begin(),
                          lfo_index));
  const int initial = static_cast<int>(host.state().get_value(lfo_id) + 0.5F);

  pulp::rml::CoreInstance core;
  const char* skin_root_env = std::getenv("PULP_NODAL_RML_ROOT");
  const char* skin_entry_env = std::getenv("PULP_NODAL_RML_ENTRY");
  const bool has_skin_root = skin_root_env && *skin_root_env;
  const bool has_skin_entry = skin_entry_env && *skin_entry_env;
  if (has_skin_root != has_skin_entry)
    fail("PULP_NODAL_RML_ROOT and PULP_NODAL_RML_ENTRY must be provided together");
  const bool external_skin = has_skin_root && has_skin_entry;
  const auto fixture_root = std::filesystem::weakly_canonical(
      std::filesystem::path(__FILE__).parent_path() / "../../../framework/pulp/pulpRmlUi/fixture");
  const auto skin_root = external_skin
      ? std::filesystem::weakly_canonical(std::filesystem::path(skin_root_env))
      : fixture_root;
  const std::filesystem::path document_name = external_skin
      ? std::filesystem::path(skin_entry_env)
      : std::filesystem::path("publisher.rml");
  if (document_name.is_absolute() ||
      std::find(document_name.begin(), document_name.end(), "..") != document_name.end())
    fail("RML entry must be relative to its declared root");
  std::vector<std::filesystem::path> file_roots{skin_root};
  if (external_skin) {
    if (const char* shared = std::getenv("PULP_NODAL_RML_SHARED_ROOT");
        shared && *shared)
      file_roots.emplace_back(shared);
  }
  FileInterface files(core, std::move(file_roots));
  SystemInterface system(core);
  pulp::rml::FrameRecorder renderer(core);
  pulp::rml::SetFileInterface(core, &files);
  pulp::rml::SetSystemInterface(core, &system);
  pulp::rml::SetRenderInterface(core, &renderer);
  if (!pulp::rml::Initialise(core)) fail("RmlUi initialise");
  renderer.set_texture_loader([&files](std::string_view source) {
    const auto encoded = files.ReadAll(source);
    if (!encoded) return std::optional<pulp::rml::TextureImage>{};
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, encoded->data(), encoded->size()))
      return std::optional<pulp::rml::TextureImage>{};
    image.format = PNG_FORMAT_RGBA;
    std::vector<Rml::byte> rgba(PNG_IMAGE_SIZE(image));
    if (!png_image_finish_read(&image, nullptr, rgba.data(), 0, nullptr)) {
      png_image_free(&image);
      return std::optional<pulp::rml::TextureImage>{};
    }
    const Rml::Vector2i dimensions{static_cast<int>(image.width),
                                   static_cast<int>(image.height)};
    png_image_free(&image);
    return std::optional<pulp::rml::TextureImage>{
        pulp::rml::TextureImage{dimensions, std::move(rgba)}};
  });
  auto* fonts = pulp::rml::GetFontEngineInterface(core);
  if (!fonts) fail("RmlUi font engine unavailable");
  const auto load_font = [&files, fonts, &core](const char* path, bool fallback,
                                         Rml::Style::FontWeight weight) {
    return files.ReadAll(path).has_value() &&
           pulp::rml::LoadFontFace(core, path, fallback, weight);
  };
  if (external_skin &&
      (!load_font("DSEG14Classic-BoldItalic.ttf", false,
                  Rml::Style::FontWeight::Bold) ||
       !load_font("DSEG7Classic-BoldItalic.ttf", false,
                  Rml::Style::FontWeight::Bold) ||
       !load_font("Roboto-VariableFont_wdth_wght.ttf", true,
                  Rml::Style::FontWeight::Normal) ||
       !load_font("Roboto-Italic-VariableFont_wdth_wght.ttf", true,
                  Rml::Style::FontWeight::Normal)))
    fail("RmlUi font registration");
  auto* native_access = dynamic_cast<pulp_importer_native_nodal::NodalRmlHostAccess*>(
      host.processor());
  if (!native_access) fail("native RmlUi host access seam missing");
  // Register the source skin vocabulary before loading either fixture or an
  // external document. This makes parsing behavior honest without claiming
  // that the compatibility element implements every product action yet.
  pulp::rml::RegisterProperty("isToggle", "1", false).AddParser("number");
  pulp::rml::RegisterProperty("valueOn", "1", false).AddParser("number");
  pulp::rml::RegisterProperty("valueOff", "-1", false).AddParser("number");
  pulp::rml::RegisterProperty("frames", "128", false).AddParser("number");
  pulp::rml::RegisterProperty("speed", "0.01", false).AddParser("number");
  pulp::rml::RegisterProperty("spriteprefix", "frame", false).AddParser("string");
  pulp::rml::RegisterProperty("speedScaleShift", "0.1", false).AddParser("number");
  pulp::rml::RegisterProperty("speedScaleCtrl", "0.2", false).AddParser("number");
  pulp::rml::RegisterProperty("speedScaleAlt", "0.5", false).AddParser("number");
  pulp::rml::RegisterProperty("items-per-column", "16", false).AddParser("number");
  pulp::rml::RegisterProperty("indent-margin-left", "0", false).AddParser("length");
  pulp::rml::RegisterProperty("indent-padding-left", "0", false).AddParser("length");
  pulp::rml::RegisterProperty("stroke-width", "2dp", false).AddParser("length");
  pulp::rml::RegisterProperty("stroke-outline-width", "0dp", false).AddParser("length");
  pulp::rml::RegisterProperty("stroke-outline-color", "#000000", false).AddParser("color");
  bool compat_write_seen = false;
  int compat_write_count = 0;
  pulp::rml::CompatInstancer compat_instancer(
      [native_access, &compat_write_seen, &compat_write_count](
          const pulp_importer_rml::ControlAction& action) {
        ++compat_write_count;
        const bool accepted = native_access->rml_write_parameter(
            action.parameter, action.value);
        if (action.parameter == "Lfo2Dest") compat_write_seen = accepted;
        return accepted;
      },
      [native_access](std::string_view parameter) -> std::optional<int> {
        return native_access->rml_read_parameter(parameter);
      },
      [native_access](std::string_view id) {
        // Match the production RmlUi extension host: authored button IDs are
        // routed through the processor's button-action seam. This keeps the
        // probe from bypassing regressions in the native ID mapping.
        return native_access->rml_button_action(id);
      },
      [native_access](std::string_view group, std::string_view page) {
        if (group != "pages" || page.size() != 1 || page[0] < '0' || page[0] > '2')
          return false;
        return native_access->rml_select_page(static_cast<uint8_t>(page[0] - '0'));
      });
  for (const auto* tag : {"button", "canvas", "combo", "knob", "list", "listentry",
                          "splitter", "strokes", "tree", "treenode", "buttonhittest",
                          "combotext"})
    pulp::rml::RegisterElementInstancer(tag, &compat_instancer);
  // Keep Lua available to source-compatible skins. Product globals/actions are
  // intentionally not installed until the native product façade is complete.
  pulp::rml::InitialiseLua(core);
  auto* context = pulp::rml::CreateContext(core, "native-nodal-host", {320, 180});
  if (!context) fail("RmlUi context creation");
  pulp_importer_native_nodal::NodalRmlLuaBridge lua_bridge(*native_access);
  lua_bridge.install(core.lua_state);
  pulp::view::FrameClock frame_clock;
  pulp_importer_native_nodal::NodalRmlFrameDispatch midi_dispatch(
      frame_clock, lua_bridge, 256);

  std::array<std::vector<float>, 4> output_storage;
  std::array<float*, 4> output_channels{};
  std::array<const float*, 0> input_channels{};
  for (auto& channel : output_storage) channel.assign(64, 0.0F);
  for (size_t i = 0; i < output_channels.size(); ++i)
    output_channels[i] = output_storage[i].data();
  pulp::audio::BufferView<float> output(output_channels.data(), 4, 64);
  pulp::audio::BufferView<const float> input(nullptr, 0, 64);
  if (luaL_dostring(
          core.lua_state,
          "midi_seen = ''; "
          "midi_count = 0; "
          "midi.onNoteOn(function(note, velocity, channel) "
          "midi_seen = tostring(note) .. ':' .. tostring(velocity) .. ':' .. tostring(channel); "
          "midi_count = midi_count + 1 "
          "end); "
          "midi.onNoteOff(function(note, channel) "
          "midi_off_seen = tostring(note) .. ':' .. tostring(channel) "
          "end)") != LUA_OK)
    fail("Lua MIDI registration");
  pulp::midi::MidiBuffer midi_in;
  pulp::midi::MidiBuffer midi_out;
  if (!midi_in.add(pulp::midi::MidiEvent::note_on(1, 60, 100)))
    fail("native MIDI input setup");
  host.process(output, input, midi_in, midi_out);
  frame_clock.pump_activity(1.0F / 60.0F);
  if (luaL_dostring(core.lua_state, "assert(midi_seen == '60:100:2')") != LUA_OK)
    fail("Lua MIDI callback readback");
  midi_in.clear();
  if (!midi_in.add(pulp::midi::MidiEvent::note_on(1, 60, 0)))
    fail("native MIDI zero-velocity setup");
  host.process(output, input, midi_in, midi_out);
  frame_clock.pump_activity(1.0F / 60.0F);
  if (luaL_dostring(core.lua_state, "assert(midi_off_seen == '60:2')") != LUA_OK)
    fail("Lua MIDI zero-velocity readback");
  luaL_dostring(core.lua_state, "midi_count = 0");
  midi_in.clear();
  for (int note = 0; note != 129; ++note) {
    if (!midi_in.add(pulp::midi::MidiEvent::note_on(1, static_cast<uint8_t>(note % 128), 1)))
      fail("native MIDI overflow setup");
  }
  host.process(output, input, midi_in, midi_out);
  frame_clock.pump_activity(1.0F / 60.0F);
  if (luaL_dostring(core.lua_state, "assert(midi_count == 128)") != LUA_OK)
    fail("Lua MIDI overflow readback");
  if (!native_access->rml_select_row(0, true)) fail("native browser selection request");
  for (int block = 0; block != 32; ++block) host.process(output, input);
  auto real_snapshot = native_access->rml_snapshot();
  if (!real_snapshot) fail("native product snapshot unavailable after browser selection");
  // Exercise high-impact source controls against the real device state. Each
  // write is accepted only at the synchronous StateStore boundary; the next
  // audio block publishes the serialized dump used for readback.
  struct ProbeWrite { const char* name; int value; int (*read)(const pulp_importer_native_nodal::NodalProductModelSnapshot&); };
  const ProbeWrite writes[] = {
      {"Lfo2Dest", 6, [](const auto& s) { return s.lfo2_dest_value; }},
      {"Osc2Pitch", 84, [](const auto& s) { return s.osc2_pitch_value; }},
      {"Osc1Waveform", 2, [](const auto& s) { return s.osc1_waveform_value; }},
      {"OctaveShift", 3, [](const auto& s) { return s.octave_shift_value; }},
      {"ArpRange", 5, [](const auto& s) { return s.arp_range_value; }},
      {"FilterEnvA", 47, [](const auto& s) { return s.filter_env_attack_value; }},
      {"Lfo1Rate", 73, [](const auto& s) { return s.lfo1_rate_value; }},
      {"Lfo1Waveform", 2, [](const auto& s) { return s.lfo1_waveform_value; }},
      {"Lfo1Dest", 3, [](const auto& s) { return s.lfo1_dest_value; }},
      {"Resonance", 52, [](const auto& s) { return s.resonance_value; }},
      {"FilterType", 2, [](const auto& s) { return s.filter_type_value; }},
      {"FilterEnvAmount", 61, [](const auto& s) { return s.filter_env_amount_value; }},
      {"Cutoff", 90, [](const auto& s) { return s.cutoff_value; }},
      {"Sync", 1, [](const auto& s) { return s.sync_value; }},
      {"AmpEnvA", 11, [](const auto& s) { return s.amp_env_a_value; }},
      {"AmpEnvD", 23, [](const auto& s) { return s.amp_env_d_value; }},
      {"AmpEnvS", 101, [](const auto& s) { return s.amp_env_s_value; }},
      {"AmpEnvR", 37, [](const auto& s) { return s.amp_env_r_value; }},
      {"FilterEnvD", 29, [](const auto& s) { return s.filter_env_d_value; }},
      {"FilterEnvS", 97, [](const auto& s) { return s.filter_env_s_value; }},
      {"FilterEnvR", 41, [](const auto& s) { return s.filter_env_r_value; }},
      {"ModEnvA", 17, [](const auto& s) { return s.mod_env_a_value; }},
      {"ModEnvD", 31, [](const auto& s) { return s.mod_env_d_value; }},
      {"ModEnvLevel", 83, [](const auto& s) { return s.mod_env_level_value; }},
      {"Lfo2Rate", 67, [](const auto& s) { return s.lfo2_rate_value; }},
      {"Lfo1Level", 58, [](const auto& s) { return s.lfo1_level_value; }},
      {"Osc2Waveform", 3, [](const auto& s) { return s.osc2_waveform_value; }},
      {"Osc2PitchFine", 75, [](const auto& s) { return s.osc2_pitch_fine_value; }},
      {"FmDepth", 49, [](const auto& s) { return s.fm_depth_value; }},
      {"PulseWidth", 64, [](const auto& s) { return s.pulse_width_value; }},
      {"Mix", 88, [](const auto& s) { return s.mix_value; }},
      {"Gain", 109, [](const auto& s) { return s.gain_value; }},
      {"FilterKeytrack", 2, [](const auto& s) { return s.filter_keytrack_value; }},
      {"FilterVelocity", 1, [](const auto& s) { return s.filter_velocity_value; }},
      {"Distortion", 1, [](const auto& s) { return s.distortion_value; }},
      {"Auto", 3, [](const auto& s) { return s.auto_value; }},
      {"ModEnvDest", 4, [](const auto& s) { return s.mod_env_dest_value; }},
      {"Osc2Keytrack", 1, [](const auto& s) { return s.osc2_keytrack_value; }},
      {"Portamento", 39, [](const auto& s) { return s.portamento_value; }},
      {"VoiceMode", 2, [](const auto& s) { return s.voice_mode_value; }},
      {"Unison", 1, [](const auto& s) { return s.unison_value; }},
      {"ModWheelDest", 3, [](const auto& s) { return s.modwheel_dest_value; }},
  };
  for (const auto& write : writes) {
    if (!native_access->rml_write_parameter(write.name, write.value))
      fail("native product parameter write rejected");
    host.process(output, input);
    real_snapshot = native_access->rml_snapshot();
    if (!real_snapshot || write.read(*real_snapshot) != write.value)
      fail("native product parameter serialized readback failed");
  }
  if (native_access->rml_write_parameter("UnknownParameter", 1) ||
      native_access->rml_write_parameter("Sync", 2))
    fail("unsupported or out-of-range parameter write accepted");
  constexpr std::array<std::pair<const char*, int>, 26> sensitivity_writes{{
      {"o2_pitch_sens", -11}, {"o2_pitch_fine_sens", 12}, {"mix_sens", -23},
      {"cutoff_sens", 31}, {"resonance_sens", -37}, {"filter_env_amount_sens", 43},
      {"pw_sens", -47}, {"fm_depth_sens", 53}, {"filter_env_a_sens", -59},
      {"filter_env_d_sens", 61}, {"filter_env_s_sens", -67}, {"filter_env_r_sens", 71},
      {"amp_env_a_sens", -73}, {"amp_env_d_sens", 79}, {"amp_env_s_sens", -83},
      {"amp_env_r_sens", 89}, {"portamento_sens", -91}, {"gain_sens", 97},
      {"mod_env_a_sens", -101}, {"mod_env_d_sens", 103}, {"mod_env_level_sens", -107},
      {"lfo1_rate_sens", 109}, {"lfo1_level_sens", -113}, {"lfo2_rate_sens", 117},
      {"arp_range_sens", -121}, {"mix_secondary", 77}}};
  for (const auto& write : sensitivity_writes) {
    if (!native_access->rml_write_parameter(write.first, write.second))
      fail("sensitivity parameter write rejected");
    host.process(output, input);
    const auto value = native_access->rml_read_parameter(write.first);
    if (!value || *value != write.second)
      fail("sensitivity serialized readback failed");
  }
  if (native_access->rml_write_parameter("o2_pitch_sens", -129) ||
      native_access->rml_write_parameter("o2_pitch_sens", 128) ||
      native_access->rml_read_parameter("not_a_parameter"))
    fail("sensitivity typed negative accepted");
  auto part_model = context->CreateDataModel("partCurrent");
  auto patch_model = context->CreateDataModel("patchmanager");
  if (!part_model || !patch_model) fail("RmlUi data model creation");

  int observed = initial;
  bool rml_write_seen = false;
  int rml_write_count = 0;
  Rml::ElementDocument* document = nullptr;
  std::function<bool(int)> write_lfo2_dest = [&](int value) {
    ++rml_write_count;
    rml_write_seen = native_access->rml_write_lfo2_dest(value);
    return rml_write_seen;
  };
  pulp_importer_rml::ProductDataModelPublisher publisher(
      core, part_model, patch_model, write_lfo2_dest,
      [&document] {
        if (document) sync_compat_controls(document);
      });
  if (!publisher.bind()) fail("RmlUi product model binding");
  pulp_importer_rml::DirectFields fields;
  fields.part_current = real_snapshot->part;
  fields.lfo2_dest_value = real_snapshot->lfo2_dest_value;
  fields.patch_name = real_snapshot->patch_name;
  fields.patch_datasource = real_snapshot->patch_datasource;
  fields.patch_categories = real_snapshot->patch_categories;
  fields.patch_tags = real_snapshot->patch_tags;
  fields.status = real_snapshot->status;
  if (!publisher.apply(fields)) fail("snapshot publication");
  for (const auto name : {"part", "Lfo2Dest_value", "Lfo2Dest_text", "patchName",
                          "patchDatasource", "patchCategories", "patchTags", "status"})
    publisher.dirty(name);

  document = context->LoadDocument(document_name.generic_string());
  if (!document) {
    if (external_skin)
      {
        std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external document did not load\n";
        lua_bridge.uninstall();
        pulp::rml::Shutdown(core);
        return 13;
      }
    fail("document load after snapshot publication");
  }
  document->Show();
  sync_compat_controls(document);
  renderer.begin_frame();
  if (!context->Update() || !context->Render() || !renderer.ok()) {
    if (external_skin) {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external document rendered with unresolved product actions\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    } else {
      fail("RmlUi document update/render");
    }
  }
  if (external_skin) {
    // Exercise every source-authored `param` + `valueOn` button in the
    // unchanged document. This catches an alias, range, or hit/action bridge
    // gap that a four-control smoke test can miss, while the native host
    // remains the sole authority for the readback.
    std::vector<Rml::Element*> parameter_buttons;
    collect_parameter_buttons(document, parameter_buttons);
    std::vector<std::string> action_failures;
    for (auto* button : parameter_buttons) {
      const auto parameter = button->GetAttribute<Rml::String>("param", "");
      const auto encoded = button->GetAttribute<Rml::String>("valueOn", "");
      int expected = 0;
      const auto parsed = std::from_chars(encoded.data(),
                                          encoded.data() + encoded.size(), expected);
      compat_write_seen = false;
      compat_write_count = 0;
      const bool dispatched = button->DispatchEvent("click", {});
      host.process(output, input);
      const auto value = native_access->rml_read_parameter(parameter);
      const bool valid = parsed.ec == std::errc{} &&
                         parsed.ptr == encoded.data() + encoded.size();
      const bool accepted = button->HasAttribute("data-action-accepted");
      if (!valid || !dispatched || compat_write_count != 1 ||
          !value || *value != expected) {
        if (action_failures.size() < 4)
          std::cerr << "NODAL_RML_EXTERNAL_ACTION_DEBUG parameter=" << parameter
                    << " expected=" << expected << " dispatched=" << (dispatched ? 1 : 0)
                    << " accepted=" << (accepted ? 1 : 0)
                    << " writes=" << compat_write_count << " readback="
                    << (value ? std::to_string(*value) : "none") << " valid="
                    << (valid ? 1 : 0) << "\n";
        action_failures.push_back(std::string(parameter) + "=" + std::string(encoded));
      }
    }
    if (!action_failures.empty()) {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED parameter action sweep failed count="
                << action_failures.size() << " total=" << parameter_buttons.size() << "\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    // Let the asynchronous worker drain the final parameter-state transaction
    // before exercising momentary product actions. This mirrors a host's
    // ordinary callback cadence and avoids coalescing a full state dump with
    // a button SysEx in the same worker slot.
    for (int block = 0; block != 64; ++block) {
      host.process(output, input);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // Regression: two momentary gestures can arrive before the next audio
    // callback.  They must be serialized through the bounded worker handoff;
    // the second gesture must not disappear behind the first or behind the
    // ordinary state traffic drained above.
    auto* burst_panic = document->GetElementById("Panic");
    auto* burst_arp_hold = document->GetElementById("ArpHold");
    auto* burst_preset_next = document->GetElementById("PresetNext");
    if (!burst_panic || !burst_arp_hold ||
        !burst_panic->DispatchEvent("click", {}) ||
        !burst_arp_hold->DispatchEvent("click", {}) ||
        !burst_preset_next || !burst_preset_next->DispatchEvent("click", {}) ||
        burst_panic->GetAttribute<Rml::String>("data-action-accepted", "") != "1" ||
        burst_arp_hold->GetAttribute<Rml::String>("data-action-accepted", "") != "1" ||
        burst_preset_next->GetAttribute<Rml::String>("data-action-accepted", "") != "1") {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED momentary burst rejected\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    const auto burst_feedback_before = native_access->rml_arp_hold_feedback_generation();
    bool burst_feedback_changed = false;
    for (int block = 0; block != 2048; ++block) {
      host.process(output, input);
      if (native_access->rml_arp_hold_feedback_generation() != burst_feedback_before) {
        burst_feedback_changed = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!burst_feedback_changed) {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED momentary burst lost ArpHold\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    for (const auto* id : {"Panic", "ArpHold", "ArpEnabled", "VMMAP", "Program",
                           "Performance", "PerfSlotActiveA", "PerfSlotActiveB",
                           "PerfSlotActiveC", "PerfSlotActiveD", "button_1_main",
                           "button_2_browser", "button_3_perf"}) {
      auto* button = document->GetElementById(id);
      const bool arp_hold = std::string_view(id) == "ArpHold";
      const bool tab_button = std::string_view(id) == "button_1_main" ||
                              std::string_view(id) == "button_2_browser" ||
                              std::string_view(id) == "button_3_perf";
      const bool arp_hold_before = arp_hold && native_access->rml_arp_hold_lit();
      const auto arp_feedback_before = arp_hold
          ? native_access->rml_arp_hold_feedback_generation() : 0;
      if (!button || !button->DispatchEvent("click", {}) ||
          (tab_button
               ? button->GetAttribute<Rml::String>("data-tab-accepted", "") != "1"
               : button->GetAttribute<Rml::String>("data-action-accepted", "") != "1")) {
        std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED product button action rejected id="
                  << id << "\n";
        document->Close();
        lua_bridge.uninstall();
        pulp::rml::Shutdown(core);
        return 13;
      }
      if (arp_hold) {
        bool changed = false;
        // The operator feedback arrives through the emulated device's MIDI
        // feedback path.  Match the bounded wait used by the direct native
        // adapter probe; eight blocks was an accidental timing assumption
        // and could reject a valid external skin action on a busy emulator.
        for (int block = 0; block != 1024; ++block) {
          host.process(output, input);
          if (native_access->rml_arp_hold_feedback_generation() != arp_feedback_before) {
            changed = true;
            break;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!changed) {
          std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED arp hold feedback did not change\n";
          document->Close();
          lua_bridge.uninstall();
          pulp::rml::Shutdown(core);
          return 13;
        }
      }
      if (std::string_view(id).rfind("PerfSlotActive", 0) == 0) {
        const auto expected_part = static_cast<uint8_t>(id[14] - 'A');
        const auto actual_part = native_access->rml_selected_part();
        if (actual_part != expected_part) {
          std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED part action readback rejected id="
                    << id << " expected=" << (id[14] - 'A') << " actual="
                    << static_cast<int>(actual_part) << "\n";
          document->Close();
          lua_bridge.uninstall();
          pulp::rml::Shutdown(core);
          return 13;
        }
      }
      if (std::string_view(id).rfind("button_", 0) == 0) {
        const auto expected_page = static_cast<uint8_t>(id[7] - '1');
        if (native_access->rml_page() != expected_page) {
          std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED page action readback rejected id="
                    << id << " expected=" << static_cast<int>(expected_page)
                    << " actual=" << static_cast<int>(native_access->rml_page()) << "\n";
          document->Close();
          lua_bridge.uninstall();
          pulp::rml::Shutdown(core);
          return 13;
        }
      }
    }
    compat_write_seen = false;
    compat_write_count = 0;
    auto* lfo2_selector = document->GetElementById("Lfo2Dest_LFO2_OSC1+2");
    const bool dispatched = lfo2_selector && lfo2_selector->DispatchEvent("click", {});
    if (!lfo2_selector || !dispatched || !compat_write_seen || compat_write_count != 1) {
      std::cerr << "NODAL_RML_EXTERNAL_ACTION_DEBUG dispatched=" << (dispatched ? 1 : 0)
                << " callback=" << (compat_write_seen ? 1 : 0)
                << " count=" << compat_write_count
                << "\n";
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external Lfo2Dest action rejected\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    host.process(output, input);
    const auto action_snapshot = native_access->rml_snapshot();
    if (!action_snapshot || action_snapshot->lfo2_dest_value != 4) {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external Lfo2Dest readback failed\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    // Exercise the second allowlisted product write directly through the same
    // native host seam. The value is read back from the serialized device dump;
    // no fixture model or synthetic default can satisfy this check.
    if (!native_access->rml_write_cutoff(91)) {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external Cutoff write rejected\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    host.process(output, input);
    const auto cutoff_snapshot = native_access->rml_snapshot();
    if (!cutoff_snapshot || cutoff_snapshot->cutoff_value != 91) {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external Cutoff readback failed\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    const auto browser_before = native_access->rml_selection();
    auto* preset_next = document->GetElementById("PresetNext");
    if (!preset_next || !preset_next->DispatchEvent("click", {}) ||
        preset_next->GetAttribute<Rml::String>("data-action-accepted", "") != "1") {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external PresetNext action rejected\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    for (int block = 0; block != 32; ++block) host.process(output, input);
    const auto browser_after = native_access->rml_selection();
    const auto browser_snapshot = native_access->rml_snapshot();
    if (!browser_snapshot || browser_after.generation == browser_before.generation) {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external PresetNext readback failed\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    const auto browser_prev_before = browser_after;
    auto* preset_prev = document->GetElementById("PresetPrev");
    if (!preset_prev || !preset_prev->DispatchEvent("click", {}) ||
        preset_prev->GetAttribute<Rml::String>("data-action-accepted", "") != "1") {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external PresetPrev action rejected\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    for (int block = 0; block != 32; ++block) host.process(output, input);
    const auto browser_prev_after = native_access->rml_selection();
    if (browser_prev_after.generation == browser_prev_before.generation) {
      std::cerr << "NODAL_RML_EXTERNAL_UNVERIFIED external PresetPrev readback failed\n";
      document->Close();
      lua_bridge.uninstall();
      pulp::rml::Shutdown(core);
      return 13;
    }
    std::cout << "NODAL_RML_EXTERNAL_SKIN_ACTIONS_PASS assets=provider fonts=registered"
                 " product_models=published render=pass actions=all_parameter_buttons_verified"
                 " product_buttons=Panic_ArpHold_ArpEnabled_VMMAP_modes_parts_pages_verified"
                 " browser=PresetNext_PresetPrev_verified\n";
    document->Close();
    lua_bridge.uninstall();
    pulp::rml::Shutdown(core);
    return 0;
  }
  auto* write_button = document->GetElementById("write");
  auto* bare_write_button = document->GetElementById("bare-write");
  auto* wrong_part_write_button = document->GetElementById("wrong-part-write");
  auto* action_button = document->GetElementById("lfo2-action");
  auto* zero_action = document->GetElementById("lfo2-zero");
  if (!external_skin &&
      (!action_button || !zero_action ||
       action_button->GetAttribute<Rml::String>("value", "") !=
           std::to_string(real_snapshot->lfo2_dest_value).c_str() ||
       action_button->IsPseudoClassSet("checked") !=
           (real_snapshot->lfo2_dest_value == 4) ||
       zero_action->GetAttribute<Rml::String>("value", "") !=
           std::to_string(real_snapshot->lfo2_dest_value).c_str() ||
       zero_action->IsPseudoClassSet("checked") !=
           (real_snapshot->lfo2_dest_value == 0)))
    fail("source selector state did not sync from authoritative snapshot");
  compat_write_seen = false;
  compat_write_count = 0;
  // The compatibility listener stops immediate propagation after handling a
  // declarative assignment, so RmlUi reports the event as not propagating.
  // The host write and its exactly-once count are the meaningful result here.
  if (write_button) write_button->DispatchEvent("click", {});
  if (!write_button || !compat_write_seen || compat_write_count != 1)
    fail("RmlUi click did not route Lfo2Dest write");
  compat_write_seen = false;
  compat_write_count = 0;
  if (bare_write_button) bare_write_button->DispatchEvent("click", {});
  if (!bare_write_button || !compat_write_seen || compat_write_count != 1)
    fail("bare RmlUi click did not route Lfo2Dest write");
  compat_write_seen = false;
  compat_write_count = 0;
  if (!wrong_part_write_button || !wrong_part_write_button->DispatchEvent("click", {}) ||
      compat_write_seen || compat_write_count != 0 ||
      wrong_part_write_button->HasAttribute("data-action-accepted"))
    fail("qualified RmlUi click escaped current-part boundary");
  compat_write_seen = false;
  compat_write_count = 0;
  if (!action_button || !action_button->DispatchEvent("click", {}) ||
      !compat_write_seen || compat_write_count != 1 ||
      action_button->GetAttribute<Rml::String>("value", "") != "4" ||
      !action_button->IsPseudoClassSet("checked"))
  {
    fail("source param/valueOn action did not route authoritative write");
  }
  compat_write_seen = false;
  compat_write_count = 0;
  if (!action_button->DispatchEvent("click", {}) || !compat_write_seen || compat_write_count != 1 ||
      action_button->GetAttribute<Rml::String>("value", "") != "4" ||
      !action_button->IsPseudoClassSet("checked"))
    fail("source positive-only selector toggled off on repeated click");
  compat_write_seen = false;
  compat_write_count = 0;
  if (!zero_action || !zero_action->DispatchEvent("click", {}) ||
      !compat_write_seen || compat_write_count != 1 ||
      zero_action->GetAttribute<Rml::String>("value", "") != "0" ||
      !zero_action->IsPseudoClassSet("checked"))
    fail("source valueOn=0 selector did not remain checked");
  // Product writes enter the StateStore synchronously, then reach the
  // serialized device snapshot at the audio boundary. Read the selector
  // back only after that boundary; otherwise the reader is correctly still
  // reporting the previous device value.
  host.process(output, input);
  sync_compat_controls(document);
  if (action_button->GetAttribute<Rml::String>("value", "") != "0" ||
      action_button->IsPseudoClassSet("checked") ||
      zero_action->GetAttribute<Rml::String>("value", "") != "0" ||
      !zero_action->IsPseudoClassSet("checked"))
    fail("source selectors did not follow authoritative 4-to-0 readback");
  if (!write_lfo2_dest(4)) fail("authoritative restore after selector transition");
  if (write_lfo2_dest(9)) fail("invalid Lfo2Dest write was accepted");

  const int target = 4;
  if (!publisher.part_handle()) fail("part model handle missing");
  if (!publisher.patch_handle()) fail("patch model handle missing");
  if (target < 0 || target > 8) fail("invalid baseline");
  for (int block = 0; block != 128; ++block) {
    host.process(output, input);
    const auto state = host.processor()->serialize_plugin_state();
    const auto decoded = pulp_importer_native_nodal::nodal_decode_midi_state(state);
    if (decoded.error == pulp_importer_native_nodal::NodalMidiStateError::None &&
        decoded.dsp.size() >= n2x::g_multiDumpSize) {
      n2x::State::MultiDump multi{};
      std::copy_n(decoded.dsp.begin(), std::min(decoded.dsp.size(), multi.size()), multi.begin());
      n2x::State::SingleDump single{};
      n2x::State::extractSingleFromMulti(single, multi, 0);
      observed = static_cast<int>(n2x::State::getSingleParam(
          single, n2x::Lfo2Dest, 0));
      if (observed == target) break;
    }
  }
  if (observed != target) fail("authoritative Lfo2Dest write did not reach processor path");
  if (static_cast<int>(host.state().get_value(lfo_id) + 0.5F) != target)
    fail("StateStore readback diverged from serialized processor state");
  fields.lfo2_dest_value = observed;
  if (!publisher.apply(fields) || !publisher.dirty("Lfo2Dest_value"))
    fail("authoritative readback publication");
  if (luaL_dostring(core.lua_state,
                    "assert(params.get('Lfo2Dest_value') >= 0)"))
    fail("Lua params bridge readback");

  const auto selected_token = native_access->rml_selection();
  if (!selected_token.value) fail("native selection token missing");
  native_access->rml_deselect();
  sync_compat_controls(document);
  if (action_button->GetAttribute<Rml::String>("value", "") != "" ||
      action_button->IsPseudoClassSet("checked") ||
      zero_action->GetAttribute<Rml::String>("value", "") != "" ||
      zero_action->IsPseudoClassSet("checked"))
    fail("source selectors retained stale state after deselection");
  const auto cleared_token = native_access->rml_selection();
  if (cleared_token.value || cleared_token.generation == selected_token.generation ||
      native_access->rml_snapshot())
    fail("native browser deselection did not invalidate the snapshot");
  if (native_access->rml_write_lfo2_dest(2))
    fail("native Rml write accepted after deselection");

  document->Close();
  lua_bridge.uninstall();
  pulp::rml::Shutdown(core);
  std::cout << "NODAL_RML_HOST_PROBE_PASS processor_rom=1 snapshot_before_load=1"
               " lfo2dest_readback=1\n";
  return 0;
}
