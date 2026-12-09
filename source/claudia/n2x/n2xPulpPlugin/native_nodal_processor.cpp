#include "nodal_test_hooks.hpp"
#include "nodal_default_patch_name.hpp"
#include "nodal_rml_combo_text.hpp"
#include "nodal_sens_id.hpp"
#include "nodal_midi_state.hpp"
#include "nodal_midi_learn_runtime.hpp"
#include "nodal_param_regions.hpp"
#include "nodal_region_menu.hpp"
#include <pulp/platform/clipboard.hpp>
#if defined(NODAL_PATCH_MANAGER)
#include "nodal_dialogs.hpp"
#endif
#include "nodal_bootstrap_state.hpp"
#include "nodal_control_audit.hpp"
#include "nodal_multi_state.hpp"
#include "nodal_applied_state.hpp"
#include "nodal_lifecycle_state.hpp"
#include "nodal_skin_variable_config.hpp"
#include "nodal_physical_midi.hpp"
#include "nodal_sysex_ingress.hpp"
#include "nodal_focus_bindings.hpp"
#include <pulp/format/processor.hpp>
#include <pulp/midi/buffer.hpp>
#include <pulp/midi/device.hpp>
#include <pulp/runtime/trace.hpp>
#include <pulp/view/design_frame_view.hpp>
#include <pulp/view/frame_clock.hpp>
#include <pulp/view/ui_components.hpp>
#include <pulp/view/pointer_dispatch.hpp>
#include "nodal_ui_manifest.hpp"
#include "nodal_performance_manifest.hpp"
#include "nodal_knob_sprite.hpp"
#include "nodal_button_sprite.hpp"
#include "nodal_panel_sprites.hpp"
#include "nodal_page_assets.hpp"
#include "nodal_skin_svg.hpp"
#include "nodal_background_load.hpp"
#include "nodal_preset_catalog.hpp"
#include "nodal_browser_preferences.hpp"
#include "nodal_product_version.hpp"
#include "nodal_panel_protocol.hpp"
#include "nodal_rom_selector.hpp"
#include "nodal_store_button.hpp"
#include "nodal_store_selection.hpp"
#include "nodal_store_service.hpp"
#include "nodal_pull_rate.hpp"
#include "nodal_engine_settings.hpp"
#include "nodal_engine_config.hpp"
#include "nodal_engine_state.hpp"
#include "nodal_output_gain.hpp"
#include "nodal_panic.hpp"
#include "nodal_routing_matrix.hpp"
#include "nodal_midi_carry.hpp"
#include "synthLib/resamplerInOut.h"
#include <pulp/audio/workgroup.hpp>
#include "nodal_wake_signal.hpp"
#include "nodal_workgroup.hpp"
#include <pulp/format/audio_workgroup_client.hpp>
#include "nodal_store_snapshot.hpp"
#include "nodal_admission.hpp"
#include "nodal_feedback.hpp"
#include "nodal_feedback_queue.hpp"
#include "nodal_feedback_sysex.hpp"
#include "nodal_store_capture.hpp"
#include "nodal_rml_host_access.hpp"
#include "nodal_device_midi_router.hpp"
#if defined(NODAL_PATCH_MANAGER)
#include "nodal_patch_manager.hpp"
#include "nodal_settings.hpp"
#include "jucePluginLib/patchdb/datasource.h"
#endif
#include "nodal_rml_midi_queue.hpp"
#if defined(NODAL_PULP_RMLUI_PRODUCTION)
#include "nodal_rml_production.hpp"
#include "nodal_resize_grip.hpp"
#endif
#include "nodal_store_parameter_patch.hpp"
#include "nodal_host_routing.hpp"
#include "browser_selection_state.h"
#include "n2xLib/n2xdevice.h"
#include "n2xLib/n2xmiditypes.h"
#include "dsp56kBase/logging.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <deque>
#include <fstream>
#include <filesystem>
#include <limits>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <set>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <dlfcn.h>
#include <pthread.h>
#endif

namespace pulp_importer_native_nodal {

namespace {

// One alias table for the source RML's performance names (FilterEnvTrigger,
// AmpEnvTrigger, Morf, NoteNumber) shared with the combo text path, so a name
// that renders cannot fail to read.
std::string nodal_performance_parameter_id(std::string_view parameter) {
  return nodal_rml_performance_id(parameter);
}

}  // namespace

// button_round.png is a 70dp sprite.  Its authored indicator is centered at
// the half-pixel 34.5dp (the same center used by the original RML renderer),
// rather than at the geometric 35dp midpoint.  Keeping this source-derived
// value explicit prevents fitted editors from accumulating a visible
// down/right LED drift after the sprite is scaled.
constexpr float kNodalButtonSpriteCenter = 34.5f / 70.0f;

float nodal_button_sprite_center(float extent) {
  return extent * kNodalButtonSpriteCenter;
}

void draw_nodal_led(pulp::canvas::Canvas& canvas, float cx, float cy,
                    float frame_size, bool lit) {
  canvas.draw_image_from_static_data_rect(
      kNodalButtonSpritePng, kNodalButtonSpritePngSize,
      0.0f, lit ? 70.0f : 0.0f, 70.0f, 70.0f,
      cx - frame_size * 0.5f, cy - frame_size * 0.5f,
      frame_size, frame_size);
}

struct NodalPerformanceEvent {
  uint8_t route = 0;
  uint8_t value = 0;
};

// A single-part parameter cannot use the ordinary MIDI CC path. Keep its
// destination explicit so the worker can apply it after the host callback
// hands ownership of the event slot over. The event carries the selected part
// captured on the audio callback; the worker must not retag it later.
enum class NodalPartControlKind : uint8_t { Parameter, PackedSync, PackedRing, PackedDistortion, FilterType, Sensitivity };

// Fixed-size, explicit-part native UI event. It is staged on the realtime
// callback and lowered to State::createPartCC on the worker thread.
struct NodalPartControlEvent {
  uint8_t part = 0;
  uint8_t cc = 0;
  uint8_t value = 0;
  synthLib::MidiEventSource source = synthLib::MidiEventSource::Editor;
  NodalPartControlKind kind = NodalPartControlKind::Parameter;
  uint8_t raw_param = 0;
  // The edit clock time of the user edit this event carries (an editor
  // parameter's or a host write's), or 0 when it is not a user edit. A patch
  // recall requested later replaces it (drop_edits_superseded_by_recall).
  uint64_t edit_clock = 0;
};

struct NodalPatchEvent {
  // Browser rows are resolved on the worker from the current serialized state.
  // Keep this wider than the historical 8-bit row so imported banks do not
  // alias a row with an action sentinel when they exceed 245 entries.
  uint8_t part = 0;
  uint32_t row = 0;
  bool program_mode = true;
};

// A Browser recall changes the emulator state on the worker thread. Keep the
// corresponding host-facing values in a bounded, preallocated message so the
// audio callback can publish them through StateStore::set_value_rt(). The
// selected single is intentionally tagged with its destination part: a user
// can switch A-D while a worker recall is still in flight, and applying a
// snapshot for the wrong part would make the visible controls lie.
struct NodalParameterSnapshot {
  uint8_t part = 0;
  uint64_t generation = 0;
  uint64_t admission_sequence = 0;
  bool feedback_valid = false;
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>,
             kNodalUiManifest.size()> ui_baselines{};
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>,
             kNodalPerformanceManifest.size()> performance_baselines{};
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>, 4>
      slot_active_baselines{};
  std::optional<pulp::state::ParameterFeedbackBaseline> ring_mod_baseline;
  std::optional<pulp::state::ParameterFeedbackBaseline> master_volume_baseline;
  std::array<float, kNodalUiManifest.size()> ui{};
  std::array<float, kNodalPerformanceManifest.size()> performance{};
  std::array<float, 4> slot_active{};
  float ring_mod = 0.0f;
  float master_volume = std::numeric_limits<float>::quiet_NaN();
  // Every host-visible parameter, read from the same multi dump: all four
  // parts plus the performance values. Published with its own baselines so a
  // host or editor write made after admission is never overwritten.
  std::array<float, kNodalHostSurface.size()> host{};
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>,
             kNodalHostSurface.size()> host_baselines{};
};

struct NodalFeedbackMetadata {
  uint64_t admission_sequence = 0;
  uint64_t generation = 0;
  uint8_t part = 0;
  bool valid = false;
  uint8_t domains = 0;
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>,
             kNodalUiManifest.size()> ui_baselines{};
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>,
             kNodalPerformanceManifest.size()> performance_baselines{};
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>, 4>
      slot_active_baselines{};
  std::optional<pulp::state::ParameterFeedbackBaseline> ring_mod_baseline;
  std::optional<pulp::state::ParameterFeedbackBaseline> master_volume_baseline;
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>,
             kNodalHostSurface.size()> host_baselines{};
};

static_assert(n2x::g_singleDumpSize == 139 && n2x::g_multiDumpSize == 715 &&
              n2x::g_nameLength == 10);

using NodalFeedbackCapture = void (*)(void*, NodalFeedbackMetadata&, uint8_t,
                                      uint8_t, uint64_t, uint64_t) noexcept;

namespace {
// The host editor opens at 1137x598 logical pixels (its 100 % scale).  Keep the authored 2275x1197
// skin in one design space, but fit that space directly into the reported
// editor bounds.  The previous 1680x884 scale made DesignFrameView's preferred
// panel twice as large as the host editor, so REAPER displayed a clipped
// lower portion of the Performance page.
// Leave a small fit margin. The authored skin has glyphs whose ink extends
// outside their line boxes at the document edges; an exact height fit makes
// RmlUi clip the top header and footer descenders in compact hosts.
constexpr float kNodalUiScale = 1.0f;

// These authored controls belong to the RML root, outside page_1_main.
// Share this scope between layout, painting and pointer dispatch.
constexpr bool nodal_is_footer_control(std::string_view id) {
  return id == "portamento" || id == "portamento_sens" || id == "auto" ||
         id == "voice_mode" || id == "unison" || id == "octave_shift" ||
         id == "modwheel_dest";
}

// The Browser retains a finite catalog so its shared selection state and
// worker-side lookup remain bounded. This is large enough for complete Nord
// banks and leaves action rows outside the normal selection range; filesystem
// scanning itself remains off the audio thread.
std::atomic<int> g_nodal_page{0};
std::atomic<bool> g_nodal_lfo2_panel_visible{false};
std::atomic<uint8_t> g_nodal_selected_part{0};
std::atomic<uint8_t> g_nodal_arp_hold_mask{0};
std::atomic<uint64_t> g_nodal_arp_hold_feedback_generation{0};
std::array<std::atomic<uint8_t>, 4> g_nodal_midi_channels{};
// DesignFrameView builds custom controls synchronously in create_view().
// Bind Browser clicks to that view's processor, rather than broadcasting a
// selected dump to every active plug-in instance in this process.
thread_local std::atomic<uint64_t>* g_nodal_build_patch_request = nullptr;
thread_local std::atomic<uint32_t>* g_nodal_build_actions = nullptr;
thread_local std::atomic<bool>* g_nodal_build_vm_map_mode = nullptr;
thread_local std::atomic<bool>* g_nodal_build_program_mode = nullptr;
thread_local std::shared_ptr<struct NodalStoreInstanceContext>
    g_nodal_build_store_context;
std::mutex g_nodal_preset_mutex;
std::vector<NodalPreset> g_nodal_presets;
std::vector<std::size_t> g_nodal_visible_presets;
std::filesystem::path g_nodal_preset_directory;
std::filesystem::file_time_type g_nodal_preset_directory_mtime{};
bool g_nodal_presets_loaded = false;
std::atomic<uint64_t> g_nodal_catalog_generation{0};
// Legacy shared visual mode; the action and audio command itself is routed
// through the owning processor below. This remains for existing overlay
// visibility until page state is fully per-instance.
std::atomic<bool> g_nodal_vm_map_mode{false};

class NodalPatchNameLabel;

struct NodalStoreInstanceContext final {
  explicit NodalStoreInstanceContext(std::filesystem::path root)
      : service(std::make_shared<NodalStoreService>(std::move(root) / "LocalStorage")) {}

  std::shared_ptr<NodalStoreService> service;
  NodalStoreSelectionState selection;
  // Locked and linked parameter regions of this instance: the editor changes
  // them, the worker applies them.
  NodalRegionState regions;
  NodalStoreRevisionLedger revisions;
  std::mutex capture_mutex; // UI capture versus processor teardown only.
  std::function<void(NodalStoreMenuEntry&)> capture_command;
  std::atomic<uint64_t> generation{0};
  // Browser selection and LCD text are instance state. Keeping them beside
  // the Store service prevents a Store completion in one plugin instance from
  // changing another instance's visible Browser row.
  std::atomic<int> patch_selection{-1};
  std::atomic<uint64_t> label_generation{0};
  std::mutex patch_name_mutex;
  std::string active_patch_name;
  std::mutex patch_name_label_mutex;
  NodalPatchNameLabel* patch_name_label = nullptr;
  std::string admission_error; // UI thread only.
  mutable std::mutex rml_store_menu_mutex;
  std::vector<NodalStoreMenuEntry> rml_store_menu_entries;
  // The dump the patch database activated, handed to the worker with a
  // kNodalPatchActionDatabase request; the latest one wins.
  struct DatabaseActivation {
    std::vector<uint8_t> sysex;
    uint8_t part = 0;
    NodalStoreSelection identity;
  };
  std::mutex db_activation_mutex;
  std::optional<DatabaseActivation> db_activation;
  // revisions.clock() when the latest patch recall was requested. An edit
  // marked at or before it was made before that recall, and the recall
  // replaces it even when both reach the device in one audio block.
  std::atomic<uint64_t> recall_edit_clock{0};
  // revisions.tick() when the host last wrote each host-surface parameter.
  // The audio thread copies a host write into the editor a block later; it
  // carries this time so the recall ordering above sees when the host wrote.
  std::array<std::atomic<uint64_t>, kNodalHostSurface.size()> host_written_at{};
};

// Index of a host-surface parameter ID in kNodalHostSurface, or -1. Built on
// the first call; define_parameters() makes that call, so a parameter
// listener never builds it.
inline int nodal_host_surface_index(uint32_t id) {
  static const auto sorted = [] {
    std::array<std::pair<uint32_t, int>, kNodalHostSurface.size()> table{};
    for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k)
      table[k] = {kNodalHostSurface[k].id, static_cast<int>(k)};
    std::sort(table.begin(), table.end());
    return table;
  }();
  const auto it = std::lower_bound(sorted.begin(), sorted.end(), std::pair<uint32_t, int>{id, -1});
  return it != sorted.end() && it->first == id ? it->second : -1;
}

void request_nodal_patch_name_repaint(
    const std::shared_ptr<NodalStoreInstanceContext>& context);

// Physical MIDI routing used by the source Performance page.  This is kept
// separate from host MIDI: host events still arrive through Processor::process,
// while selected CoreMIDI input events are queued here for the worker bridge.


thread_local NodalPhysicalMidi* g_nodal_build_midi_manager = nullptr;
// UI commands that are not StateStore parameters (hold, preset navigation,
// load/store, and VM map) still need a real processor hand-off.  Keep this a
// bounded, lock-free edge channel: one bit per command, consumed once per
// audio block.  The controls remain visually local to the native overlay.
enum NodalAction : uint32_t {
  kActionArpHold = 1u << 0,
  kActionArpEnabled = 1u << 1,
  kActionVmMap = 1u << 2,
  kActionPresetPrevious = 1u << 3,
  kActionPresetNext = 1u << 4,
  kActionLoadProgram = 1u << 5,
  kActionLoadPerformance = 1u << 6,
  kActionStore = 1u << 7,
  kActionPanic = 1u << 8,
};
// 0 = missing, 1 = invalid, 2 = initialized. This is separate from the
// footer text so a visible filename cannot be mistaken for a loaded device.
std::atomic<uint8_t> g_nodal_rom_status{0};
// Resolved once during prepare(), never by the paint path.  ROM discovery can
// inspect directories and validate candidate images, so doing it per frame
// would turn a footer repaint into avoidable UI latency.
std::mutex g_nodal_rom_display_mutex;
std::string g_nodal_rom_display_name;
constexpr char kNodalProductVersion[] = NODAL_PRODUCT_VERSION;

// Hosts do not inherit the shell environment used by the standalone probes.
// Resolve the bundled ROM beside the loaded plug-in when PULP_NODAL_ROM is
// absent, while retaining the environment override for development probes.
// Gearmulator's n2x::RomLoader searches flat (non-recursive) .bin files of the
// exact device size in its public ROM folder and module directories. Keep that
// fallback here as well: a host may load an AU from a copied bundle while the
// user keeps the firmware in the established public ROM folder. The search is
// performed during prepare(), off the audio callback.
constexpr std::uintmax_t kNodalRomSize = 524288;

std::string nodal_rom_in_directory(const std::filesystem::path& directory) {
  std::error_code error;
  if (!std::filesystem::is_directory(directory, error)) return {};

  // Prefer the authored product name when more than one exact-size image is
  // present. The original loader accepts any valid image; deterministic order
  // keeps the native footer and device selection stable across hosts.
  const auto preferred = directory / "nord_lead_2x.bin";
  std::vector<std::filesystem::path> candidates;
  if (std::filesystem::is_regular_file(preferred, error) &&
      std::filesystem::file_size(preferred, error) == kNodalRomSize)
    candidates.push_back(preferred);
  for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
    if (error) break;
    std::error_code entry_error;
    if (!entry.is_regular_file(entry_error) || entry_error) continue;
    auto extension = entry.path().extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension != ".bin") continue;
    if (entry.file_size(entry_error) == kNodalRomSize && !entry_error)
      candidates.push_back(entry.path());
  }
  std::sort(candidates.begin(), candidates.end());
  candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
  if (candidates.empty()) return {};

  // RomLoader tries every exact-size candidate until the N2X ROM signature is
  // accepted. Keep the first candidate as a deliberate invalid-image result
  // when none validate, so prepare() still reports <Invalid ROM> rather than
  // incorrectly claiming that no firmware was found.
  const auto first = candidates.front();
  for (const auto& candidate : candidates) {
    std::ifstream input(candidate, std::ios::binary);
    std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input),
                               std::istreambuf_iterator<char>()};
    if (n2x::Rom::isValidRom(bytes)) return candidate.string();
  }
  return first.string();
}

std::string nodal_rom_path() {
  if (const char* env = std::getenv("PULP_NODAL_ROM"); env && *env)
    return env;
#if defined(__APPLE__)
  Dl_info info{};
  if (dladdr(reinterpret_cast<const void*>(&nodal_rom_path), &info) != 0 &&
      info.dli_fname && *info.dli_fname) {
    const std::filesystem::path executable(info.dli_fname);
    const auto bundled = executable.parent_path().parent_path() /
                         "Resources" / "nord_lead_2x.bin";
    std::error_code error;
    if (std::filesystem::is_regular_file(bundled, error) &&
        std::filesystem::file_size(bundled, error) == kNodalRomSize)
      return bundled.string();

    // Match synthLib::RomLoader's module and public-folder fallbacks without
    // recursively walking arbitrary DAW working directories.
    std::vector<std::filesystem::path> search_directories;
    if (const char* data_root = std::getenv("TUS_DATA_FOLDER");
        data_root && *data_root)
      search_directories.emplace_back(std::filesystem::path(data_root) /
                                      "The Usual Suspects/NodalRed2x/roms");
    const std::filesystem::path home =
        std::getenv("HOME") ? std::filesystem::path(std::getenv("HOME"))
                             : std::filesystem::path{};
    search_directories.emplace_back(home / "Documents/The Usual Suspects/NodalRed2x/roms");
    // Keep the proof's historical location as a compatibility fallback; the
    // source product path above remains the source-faithful priority.
    search_directories.emplace_back(
        home / "Library/Application Support/DSP56300EmulatorNodalRed/roms");
    search_directories.emplace_back(executable.parent_path()); // Contents/MacOS
    search_directories.emplace_back(executable.parent_path().parent_path()); // Contents
    search_directories.emplace_back(
        executable.parent_path().parent_path().parent_path()); // .component
    for (const auto& directory : search_directories) {
      if (const auto candidate = nodal_rom_in_directory(directory); !candidate.empty())
        return candidate;
    }
  }
#endif
  return {};
}

void set_nodal_rom_display_name(std::string path) {
  std::lock_guard lock(g_nodal_rom_display_mutex);
  g_nodal_rom_display_name = std::move(path);
}

std::string nodal_rom_display_name() {
  std::lock_guard lock(g_nodal_rom_display_mutex);
  return g_nodal_rom_display_name;
}

std::filesystem::path nodal_preset_directory() {
  const auto* override_directory = std::getenv("PULP_NODAL_PRESET_DIR");
  const auto* home = std::getenv("HOME");
  const auto* tus_data = std::getenv("TUS_DATA_FOLDER");
  return nodal_resolve_preset_directory(
      override_directory ? override_directory : "", home ? home : "",
      tus_data ? tus_data : "");
}

void nodal_load_presets_once() {
  std::scoped_lock lock(g_nodal_preset_mutex);
  const auto directory = nodal_preset_directory();
  std::error_code error;
  const auto mtime = directory.empty() || !std::filesystem::exists(directory, error)
                         ? std::filesystem::file_time_type{}
                         : std::filesystem::last_write_time(directory, error);
  if (g_nodal_presets_loaded && directory == g_nodal_preset_directory &&
      !error && mtime == g_nodal_preset_directory_mtime)
    return;
  g_nodal_preset_directory = directory;
  g_nodal_preset_directory_mtime = error ? std::filesystem::file_time_type{} : mtime;
  g_nodal_presets = directory.empty() ? std::vector<NodalPreset>{}
                                      : nodal_scan_presets(directory);
  if (g_nodal_presets.size() > kNodalMaxImportedPresets)
    g_nodal_presets.resize(kNodalMaxImportedPresets);
  g_nodal_visible_presets = nodal_filter_presets(g_nodal_presets, {}, {}, {});
  // The catalog filter returns zero-based indices; navigation consumes browser
  // IDs. RmlUi does not construct the native browser that formerly converted
  // these, so cold-start arrows must perform the same explicit mapping here.
  for (auto& index : g_nodal_visible_presets) index = nodal_browser_preset_id(index);
  g_nodal_presets_loaded = true;
}

const char* nodal_current_entry_name(std::size_t index) {
  // Lead with the selected row's identity so the three-character LCD changes
  // immediately on each arrow click, then scroll the full Browser label.
  static constexpr const char* names[] = {"A: Current Edit A", "B: Current Edit B",
                                          "C: Current Edit C", "D: Current Edit D",
                                          "P: Current Performance"};
  return index < std::size(names) ? names[index] : "";
}

void nodal_request_preset(std::size_t index,
                          std::atomic<uint64_t>* instance_request,
                          const std::shared_ptr<NodalStoreInstanceContext>& context,
                          bool program_mode) {
  if (index >= kNodalMaxImportedPresets + kNodalBrowserBuiltinEntries ||
      !instance_request || !context) return;
  context->patch_selection.store(static_cast<int>(index), std::memory_order_release);
  {
    std::scoped_lock lock(g_nodal_preset_mutex, context->patch_name_mutex);
    if (index >= 5 && index - 5 < g_nodal_presets.size())
      context->active_patch_name = g_nodal_presets[index - 5].name;
    else
      context->active_patch_name = nodal_current_entry_name(index);
  }
  request_nodal_patch_name_repaint(context);
  auto& request = *instance_request;
  const auto previous = request.load(std::memory_order_relaxed);
  const uint64_t sequence = (previous >> 32) + 1;
  context->recall_edit_clock.store(context->revisions.clock(), std::memory_order_release);
  request.store(nodal_encode_patch_request(sequence, static_cast<uint32_t>(index),
                                           program_mode),
                std::memory_order_release);
}

void nodal_step_preset(bool next, std::atomic<uint64_t>* instance_request,
                       const std::shared_ptr<NodalStoreInstanceContext>& context,
                       bool program_mode) {
  if (!instance_request || !context) return;
  nodal_load_presets_once();
  std::size_t selected_id = 0;
  {
    std::scoped_lock lock(g_nodal_preset_mutex);
    if (g_nodal_visible_presets.empty()) return;
    const int selected = context->patch_selection.load(std::memory_order_acquire);
    const auto it = selected < 0 ? g_nodal_visible_presets.end()
                                 : std::find(g_nodal_visible_presets.begin(),
                                             g_nodal_visible_presets.end(),
                                             static_cast<std::size_t>(selected));
    const auto count = g_nodal_visible_presets.size();
    const auto position = it == g_nodal_visible_presets.end()
                              ? (next ? count - 1 : std::size_t{0})
                              : static_cast<std::size_t>(it - g_nodal_visible_presets.begin());
    selected_id = g_nodal_visible_presets[next ? (position + 1) % count
                                               : (position + count - 1) % count];
  }
  // Update selection and LCD on the UI click even if the host has suspended
  // audio processing. Applying the preset to the emulator remains queued.
  nodal_request_preset(selected_id, instance_request, context, program_mode);
}

uint32_t nodal_action_for_id(std::string_view id) {
  if (id == "arp_hold") return kActionArpHold;
  if (id == "arp_enabled") return kActionArpEnabled;
  if (id == "vm_map") return kActionVmMap;
  if (id == "preset_previous") return kActionPresetPrevious;
  if (id == "preset_next") return kActionPresetNext;
  if (id == "load_program") return kActionLoadProgram;
  if (id == "load_performance") return kActionLoadPerformance;
  return 0;
}
class NodalPageSurface;
NodalPageSurface* g_nodal_page_surface = nullptr;
pulp::view::View* g_nodal_status_label = nullptr;
std::mutex g_nodal_status_label_mutex;

class NodalBackgroundSurface final : public pulp::view::View {
public:
  NodalBackgroundSurface() { set_hit_testable(false); }
  void paint(pulp::canvas::Canvas& canvas) override {
    const auto bounds = local_bounds();
    canvas.draw_image_from_static_data_rect(
        kNodalBackgroundPng, kNodalBackgroundPngSize,
        0.0f, 0.0f, 2275.0f, 1197.0f,
        0.0f, 0.0f, bounds.width, bounds.height);
  }
};

class NodalPageSurface final : public pulp::view::View {
public:
  NodalPageSurface() {
    g_nodal_page_surface = this;
    // The baked panel is a visual underlay. It must never win hit testing
    // over a native control laid out on top of it, especially for the narrow
    // main-page sync ranges.
    set_hit_testable(false);
  }
  ~NodalPageSurface() override {
    if (g_nodal_page_surface == this)
      g_nodal_page_surface = nullptr;
  }

  void paint(pulp::canvas::Canvas& canvas) override {
    const auto bounds = local_bounds();
    const int page = std::clamp(g_nodal_page.load(std::memory_order_acquire), 0, 2);
    const auto* data = page == 0 ? kNodalMainPanelPng : (page == 1 ? kNodalBrowserPanelPng : kNodalPerfPanelPng);
    const auto size = page == 0 ? kNodalMainPanelPngSize : (page == 1 ? kNodalBrowserPanelPngSize : kNodalPerfPanelPngSize);
    const float source_h = page == 0 ? 803.0f : 801.0f;
    if (page == 2) {
      // The performance sprite has transparent gutters. Cover the main-page
      // artwork beneath them before drawing its panel.
      canvas.set_fill_color(pulp::canvas::Color::rgba8(184, 184, 190));
      canvas.fill_rect(0.0f, 0.0f, bounds.width, bounds.height);
    }
    canvas.draw_image_from_static_data_rect(data, size, 0.0f, 0.0f, 2153.0f, source_h,
                                     0.0f, 0.0f, bounds.width, bounds.height);
  }
};

class NodalPartSelector final : public pulp::view::View,
                                public pulp::view::DesignControl {
public:
  NodalPartSelector(uint8_t part, std::function<void(uint8_t)> on_selected = {})
      : part_(part), on_selected_(std::move(on_selected)) {}
  void set_control_value(float value) override {
    const auto next = std::clamp(value, 0.0f, 1.0f);
    // Host feedback can repeat the same normalized value for many audio
    // blocks while a gesture is settling. Avoid scheduling a full RmlUi
    // repaint (and sprite decode) when the visible frame cannot change.
    if (std::abs(next - value_) < 0.000001f) return;
    value_ = next;
    request_repaint();
  }
  float control_value() const override { return value_; }
  bool wants_mouse_input() const override { return true; }
  void on_mouse_down(pulp::view::Point) override {
    set_user_value(static_cast<float>(part_) / 3.0f);
  }
  void paint(pulp::canvas::Canvas& canvas) override {
    const auto bounds = local_bounds();
    const bool selected = static_cast<uint8_t>(std::lround(value_ * 3.0f)) == part_;
    static constexpr const std::uint8_t* sprites[] = {
        kNodalPartAButtonPng, kNodalPartBButtonPng,
        kNodalPartCButtonPng, kNodalPartDButtonPng};
    static constexpr std::size_t sizes[] = {
        kNodalPartAButtonPngSize, kNodalPartBButtonPngSize,
        kNodalPartCButtonPngSize, kNodalPartDButtonPngSize};
    canvas.draw_image_from_static_data_rect(
        sprites[part_], sizes[part_], 0.0f, selected ? 56.0f : 0.0f,
        74.0f, 56.0f, 0.0f, 0.0f, bounds.width, bounds.height);
  }
private:
  void set_user_value(float value) {
    value_ = std::clamp(value, 0.0f, 1.0f);
    g_nodal_selected_part.store(static_cast<uint8_t>(std::lround(value_ * 3.0f)),
                                std::memory_order_release);
    if (on_selected_)
      on_selected_(static_cast<uint8_t>(std::lround(value_ * 3.0f)));
    request_repaint();
    if (on_control_changed) on_control_changed(value_);
  }
  uint8_t part_ = 0;
  float value_ = 0.0f;
  std::function<void(uint8_t)> on_selected_;
};

// The four footer LEDs are PerfMidiChannelA-D, not part-selection lights.
// Gearmulator lights a slot for channel 0..15 and dims it for Off (16).
class NodalPartMidiLed final : public pulp::view::View {
public:
  explicit NodalPartMidiLed(uint8_t part) : part_(part) { set_hit_testable(false); }
  void paint(pulp::canvas::Canvas& canvas) override {
    const auto bounds = local_bounds();
    const float cx = nodal_button_sprite_center(bounds.width);
    const float cy = nodal_button_sprite_center(bounds.height);
    const bool active = g_nodal_midi_channels[part_].load(std::memory_order_acquire) <= 15;
    draw_nodal_led(canvas, cx, cy, std::min(bounds.width, bounds.height), active);
  }
private:
  uint8_t part_ = 0;
};

struct NodalBrowserSourceRow {
  std::string key;
  std::string label;
  std::size_t count = 0;
  unsigned depth = 0;
  bool expandable = false;
};

class NodalPatchBrowser final : public pulp::view::View {
public:
  explicit NodalPatchBrowser(std::atomic<uint64_t>* patch_request,
                             std::atomic<bool>* program_mode,
                             std::shared_ptr<NodalStoreInstanceContext> context)
      : patch_request_(patch_request), program_mode_(program_mode),
        context_(std::move(context)) {
    // The browser must win hit testing over the imported background layers;
    // otherwise lower source/tag rows are covered by sibling panel views.
    set_z_index(300);
    set_focusable(true);
    if (const auto persisted = nodal_read_browser_grid_mode(
            nodal_browser_layout_preference_path()))
      grid_mode_ = *persisted;
    nodal_load_presets_once();
    rebuild_visible();
  }
  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    return pulp::view::View::hit_test(point);
  }
  bool wants_mouse_input() const override {
    return g_nodal_page.load(std::memory_order_acquire) == 1;
  }
  bool wants_wheel_value() const override { return wants_mouse_input(); }
  void on_mouse_down(pulp::view::Point pos) override {
    if (!wants_mouse_input()) return;
    claim_input_focus();
    const auto bounds = local_bounds();
    const float source_up_x = bounds.width * 0.02f + bounds.width * 0.20f;
    const float source_down_x = bounds.width * 0.02f + bounds.width * 0.23f;
    const float tag_up_x = bounds.width * 0.28f + bounds.width * 0.12f;
    const float tag_down_x = bounds.width * 0.28f + bounds.width * 0.15f;
    if (pos.y >= 22.0f && pos.y < 42.0f &&
        (std::abs(pos.x - source_up_x) < 14.0f || std::abs(pos.x - source_down_x) < 14.0f)) {
      if (pos.x < (source_up_x + source_down_x) * 0.5f && source_scroll_ > 0) --source_scroll_;
      else if (pos.x >= (source_up_x + source_down_x) * 0.5f && source_scroll_ + 8 < visible_source_rows_.size()) ++source_scroll_;
      request_repaint();
      return;
    }
    if (pos.y >= 22.0f && pos.y < 42.0f &&
        (std::abs(pos.x - tag_up_x) < 14.0f || std::abs(pos.x - tag_down_x) < 14.0f)) {
      if (pos.x < (tag_up_x + tag_down_x) * 0.5f && tag_scroll_ > 0) --tag_scroll_;
      else if (pos.x >= (tag_up_x + tag_down_x) * 0.5f && tag_scroll_ + 8 < visible_tags_.size()) ++tag_scroll_;
      request_repaint();
      return;
    }
    if (pos.y >= bounds.height - 36.0f) {
      search_active_ = true;
      if (pos.x < bounds.width * 0.25f) active_search_ = SearchField::datasource;
      else if (pos.x < bounds.width * 0.45f) active_search_ = SearchField::tag;
      else active_search_ = SearchField::patch;
      request_repaint();
      return;
    }
    // PatchManager's RML ships both the split list/info layout and an
    // alternative grid layout.  The imported background has no reliable
    // toolbar hit target for that switch, so keep the authored PATCHES
    // heading as the deterministic layout affordance.  This is deliberately
    // per-user UI state: changing presentation must not alter the selected
    // patch or serialized synth state.
    const float list_x = bounds.width * 0.48f;
    if (pos.y < 48.0f && pos.x >= list_x && pos.x < bounds.width * 0.72f) {
      grid_mode_ = !grid_mode_;
      (void)nodal_write_browser_grid_mode(
          nodal_browser_layout_preference_path(), grid_mode_);
      request_repaint();
      return;
    }
    if (pos.x < bounds.width * 0.25f) {
      const int row = static_cast<int>((pos.y - 48.0f) / 30.0f);
      const auto source_row = source_scroll_ + static_cast<std::size_t>(std::max(0, row));
      if (pos.y >= 48.0f && row >= 0 && row < 8 && source_row < visible_source_rows_.size()) {
        const auto& item = visible_source_rows_[source_row];
        // The disclosure affordance owns expansion; clicking the row label
        // selects that datasource and filters its subtree, matching the RML
        // tree's separate expander and selection hit targets.
        const float icon_limit = bounds.width * 0.02f + 8.0f + item.depth * 12.0f;
        if (item.expandable && item.key != "All" && item.key != "Current" && pos.x < icon_limit) {
          if (!expanded_sources_.insert(item.key).second) expanded_sources_.erase(item.key);
        } else {
          source_ = item.key == "All" ? "" : item.key;
        }
        rebuild_visible();
      }
    } else if (pos.x < bounds.width * 0.45f) {
      const int row = static_cast<int>((pos.y - 48.0f) / 30.0f);
      const auto tag_row = tag_scroll_ + static_cast<std::size_t>(std::max(0, row));
      if (pos.y >= 48.0f && row >= 0 && row < 8 && tag_row < visible_tags_.size()) {
        tag_ = visible_tags_[tag_row] == "All" ? "" : visible_tags_[tag_row];
        rebuild_visible();
      }
    } else if (pos.x >= bounds.width * 0.72f && pos.y >= bounds.height - 72.0f) {
      // Keep an explicit load affordance in the framework-free browser. The
      // original PatchManager accepts a row activation, but a plain RmlUi
      // text row gives no discoverable way to recall the selected dump.
      const int selected = context_ ? context_->patch_selection.load(std::memory_order_acquire) : -1;
      if (selected >= 0)
        nodal_request_preset(static_cast<std::size_t>(selected), patch_request_, context_,
                             program_mode_ && program_mode_->load(std::memory_order_acquire));
      request_repaint();
      return;
    } else if (pos.x >= list_x && pos.y >= 48.0f) {
      int row = -1;
      if (grid_mode_) {
        const float grid_w = std::max(1.0f, bounds.width - list_x);
        const int column = std::clamp(static_cast<int>((pos.x - list_x) / (grid_w / 3.0f)), 0, 2);
        const int grid_row = static_cast<int>((pos.y - 78.0f) / 78.0f);
        if (pos.y >= 78.0f && grid_row < grid_visible_rows(bounds.height))
          row = grid_row * 3 + column;
      } else if (pos.x < bounds.width * 0.72f && pos.y >= 78.0f) {
        row = static_cast<int>((pos.y - 78.0f) / 44.0f);
      }
      if (row < 0 || row >= static_cast<int>(grid_mode_ ? grid_visible_rows(bounds.height) * 3 : 5)) return;
      const std::size_t visible_row = scroll_ + static_cast<std::size_t>(row);
      std::size_t id = 0;
      {
        std::scoped_lock lock(g_nodal_preset_mutex);
        if (visible_row >= g_nodal_visible_presets.size()) return;
        id = g_nodal_visible_presets[visible_row];
      }
      nodal_request_preset(id, patch_request_, context_,
                           program_mode_ &&
                               program_mode_->load(std::memory_order_acquire));
      request_repaint();
    }
  }
  void on_wheel(float delta_y) override {
    std::scoped_lock lock(g_nodal_preset_mutex);
    const std::size_t page = grid_mode_ ? 3 : 1;
    const std::size_t visible = grid_mode_ ? grid_visible_rows(local_bounds().height) * 3 : 5;
    if (delta_y < 0 && scroll_ + visible < g_nodal_visible_presets.size())
      scroll_ = std::min(scroll_ + page, g_nodal_visible_presets.size() - visible);
    else if (delta_y > 0)
      scroll_ = scroll_ > page ? scroll_ - page : 0;
    request_repaint();
  }
  bool on_key_event(const pulp::view::KeyEvent& event) override {
    if (!event.is_down || !search_active_) return false;
    auto& search = active_search_text();
    if (event.key == pulp::view::KeyCode::backspace && !search.empty()) {
      search.pop_back();
      rebuild_visible();
      return true;
    }
    if (event.key == pulp::view::KeyCode::escape) {
      search_active_ = false;
      request_repaint();
      return true;
    }
    return false;
  }
  void on_text_input(const pulp::view::TextInputEvent& event) override {
    if (!search_active_) return;
    auto& search = active_search_text();
    search += event.text;
    if (search.size() > 64) search.resize(64);
    rebuild_visible();
  }
  void paint(pulp::canvas::Canvas& canvas) override {
    if (!wants_mouse_input()) return;
    const auto generation = g_nodal_catalog_generation.load(std::memory_order_acquire);
    if (generation != catalog_generation_) {
      catalog_generation_ = generation;
      rebuild_visible();
    }
    struct PatchRow {
      std::size_t id = 0;
      std::string name;
      std::string source;
      bool performance = false;
    };
    std::vector<PatchRow> rows;
    std::string selected_name;
    std::string selected_source;
    std::string selected_categories;
    std::string selected_tags;
    const int selected = context_ ? context_->patch_selection.load(std::memory_order_acquire) : -1;
    {
      std::scoped_lock lock(g_nodal_preset_mutex);
      const std::size_t visible_limit = grid_mode_ ? grid_visible_rows(local_bounds().height) * 3 : 5;
      for (std::size_t i = scroll_; i < g_nodal_visible_presets.size() && rows.size() < visible_limit; ++i) {
        const auto id = g_nodal_visible_presets[i];
        PatchRow row;
        row.id = id;
        row.name = item_name(id);
        if (id >= 5 && id - 5 < g_nodal_presets.size()) {
          const auto& preset = g_nodal_presets[id - 5];
          row.source = preset.source;
          row.performance = preset.performance;
        } else {
          row.source = id == 4 ? "Current Performance" : "Current Edit";
          row.performance = id == 4;
        }
        rows.push_back(std::move(row));
      }
      if (selected >= 0) {
        selected_name = item_name(static_cast<std::size_t>(selected));
        selected_source = selected < 4 ? "Current edit buffer"
                         : selected == 4 ? "Current performance"
                         : static_cast<std::size_t>(selected - 5) < g_nodal_presets.size()
                               ? g_nodal_presets[selected - 5].source : "";
        if (selected < 5) {
          selected_categories = selected == 4 ? "Performance" : "Program";
          selected_tags = selected_categories;
        } else if (static_cast<std::size_t>(selected - 5) < g_nodal_presets.size()) {
          const auto& preset = g_nodal_presets[selected - 5];
          for (const auto& category : preset.categories) {
            if (!selected_categories.empty()) selected_categories += ", ";
            selected_categories += category;
          }
          for (const auto& tag : preset.tags) {
            if (!selected_tags.empty()) selected_tags += ", ";
            selected_tags += tag;
          }
        }
      }
    }
    const auto bounds = local_bounds();
    canvas.set_fill_color(pulp::canvas::Color::rgba8(20, 24, 30));
    canvas.fill_rect(0.0f, 0.0f, bounds.width, bounds.height);
    const float left = bounds.width * 0.02f;
    const float tags_x = bounds.width * 0.28f;
    const float list_x = bounds.width * 0.48f;
    canvas.set_font("system-ui", std::max(11.0f, bounds.height * 0.028f));
    canvas.set_text_align(pulp::canvas::TextAlign::left);
    canvas.set_fill_color(pulp::canvas::Color::rgba8(140, 150, 165));
    canvas.fill_text("DATASOURCES", left, 28.0f);
    canvas.set_fill_color(pulp::canvas::Color::rgba8(170, 180, 193));
    canvas.fill_text("▲", left + bounds.width * 0.20f, 34.0f);
    canvas.fill_text("▼", left + bounds.width * 0.23f, 34.0f);
    canvas.set_fill_color(pulp::canvas::Color::rgba8(140, 150, 165));
    canvas.fill_text("TAGS", tags_x, 28.0f);
    canvas.set_fill_color(pulp::canvas::Color::rgba8(170, 180, 193));
    canvas.fill_text("▲", tags_x + bounds.width * 0.12f, 34.0f);
    canvas.fill_text("▼", tags_x + bounds.width * 0.15f, 34.0f);
    canvas.set_fill_color(pulp::canvas::Color::rgba8(140, 150, 165));
    canvas.fill_text(grid_mode_ ? "PATCHES  [GRID]" : "PATCHES  [LIST]", list_x, 28.0f);
    const auto tag_count = [&](std::string_view tag) {
      return nodal_browser_tag_count(g_nodal_presets, tag);
    };
    const auto source_rows_visible = std::min<std::size_t>(8, visible_source_rows_.size() - std::min(source_scroll_, visible_source_rows_.size()));
    for (std::size_t i = 0; i < source_rows_visible; ++i) {
      const auto& item = visible_source_rows_[source_scroll_ + i];
      const bool selected = source_ == item.key || (source_.empty() && item.key == "All");
      const std::string marker = selected ? "● " : (item.expandable ? (expanded_sources_.count(item.key) ? "▾ " : "▸ ") : "· ");
      const std::string indent(item.depth * 2, ' ');
      canvas.fill_text(indent + marker + item.label + " (" + std::to_string(item.count) + ")",
                       left, 68.0f + static_cast<float>(i) * 30.0f);
    }
    for (std::size_t i = 0; i < 8 && tag_scroll_ + i < visible_tags_.size(); ++i) {
      const auto& tag = visible_tags_[tag_scroll_ + i];
      const auto marker = tag_ == tag || (tag_.empty() && tag == "All") ? "● " : "· ";
      canvas.fill_text(std::string(marker) + tag + " (" + std::to_string(tag_count(tag)) + ")",
                       tags_x, 68.0f + static_cast<float>(i) * 30.0f);
    }
    const float grid_w = std::max(1.0f, bounds.width - list_x);
    for (std::size_t i = 0; i < rows.size(); ++i) {
      const float y = grid_mode_ ? 100.0f + static_cast<float>(i / 3) * 78.0f
                                 : 100.0f + static_cast<float>(i) * 44.0f;
      const float x = grid_mode_ ? list_x + static_cast<float>(i % 3) * (grid_w / 3.0f) + 4.0f
                                 : list_x - 8.0f;
      const float card_w = grid_mode_ ? grid_w / 3.0f - 8.0f : bounds.width * 0.23f;
      const float card_h = grid_mode_ ? 62.0f : 36.0f;
      canvas.set_fill_color(static_cast<int>(rows[i].id) == selected ? pulp::canvas::Color::rgba8(64, 103, 145)
                                          : pulp::canvas::Color::rgba8(34, 40, 49));
      canvas.fill_rect(x, y - card_h * 0.5f, card_w, card_h);
      // The source PatchManager puts a colored pm-dot before every row. This
      // metadata-derived palette is a provisional framework-free fallback: exact
      // patchDB persisted tag colors still require a compatible color store.
      const auto dot_color = [](const PatchRow& row) {
        if (row.performance)
          return pulp::canvas::Color::rgba8(227, 168, 74);
        if (row.source == "Current Edit")
          return pulp::canvas::Color::rgba8(156, 166, 180);
        // User-bank folders are stable strings, so a small fixed palette gives
        // each datasource a repeatable color across rescans and processes.
        // Use an explicit hash rather than std::hash: the standard library is
        // allowed to salt its result, while Browser colors must survive a
        // rescan and remain stable in screenshots from separate processes.
        std::size_t hash = 2166136261u;
        for (const auto ch : row.source) {
          hash ^= static_cast<unsigned char>(ch);
          hash *= 16777619u;
        }
        static constexpr pulp::canvas::Color palette[] = {
            pulp::canvas::Color::rgba8(98, 205, 155),
            pulp::canvas::Color::rgba8(102, 170, 235),
            pulp::canvas::Color::rgba8(215, 120, 188),
            pulp::canvas::Color::rgba8(231, 190, 92),
        };
        return palette[hash % (sizeof(palette) / sizeof(palette[0]))];
      };
      canvas.set_fill_color(dot_color(rows[i]));
      canvas.fill_circle(x + 10.0f, y - (grid_mode_ ? 10.0f : 5.0f), 4.0f);
      canvas.set_fill_color(pulp::canvas::Color::rgba8(235, 235, 235));
      canvas.fill_text(rows[i].name, x + 20.0f, y);
    }
    const float info_x = bounds.width * 0.72f;
    if (!grid_mode_) {
      canvas.set_fill_color(pulp::canvas::Color::rgba8(140, 150, 165));
      canvas.fill_text("PATCH INFO", info_x, 28.0f);
      canvas.set_fill_color(pulp::canvas::Color::rgba8(235, 235, 235));
    }
    if (!grid_mode_ && selected >= 0) {
      canvas.fill_text(selected_name, info_x, 80.0f);
      canvas.set_fill_color(pulp::canvas::Color::rgba8(140, 150, 165));
      canvas.fill_text("Source", info_x, 126.0f);
      canvas.fill_text(selected_source, info_x, 154.0f);
      canvas.fill_text("Categories", info_x, 190.0f);
      canvas.fill_text(selected_categories, info_x, 215.0f);
      canvas.fill_text("Tags", info_x, 251.0f);
      canvas.fill_text(selected_tags, info_x, 276.0f);
      canvas.fill_text("Status: selected", info_x, bounds.height - 20.0f);
      canvas.set_fill_color(pulp::canvas::Color::rgba8(75, 105, 140));
      canvas.fill_rect(info_x, bounds.height - 66.0f, bounds.width * 0.20f, 30.0f);
      canvas.set_fill_color(pulp::canvas::Color::rgba8(245, 245, 245));
      canvas.fill_text("LOAD SELECTED", info_x + 8.0f, bounds.height - 46.0f);
    } else if (!grid_mode_) {
      canvas.fill_text("No patch selected", info_x, 80.0f);
      canvas.fill_text("Status: ready", info_x, bounds.height - 20.0f);
    }
    canvas.set_fill_color(pulp::canvas::Color::rgba8(170, 180, 193));
    canvas.fill_text(std::string(search_active_ && active_search_ == SearchField::datasource ? "Search: " : "Search sources: ") + source_search_,
                     left, bounds.height - 20.0f);
    canvas.fill_text(std::string(search_active_ && active_search_ == SearchField::tag ? "Search: " : "Search tags: ") + tag_search_,
                     tags_x, bounds.height - 20.0f);
    canvas.fill_text(std::string(search_active_ && active_search_ == SearchField::patch ? "Search: " : "Search patches: ") + patch_search_,
                     list_x, bounds.height - 20.0f);
  }
private:
  enum class SearchField { datasource, tag, patch };
  std::string& active_search_text() {
    switch (active_search_) {
      case SearchField::datasource: return source_search_;
      case SearchField::tag: return tag_search_;
      case SearchField::patch: return patch_search_;
    }
    return patch_search_;
  }
  static std::string item_name(std::size_t id) {
    static constexpr const char* current[] = {"Current Edit A", "Current Edit B",
                                               "Current Edit C", "Current Edit D",
                                               "Current Performance"};
    if (id < 5) return current[id];
    const auto index = id - 5;
    return index < g_nodal_presets.size() ? g_nodal_presets[index].name : "";
  }
  static std::size_t grid_visible_rows(float height) {
    // Keep cards above the fixed search/status footer. Four rows match the
    // authored RML grid at full size; smaller hosts automatically show fewer
    // complete rows instead of painting into the footer.
    if (height <= 0.0f) return 1;
    const auto rows = static_cast<std::size_t>(std::max(1.0f, std::floor((height - 78.0f - 36.0f) / 78.0f) + 1.0f));
    return std::min<std::size_t>(4, rows);
  }
  void rebuild_visible() {
    std::scoped_lock lock(g_nodal_preset_mutex);
    sources_ = {"All", "Current"};
    std::set<std::string> source_paths;
    for (const auto& preset : g_nodal_presets) {
      const auto path = preset.source_path.empty() ? preset.source : preset.source_path;
      std::string prefix;
      for (const auto& segment : std::filesystem::path(path)) {
        if (segment.empty()) continue;
        prefix = prefix.empty() ? segment.string() : prefix + "/" + segment.string();
        source_paths.insert(prefix);
      }
    }
    sources_.insert(sources_.end(), source_paths.begin(), source_paths.end());
    tags_ = nodal_browser_tag_choices(g_nodal_presets);
    visible_source_rows_.clear();
    for (const auto& source : sources_) {
      bool parent_visible = true;
      if (source != "All" && source != "Current") {
        const auto slash = source.rfind('/');
        if (slash != std::string::npos) {
          const auto parent = source.substr(0, slash);
          parent_visible = expanded_sources_.count(parent) != 0;
        }
      }
      // The source PatchManager flattens datasource matches while searching:
      // a collapsed parent must not hide a matching nested folder.
      if (!native_nodal::browser_source_row_visible(source, source_search_, parent_visible)) continue;
      NodalBrowserSourceRow row;
      row.key = source;
      const auto slash = source.rfind('/');
      row.depth = !source_search_.empty() || slash == std::string::npos
          ? 0u : static_cast<unsigned>(std::count(source.begin(), source.end(), '/')) + 1u;
      row.label = slash == std::string::npos ? source : source.substr(slash + 1);
      row.count = source == "All" ? g_nodal_presets.size() + std::size_t{5} :
          source == "Current" ? std::size_t{5} :
          static_cast<std::size_t>(std::count_if(g_nodal_presets.begin(), g_nodal_presets.end(), [&](const auto& preset) {
            const auto path = preset.source_path.empty() ? preset.source : preset.source_path;
            return path == source || (path.size() > source.size() && path.compare(0, source.size(), source) == 0 && path[source.size()] == '/');
          }));
      row.expandable = std::any_of(source_paths.begin(), source_paths.end(), [&](const auto& candidate) {
        return candidate.size() > source.size() && candidate.compare(0, source.size(), source) == 0 && candidate[source.size()] == '/';
      });
      visible_source_rows_.push_back(std::move(row));
    }
    visible_tags_.clear();
    for (const auto& tag : tags_)
      if (tag == "All" || tag_search_.empty() ||
          nodal_lower(tag).find(nodal_lower(tag_search_)) != std::string::npos)
        visible_tags_.push_back(tag);
    g_nodal_visible_presets.clear();
    for (const auto index : nodal_filter_presets(g_nodal_presets, patch_search_, tag_, "")) {
      const auto& preset = g_nodal_presets[index];
      if (source_ == "Current") continue;
      const auto preset_source_path = preset.source_path.empty() ? preset.source : preset.source_path;
      if (!source_.empty() && source_ != "Current" &&
          !(preset_source_path == source_ || (preset_source_path.size() > source_.size() &&
             preset_source_path.compare(0, source_.size(), source_) == 0 && preset_source_path[source_.size()] == '/')))
        continue;
      g_nodal_visible_presets.push_back(index + 5);
    }
    for (std::size_t i = 0; i < 5; ++i) {
      if ((!source_.empty() && source_ != "Current") ||
          (!tag_.empty() && tag_ != (i < 4 ? "Program" : "Performance")) ||
          nodal_lower(item_name(i)).find(nodal_lower(patch_search_)) == std::string::npos)
        continue;
      g_nodal_visible_presets.push_back(i);
    }
    // PatchManager keeps the selected entry visible when a search, source, or
    // tag rebuilds its result model. Preserve the current viewport whenever
    // the selected identity is still present, then clamp it to the new list.
    // If filtering removed the selection, reset to the first page just as the
    // original list model does when setSelectedPatches() cannot restore it.
    const std::size_t visible = grid_mode_ ? grid_visible_rows(local_bounds().height) * 3 : 5;
    scroll_ = native_nodal::preserve_browser_scroll(
        g_nodal_visible_presets,
        context_ ? context_->patch_selection.load(std::memory_order_acquire) : -1,
        scroll_, visible);
    const auto source_max = visible_source_rows_.size() > 8 ? visible_source_rows_.size() - 8 : 0;
    if (source_scroll_ > source_max) source_scroll_ = source_max;
    const auto tag_max = visible_tags_.size() > 8 ? visible_tags_.size() - 8 : 0;
    if (tag_scroll_ > tag_max) tag_scroll_ = tag_max;
    request_repaint();
  }
  std::string source_search_;
  std::string tag_search_;
  std::string patch_search_;
  std::string source_;
  std::string tag_;
  std::vector<std::string> sources_;
  std::vector<std::string> tags_;
  std::vector<NodalBrowserSourceRow> visible_source_rows_;
  std::set<std::string> expanded_sources_{"User Bank"};
  std::vector<std::string> visible_tags_;
  std::size_t scroll_ = 0;
  std::size_t source_scroll_ = 0;
  std::size_t tag_scroll_ = 0;
  bool search_active_ = false;
  SearchField active_search_ = SearchField::patch;
  uint64_t catalog_generation_ = 0;
  bool grid_mode_ = false;
  std::atomic<uint64_t>* patch_request_ = nullptr;
  std::atomic<bool>* program_mode_ = nullptr;
  std::shared_ptr<NodalStoreInstanceContext> context_;
};

class NodalPanicButton final : public pulp::view::View {
public:
  explicit NodalPanicButton(std::atomic<uint32_t>* actions) : actions_(actions) {}
  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    return pulp::view::View::hit_test(point);
  }
  bool wants_mouse_input() const override {
    return true;
  }
  void on_mouse_down(pulp::view::Point) override {
    pressed_ = true;
    if (actions_) actions_->fetch_or(kActionPanic, std::memory_order_release);
    request_repaint();
  }
  void on_mouse_up(pulp::view::Point) override {
    pressed_ = false;
    request_repaint();
  }
  void paint(pulp::canvas::Canvas& canvas) override {
    const auto bounds = local_bounds();
    // n2xTrancy.rcss: button_panic_default (0,0,109,40), active (0,40,109,40).
    canvas.draw_image_from_static_data_rect(
        kNodalPanicButtonPng, kNodalPanicButtonPngSize,
        0.0f, pressed_ ? 40.0f : 0.0f, 109.0f, 40.0f,
        0.0f, 0.0f, bounds.width, bounds.height);
  }
private:
  bool pressed_ = false;
  std::atomic<uint32_t>* actions_ = nullptr;
};

class NodalPageTabs final : public pulp::view::View {
public:
  NodalPageTabs() {
    // The page surface is a full-size sibling behind the tabs. Give the
    // authored tab overlay explicit priority so clicks reach the page router
    // instead of being consumed by the surface background.
    set_z_index(500);
  }

  bool wants_mouse_input() const override { return true; }

  void on_mouse_down(pulp::view::Point pos) override {
    // The design frame is scaled again by the host to fit the editor. Use the
    // actual local width here so all three authored 184px tabs share the
    // visible overlay instead of leaving PERF beyond the right edge.
    const float tab_width = std::max(1.0f, local_bounds().width / 3.0f);
    const int tab = std::clamp(static_cast<int>(pos.x / tab_width), 0, 2);
    g_nodal_page.store(tab, std::memory_order_release);
    if (g_nodal_page_surface)
      g_nodal_page_surface->request_repaint();
    request_repaint();
    if (on_page_changed) on_page_changed();
  }

  void paint(pulp::canvas::Canvas& canvas) override {
    const auto bounds = local_bounds();
    const float tab_width = std::max(1.0f, bounds.width / 3.0f);
    const auto draw_tab = [&](const std::uint8_t* data, std::size_t size, int index) {
      const int selected = g_nodal_page.load(std::memory_order_acquire);
      canvas.draw_image_from_static_data_rect(data, size, 0.0f,
                                       selected == index ? 67.5f : 0.0f,
                                       184.0f, 67.5f,
                                       static_cast<float>(index) * tab_width, 0.0f,
                                       tab_width, bounds.height);
    };
    draw_tab(kNodalMainTabPng, kNodalMainTabPngSize, 0);
    draw_tab(kNodalBrowserTabPng, kNodalBrowserTabPngSize, 1);
    draw_tab(kNodalPerfTabPng, kNodalPerfTabPngSize, 2);
  }

  std::function<void()> on_page_changed;
};

class NodalSpriteKnob final : public pulp::view::View,
                              public pulp::view::DesignControl {
public:
  explicit NodalSpriteKnob(int visible_page = 0, int sensitivity_mode = 0,
                          std::string control_id = {})
      : visible_page_(visible_page), sensitivity_mode_(sensitivity_mode),
        control_id_(std::move(control_id)) {
    // The panel artwork is a sibling surface containing the authored knob
    // wells. Keep the live rotary sprite above that surface so its position
    // indicator is visible and the gesture target is the control the user
    // sees, matching the source RmlUi knob layering.
    set_z_index(200);
  }

  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    return pulp::view::View::hit_test(point);
  }

  void set_control_value(float value) override {
    const float next = std::clamp(value, 0.0f, 1.0f);
    const int old_frame = static_cast<int>(std::lround(value_ * 127.0f));
    const int next_frame = static_cast<int>(std::lround(next * 127.0f));
    value_ = next;
    if (old_frame != next_frame) request_repaint();
  }

  float control_value() const override { return value_; }
  bool wants_mouse_input() const override {
    if (visible_page_ >= 0 &&
        g_nodal_page.load(std::memory_order_acquire) != visible_page_)
      return false;
    return visible_page_ > 0 ||
           sensitivity_mode_ < 0 ||
           (sensitivity_mode_ ==
            static_cast<int>(g_nodal_vm_map_mode.load(std::memory_order_acquire)));
  }
  bool is_gesture_active() const override { return dragging_; }
  bool wants_wheel_value() const override { return true; }

  void on_mouse_down(pulp::view::Point pos) override {
    PULP_TRACE_INSTANT_ARGS("state", "nodal_knob_down", "id", control_id_.c_str(),
                            "x", pos.x, "y", pos.y, "value", value_);
    dragging_ = true;
    drag_x_ = pos.x;
    drag_y_ = pos.y;
    drag_value_ = value_;
    if (on_gesture_begin) on_gesture_begin();
  }

  void on_mouse_drag(pulp::view::Point pos) override {
    if (!dragging_) return;
    PULP_TRACE_INSTANT_ARGS("state", "nodal_knob_drag", "id", control_id_.c_str(),
                            "x", pos.x, "y", pos.y, "value_before", value_);
    // Host state may snap a discrete knob between drag events. Measure from
    // the gesture origin so those round trips cannot erase sub-step motion.
    // The source RmlUi knob uses (delta.x - delta.y) / 150. Pointer
    // coordinates here are in fitted view units, so restore source travel.
    const float scale = local_bounds().width / 113.0f;
    set_user_value(drag_value_ + ((pos.x - drag_x_) + (drag_y_ - pos.y)) /
                                    (150.0f * std::max(scale, 0.01f)));
  }

  void on_mouse_up(pulp::view::Point) override {
    if (!dragging_) return;
    dragging_ = false;
    if (on_gesture_end) on_gesture_end();
  }

  void on_wheel(float delta_y) override { set_user_value(value_ - delta_y / 1200.0f); }

  void paint(pulp::canvas::Canvas& canvas) override {
    if (visible_page_ >= 0 &&
        g_nodal_page.load(std::memory_order_acquire) != visible_page_)
      return;
    if (visible_page_ <= 0 &&
        sensitivity_mode_ >= 0 &&
        sensitivity_mode_ !=
            static_cast<int>(g_nodal_vm_map_mode.load(std::memory_order_acquire)))
      return;
    const auto bounds = local_bounds();
    const int frame = static_cast<int>(std::lround(
        std::clamp(value_, 0.0f, 1.0f) * 127.0f));
    canvas.draw_image_from_static_data_rect(
        kNodalKnobSpritePng, kNodalKnobSpritePngSize,
        static_cast<float>((frame % 16) * 113),
        static_cast<float>((frame / 16) * 113), 113.0f, 113.0f,
        0.0f, 0.0f, bounds.width, bounds.height);
  }

private:
  void set_user_value(float value) {
    const float next = std::clamp(value, 0.0f, 1.0f);
    const int old_frame = static_cast<int>(std::lround(value_ * 127.0f));
    const int next_frame = static_cast<int>(std::lround(next * 127.0f));
    value_ = next;
    PULP_TRACE_INSTANT_ARGS("state", "nodal_knob_value", "id", control_id_.c_str(),
                            "value", value_);
    if (old_frame != next_frame) request_repaint();
    if (on_control_changed) on_control_changed(value_);
  }

  float value_ = 0.0f;
  float drag_x_ = 0.0f;
  float drag_y_ = 0.0f;
  float drag_value_ = 0.0f;
  bool dragging_ = false;
  int visible_page_ = 0;
  // -1 denotes a main-page control that remains live in both ordinary and
  // VM-map modes (for example the footer Unison Detune knob). 0/1 select the
  // ordinary or sensitivity overlay respectively.
  int sensitivity_mode_ = 0;
  std::string control_id_;
};

class NodalSpriteButton final : public pulp::view::View,
                                public pulp::view::DesignControl {
public:
  explicit NodalSpriteButton(int visible_page = 0, std::string action_id = {},
                             std::string source_id = {},
                             std::atomic<uint32_t>* actions = nullptr,
                             std::atomic<bool>* vm_map_mode = nullptr,
                             std::atomic<bool>* program_mode = nullptr)
      : visible_page_(visible_page), action_id_(std::move(action_id)),
        source_id_(source_id.empty() ? action_id_ : std::move(source_id)),
        actions_(actions), vm_map_mode_(vm_map_mode), program_mode_(program_mode) {
    // Native LED/button overlays sit over the baked panel and must win the
    // sibling hit-test walk wherever the source artwork has a dense stack.
    set_z_index(action_id_ == "arp_enabled" || action_id_ == "ring_mod" ? 300 : 100);
    // Source button_round controls retain a 70dp LED sprite while their
    // buttonhittest spans the neighboring label pill. Preserve the authored
    // interaction area without changing LED paint geometry.
    set_hit_slop(0.0f, (source_hit_width() - 70.0f) * kNodalUiScale,
                 0.0f, 0.0f);
  }

  ~NodalSpriteButton() override { detach_activity(); }

  void on_frame_clock_changed() override {
    detach_activity();
    const bool mode_button = action_id_ == "load_program" ||
                             action_id_ == "load_performance";
    if (action_id_ != "arp_hold" && !mode_button) return;
    if (auto* clock = frame_clock()) {
      activity_clock_ = clock;
      activity_liveness_ = clock->liveness_token();
      activity_id_ = clock->subscribe_activity([this](float) {
        if (action_id_ == "load_program" || action_id_ == "load_performance") {
          const bool program = program_mode_
              ? program_mode_->load(std::memory_order_acquire)
              : action_id_ == "load_program";
          const bool lit = action_id_ == "load_program" ? program : !program;
          if (!last_mode_lit_ || *last_mode_lit_ != lit) {
            last_mode_lit_ = lit;
            request_repaint();
          }
          return;
        }
        const bool lit = nodal_arp_hold_for_part(
            g_nodal_arp_hold_mask.load(std::memory_order_acquire),
            g_nodal_selected_part.load(std::memory_order_acquire));
        if (lit != last_arp_hold_lit_) {
          last_arp_hold_lit_ = lit;
          request_repaint();
        }
      });
    }
  }

  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    const auto bounds = local_bounds();
    const float hit_width = source_hit_width() * bounds.width / 70.0f;
    PULP_TRACE_INSTANT_ARGS("state", "nodal_button_hit_test", "id", source_id_.c_str(),
                            "x", point.x, "y", point.y);
    if (hit_width <= bounds.width)
      return pulp::view::View::hit_test(point);
    if (point.x < 0.0f || point.x > hit_width ||
        point.y < 0.0f ||
        point.y > bounds.height)
      return nullptr;
    return this;
  }

  void set_control_value(float value) override {
    value_ = std::clamp(value, 0.0f, 1.0f);
    request_repaint();
  }

  float control_value() const override { return value_; }
  bool wants_mouse_input() const override {
    if (action_id_ == "arp_hold" &&
        g_nodal_lfo2_panel_visible.load(std::memory_order_acquire))
      return false;
    return visible_page_ < 0 ||
           g_nodal_page.load(std::memory_order_acquire) == visible_page_;
  }

  void on_mouse_down(pulp::view::Point pos) override {
    if (action_id_ == "arp_enabled") {
      // ArpEnabled is bound to the nine-value Lfo2Dest enum (0..8).
      const int raw = std::clamp(static_cast<int>(std::lround(value_ * 8.0f)), 0, 8);
      const bool enabled = raw != 3 && raw != 4 && raw != 7;
      value_ = static_cast<float>(enabled ? 3 : 0) / 8.0f;
      request_repaint();
      if (on_control_changed) on_control_changed(value_);
      return;
    }
    const bool momentary = !action_id_.empty() && action_id_ != "arp_enabled" &&
                           action_id_ != "vm_map" && action_id_ != "ring_mod";
    if (action_id_ != "arp_hold")
      value_ = momentary ? 1.0f : (value_ >= 0.5f ? 0.0f : 1.0f);
    if (action_id_ == "vm_map")
      g_nodal_vm_map_mode.store(value_ >= 0.5f, std::memory_order_release);
    if (action_id_ == "vm_map")
      if (vm_map_mode_)
        vm_map_mode_->store(value_ >= 0.5f, std::memory_order_release);
    if (action_id_ == "load_program" || action_id_ == "load_performance") {
      const bool program = action_id_ == "load_program";
      if (program_mode_)
        program_mode_->store(program, std::memory_order_release);
      value_ = 1.0f;
    }
    if (const auto action = nodal_action_for_id(action_id_)) {
      if (actions_) actions_->fetch_or(action, std::memory_order_release);
      PULP_TRACE_INSTANT_ARGS("state", "nodal_action", "action", action,
                              "x", pos.x, "y", pos.y);
    }
    request_repaint();
    if (on_control_changed) on_control_changed(value_);
  }

  void on_mouse_up(pulp::view::Point) override {
    if (action_id_.empty() || action_id_ == "arp_enabled" || action_id_ == "vm_map" ||
        action_id_ == "ring_mod") return;
    if (action_id_ != "arp_hold") value_ = 0.0f;
    request_repaint();
  }

  void paint(pulp::canvas::Canvas& canvas) override {
    if (visible_page_ >= 0 &&
        g_nodal_page.load(std::memory_order_acquire) != visible_page_)
      return;
    if (action_id_ == "arp_hold" &&
        g_nodal_lfo2_panel_visible.load(std::memory_order_acquire))
      return;
    const auto bounds = local_bounds();
    // The source Store button is a separate sprite, absent from the static
    // panel bitmap. Draw its authored normal/pressed frames at the hit target.
    if (action_id_ == "store") {
      canvas.draw_image_from_static_data_rect(
          kNodalRedButtonPng, kNodalRedButtonPngSize,
          0.0f, value_ >= 0.5f ? 47.0f : 0.0f, 99.0f, 47.0f,
          0.0f, 0.0f, bounds.width, bounds.height);
      return;
    }
    // The source artwork already contains the button/pill and its labels.  Do
    // not paint an opaque sprite over it: that used to erase Hold/ARP,
    // waveform, filter, octave, and destination rows.  This layer owns only
    // the state LED, leaving the authored chrome visible and clickable.
    // Every source button_round, including VM Map, centers the LED in its
    // 70dp sprite. The wider buttonhittest changes input geometry only.
    const float cx = nodal_button_sprite_center(bounds.width);
    const float cy = nodal_button_sprite_center(bounds.height);
    if (program_mode_ && action_id_ == "load_program")
      value_ = program_mode_->load(std::memory_order_acquire) ? 1.0f : 0.0f;
    else if (program_mode_ && action_id_ == "load_performance")
      value_ = program_mode_->load(std::memory_order_acquire) ? 0.0f : 1.0f;
    const int raw = std::clamp(static_cast<int>(std::lround(value_ * 8.0f)), 0, 8);
    const bool arp_enabled = raw != 3 && raw != 4 && raw != 7;
    const bool lit = action_id_ == "arp_hold"
        ? nodal_arp_hold_for_part(g_nodal_arp_hold_mask.load(std::memory_order_acquire),
                                  g_nodal_selected_part.load(std::memory_order_acquire))
        : action_id_ == "arp_enabled" ? arp_enabled : value_ >= 0.5f;
    draw_nodal_led(canvas, cx, cy, std::min(bounds.width, bounds.height), lit);
  }

private:
  void detach_activity() {
    if (activity_clock_ && activity_id_ >= 0 && !activity_liveness_.expired())
      activity_clock_->unsubscribe_activity(activity_id_);
    activity_clock_ = nullptr;
    activity_id_ = -1;
    activity_liveness_.reset();
  }

  float source_hit_width() const {
    // Widths copied from n2xTrancy.rml buttonhittest declarations.
    // The Performance page uses the same 70dp LED sprite but gives each
    // trigger row a 350dp pill hit target. Keyboard Split spans its full
    // 420dp row. Keep this interaction geometry separate from the painted
    // sprite so the source labels and panel artwork remain untouched.
    if (source_id_ == "perf_keyboard_split") return 420.0f;
    if (source_id_.starts_with("perf_filter_trigger_") ||
        source_id_.starts_with("perf_amp_trigger_") ||
        source_id_.starts_with("perf_morph_trigger_")) return 350.0f;
    if (source_id_ == "arp_hold") return 162.0f;
    if (source_id_ == "arp_enabled") return 160.0f;
    if (source_id_ == "vm_map" || source_id_ == "auto" ||
        source_id_ == "unison" || source_id_ == "voice_mode" ||
        source_id_ == "osc2_keytrack" || source_id_ == "filter_velocity" ||
        source_id_ == "distortion") return 190.0f;
    if (source_id_ == "ring_mod" || source_id_ == "sync" ||
        source_id_ == "load_program" || source_id_ == "load_performance" ||
        source_id_ == "octave_shift" || source_id_ == "modwheel_dest")
      return 220.0f;
    return 70.0f;
  }

  float value_ = 0.0f;
  int visible_page_ = 0;
  std::string action_id_;
  std::string source_id_;
  pulp::view::FrameClock* activity_clock_ = nullptr;
  std::weak_ptr<const void> activity_liveness_;
  int activity_id_ = -1;
  bool last_arp_hold_lit_ = false;
  std::optional<bool> last_mode_lit_;
  std::atomic<uint32_t>* actions_ = nullptr;
  std::atomic<bool>* vm_map_mode_ = nullptr;
  std::atomic<bool>* program_mode_ = nullptr;
};

class NodalPresetButton final : public pulp::view::View {
public:
  NodalPresetButton(std::string action_id, std::atomic<uint64_t>* patch_request,
                    std::atomic<bool>* program_mode,
                    std::shared_ptr<NodalStoreInstanceContext> context)
      : action_id_(std::move(action_id)), patch_request_(patch_request),
        program_mode_(program_mode), context_(std::move(context)) {
    set_z_index(100);
  }
  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    return pulp::view::View::hit_test(point);
  }
  bool wants_mouse_input() const override {
    return is_global() || g_nodal_page.load(std::memory_order_acquire) == 0;
  }
  void on_mouse_down(pulp::view::Point pos) override {
    // Some hosts deliver a second press while the first pointer sequence is
    // still active (notably when the AU editor is refreshed during a tap).
    // Treat that as the same gesture; otherwise one visible tap advances two
    // presets and makes every other arrow press appear to do nothing.
    if (pressed_) return;
    pressed_ = true;
    if (const auto action = nodal_action_for_id(action_id_)) {
      nodal_step_preset(
          action_id_ == "preset_next", patch_request_, context_,
          program_mode_ && program_mode_->load(std::memory_order_acquire));
      PULP_TRACE_INSTANT_ARGS("state", "nodal_action", "action", action,
                              "x", pos.x, "y", pos.y);
    }
    request_repaint();
  }
  void on_mouse_up(pulp::view::Point) override {
    pressed_ = false;
    request_repaint();
  }
  void paint(pulp::canvas::Canvas& canvas) override {
    if (!is_global() && g_nodal_page.load(std::memory_order_acquire) != 0) return;
    const auto bounds = local_bounds();
    canvas.draw_image_from_static_data_rect(kNodalBlackButtonPng, kNodalBlackButtonPngSize,
                                     0.0f, pressed_ ? 47.0f : 0.0f, 99.0f, 47.0f,
                                     0.0f, 0.0f, bounds.width, bounds.height);
  }
private:
  bool is_global() const {
    return action_id_ == "preset_previous" || action_id_ == "preset_next";
  }
  std::string action_id_;
  std::atomic<uint64_t>* patch_request_ = nullptr;
  std::atomic<bool>* program_mode_ = nullptr;
  std::shared_ptr<NodalStoreInstanceContext> context_;
  bool pressed_ = false;
};

class NodalStatusLabel final : public pulp::view::View {
public:
  explicit NodalStatusLabel(std::string text) : text_(std::move(text)) {
    std::lock_guard lock(g_nodal_status_label_mutex);
    g_nodal_status_label = this;
  }
  ~NodalStatusLabel() override {
    std::lock_guard lock(g_nodal_status_label_mutex);
    if (g_nodal_status_label == this)
      g_nodal_status_label = nullptr;
  }
  bool wants_mouse_input() const override { return false; }
  void paint(pulp::canvas::Canvas& canvas) override {
    const auto bounds = local_bounds();
    canvas.set_fill_color(pulp::canvas::Color::rgba8(248, 248, 248));
    canvas.set_font("system-ui", std::max(8.0f, bounds.height * 0.38f));
    canvas.set_text_align(pulp::canvas::TextAlign::left);
    std::string text = text_;
    if (text_ == "__NODAL_ROM_STATUS__") {
      const auto status = g_nodal_rom_status.load(std::memory_order_acquire);
      text = nodal_rom_selector_text(status, nodal_rom_display_name());
    }
    canvas.fill_text(text, 2.0f, bounds.height * 0.70f);
  }
private:
  std::string text_;
};

// n2xEditor creates a disabled RomSelector combo, populates it with the one
// valid image returned by RomLoader::findROM(), and disables pointer events.
// Keep this as a named native control so the source UX contract is explicit;
// the footer panel supplies the authored combo chrome underneath it.
class NodalRomSelector final : public pulp::view::View {
public:
  NodalRomSelector() {
    std::lock_guard lock(g_nodal_status_label_mutex);
    g_nodal_status_label = this;
  }
  ~NodalRomSelector() override {
    std::lock_guard lock(g_nodal_status_label_mutex);
    if (g_nodal_status_label == this)
      g_nodal_status_label = nullptr;
  }
  bool wants_mouse_input() const override { return kNodalRomSelectorInteractive; }

  pulp::view::View* hit_test(pulp::view::Point) override { return nullptr; }

  void paint(pulp::canvas::Canvas& canvas) override {
    const auto bounds = local_bounds();
    const auto status = g_nodal_rom_status.load(std::memory_order_acquire);
    const auto text = nodal_rom_selector_text(status, nodal_rom_display_name());
    canvas.set_fill_color(pulp::canvas::Color::rgba8(248, 248, 248));
    canvas.set_font("system-ui", std::max(8.0f, bounds.height * 0.70f));
    canvas.set_text_align(pulp::canvas::TextAlign::left);
    canvas.fill_text(text, 2.0f, bounds.height * 0.74f);
  }
};

void register_nodal_rom_selector() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.rom_selector",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalRomSelector>();
        });
    return true;
  }();
  (void)registered;
}

void request_nodal_status_repaint() {
  std::lock_guard lock(g_nodal_status_label_mutex);
  if (g_nodal_status_label)
    g_nodal_status_label->request_repaint();
}

// The source O2Pitch_LED is a derived indicator, not a second parameter.  It
// lights when Osc 2 pitch is on an octave boundary and clicking it rounds
// the same osc2_pitch parameter to the nearest boundary.
class NodalOsc2OctaveLed final : public pulp::view::View,
                                public pulp::view::DesignControl {
public:
  void set_control_value(float value) override {
    value_ = std::clamp(value, 0.0f, 1.0f);
    request_repaint();
  }
  float control_value() const override { return value_; }
  bool wants_mouse_input() const override {
    return g_nodal_page.load(std::memory_order_acquire) == 0;
  }
  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    return pulp::view::View::hit_test(point);
  }
  void on_mouse_down(pulp::view::Point) override {
    const int raw = std::clamp(static_cast<int>(std::lround(value_ * 127.0f)), 0, 127);
    // Match Gearmulator's OctLed::onClick: (value + 6) / 12 * 12.
    const int quantized = std::clamp(((raw + 6) / 12) * 12, 0, 120);
    if (quantized == raw) return;
    set_control_value(static_cast<float>(quantized) / 127.0f);
    if (on_control_changed) on_control_changed(control_value());
  }
  void paint(pulp::canvas::Canvas& canvas) override {
    if (g_nodal_page.load(std::memory_order_acquire) != 0) return;
    const auto bounds = local_bounds();
    const int raw = std::clamp(static_cast<int>(std::lround(value_ * 127.0f)), 0, 127);
    const bool octave = raw % 12 == 0;
    const float cx = nodal_button_sprite_center(bounds.width);
    const float cy = nodal_button_sprite_center(bounds.height);
    draw_nodal_led(canvas, cx, cy, std::min(bounds.width, bounds.height), octave);
  }
private:
  float value_ = 0.0f;
};

class NodalPatchNameLabel final : public pulp::view::View {
public:
  explicit NodalPatchNameLabel(std::shared_ptr<NodalStoreInstanceContext> context)
      : context_(std::move(context)) {
    if (context_) {
      std::lock_guard lock(context_->patch_name_label_mutex);
      context_->patch_name_label = this;
    }
  }
  ~NodalPatchNameLabel() override {
    detach_activity();
    if (context_) {
      std::lock_guard lock(context_->patch_name_label_mutex);
      if (context_->patch_name_label == this)
        context_->patch_name_label = nullptr;
    }
  }
  bool wants_mouse_input() const override { return false; }

  void on_frame_clock_changed() override {
    detach_activity();
    if (auto* clock = frame_clock()) {
      activity_clock_ = clock;
      activity_liveness_ = clock->liveness_token();
      activity_id_ = clock->subscribe_activity([this](float dt) {
        advance_lcd(dt);
      });
    }
  }

  // The framework LCD advances one visual character at a time.  A period belongs
  // to the preceding seven-segment character, so it is included in the
  // window without consuming one of the three positions.
  static std::string lcd_window(std::string_view text, std::size_t offset) {
    if (text.empty()) return "---";

    std::size_t raw = 0;
    std::size_t consumed = 0;
    while (raw < text.size() && consumed < offset) {
      if (text[raw] != '.') ++consumed;
      ++raw;
    }

    const auto begin = raw;
    std::size_t visible = 0;
    while (raw < text.size() && visible < 3) {
      if (text[raw] != '.') ++visible;
      ++raw;
    }
    return std::string(text.substr(begin, raw - begin));
  }

  // Synchronize the small source string only when Browser selection changes;
  // the equality check avoids copying or allocating on steady-state frames.
  bool sync_source_name() {
    if (!context_) return false;
    std::lock_guard lock(context_->patch_name_mutex);
    if (context_->active_patch_name == source_name_) return false;
    source_name_ = context_->active_patch_name;
    offset_ = 0;
    elapsed_ = 0.0f;
    phase_ = Phase::Start;
    displayed_ = lcd_window(source_name_, 0);
    return true;
  }

  void advance_lcd(float dt) {
    const bool changed = sync_source_name();
    if (changed) request_repaint();

    if (source_name_.empty() || displayed_ == source_name_) {
      return;
    }

    elapsed_ += std::max(0.0f, dt);
    bool display_changed = false;
    // Host frame deltas are normally one vsync.  The loop also handles a
    // delayed frame without dropping the original phase/timing contract.
    for (;;) {
      const float delay = phase_ == Phase::Scroll ? 0.5f : 1.0f;
      if (elapsed_ < delay) break;
      elapsed_ -= delay;

      if (phase_ == Phase::End) {
        offset_ = 0;
        displayed_ = lcd_window(source_name_, offset_);
        phase_ = Phase::Start;
        display_changed = true;
        continue;
      }

      ++offset_;
      const auto next = lcd_window(source_name_, offset_);
      // Match the source's byte-length guard.  This preserves periods that
      // ride on a preceding character while ending at the same point.
      if (next.size() < 3) {
        phase_ = Phase::End;
        elapsed_ = 0.0f;
        break;
      }
      displayed_ = next;
      display_changed = true;
      phase_ = Phase::Scroll;
    }

    if (display_changed) request_repaint();
  }

  // Activity subscribers are sampled before the host decides whether to
  // repaint. This keeps a long LCD name's timer alive without forcing the
  // whole editor to render every vsync (which would hurt knob drags).
  void advance_animations(float dt) override {
    if (activity_id_ < 0) advance_lcd(dt);
  }

  void paint(pulp::canvas::Canvas& canvas) override {
    // The repaint request is issued by the Browser action; this call keeps a
    // fresh editor instance correct even when its first paint races that
    // request, without allocating on every frame.
    sync_source_name();
    const auto bounds = local_bounds();
    // The source LCD is a dark, three-segment DSEG7 display. Long names use
    // the cached three-position visual window advanced above.
    // n2xTrancy .txt: #ff0000, 42dp bold italic in a 62dp line box.
    // RmlUi InlineBoxBase::GetStrut centers ascent+descent within that box.
    canvas.set_fill_color(pulp::canvas::Color::rgba8(255, 0, 0));
    canvas.set_font_full("DSEG7 Classic", bounds.height * (42.0f / 62.0f),
                         700, 1, 0.0f);
    if (font_line_height_ != bounds.height) {
      const auto metrics = canvas.measure_text_full("---");
      text_baseline_ = metrics.ascent +
          0.5f * (bounds.height - metrics.ascent - metrics.descent);
      font_line_height_ = bounds.height;
    }
    canvas.set_text_align(pulp::canvas::TextAlign::left);
    canvas.fill_text(displayed_, 0.0f, text_baseline_);
  }

private:
  void detach_activity() {
    if (activity_clock_ && activity_id_ >= 0 && !activity_liveness_.expired())
      activity_clock_->unsubscribe_activity(activity_id_);
    activity_clock_ = nullptr;
    activity_id_ = -1;
    activity_liveness_.reset();
  }

  enum class Phase : uint8_t { Start, Scroll, End };
  std::string source_name_;
  std::string displayed_ = "---";
  float font_line_height_ = -1.0f;
  float text_baseline_ = 0.0f;
  std::size_t offset_ = 0;
  float elapsed_ = 0.0f;
  Phase phase_ = Phase::Start;
  pulp::view::FrameClock* activity_clock_ = nullptr;
  std::weak_ptr<const void> activity_liveness_;
  int activity_id_ = -1;
  std::shared_ptr<NodalStoreInstanceContext> context_;
};

void request_nodal_patch_name_repaint(
    const std::shared_ptr<NodalStoreInstanceContext>& context) {
  if (!context) return;
  // Publish LCD metadata independently of DSP/state completion. The RmlUi
  // label observer must see a browser rename/selection even when no parameter
  // value changed and the native label is not instantiated.
  context->label_generation.fetch_add(1, std::memory_order_release);
  std::lock_guard lock(context->patch_name_label_mutex);
  if (context->patch_name_label)
    context->patch_name_label->request_repaint();
}

class NodalSpriteChoice final : public pulp::view::View,
                                public pulp::view::DesignControl {
public:
  explicit NodalSpriteChoice(int option_count, std::string id = {})
      : option_count_(std::max(1, option_count)),
        id_(std::move(id)), conditional_lfo2_(id_ == "lfo2_dest") {
    // The source panel artwork is a later sibling; the interactive pill must
    // win over it across the expanded label area as well as the LED sprite.
    set_z_index(100);
    // The source RML keeps a 70dp LED sprite but gives its adjacent label
    // pill a wider buttonhittest (170--220dp). Keep paint unchanged while
    // exposing that authored interaction area to the parent dispatcher.
    set_hit_slop(0.0f, (source_hit_width() - 70.0f) * kNodalUiScale,
                 0.0f, 0.0f);
  }

  void set_control_value(float value) override {
    value_ = std::clamp(value, 0.0f, 1.0f);
    request_repaint();
  }

  float control_value() const override { return value_; }
  bool wants_mouse_input() const override {
    return nodal_is_footer_control(id_) ||
           g_nodal_page.load(std::memory_order_acquire) == 0;
  }
  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    PULP_TRACE_INSTANT_ARGS("state", "nodal_choice_hit_test", "id", id_.c_str(),
                            "x", point.x, "y", point.y);
    // The frame keeps one bounding box for the LFO2 and arpeggiator stacks.
    // Reject the two unpainted tail rows when the three-row LFO2 panel shows.
    const int rows = visible_rows();
    // Row offsets are source dp; derive local units from the 70dp sprite.
    const float last_top = row_top(rows - 1) * local_bounds().width / 70.0f;
    const auto bounds = local_bounds();
    const float hit_width = source_hit_width() * bounds.width / 70.0f;
    // Include the full visible top of the first pill. The source hit-box's
    // 20dp inset rejects a pointer on the painted pill at this editor scale.
    // Return directly because the pill extends beyond the paint box; the
    // parent admitted it via hit_slop().
    if (point.x < 0.0f || point.x > hit_width ||
        point.y < 0.0f ||
        point.y > last_top + bounds.width)
      return nullptr;
    return this;
  }

  void on_mouse_down(pulp::view::Point pos) override {
    if (id_ == "auto" || id_ == "unison") {
      // The source has one toggle button with implicit valueOn=1/valueOff=0.
      // Auto's wider 0..4 parameter domain must not make this a five-row list.
      // Unison is also one authored pill; treating its two metadata values as
      // stacked rows makes a second click select the already-active row.
      const int raw = selected_index() == 1 ? 0 : 1;
      value_ = static_cast<float>(raw) /
               static_cast<float>(std::max(1, option_count_ - 1));
      request_repaint();
      if (on_control_changed) on_control_changed(value_);
      return;
    }
    const auto bounds = local_bounds();
    const int rows = visible_rows();
    const float first_center = nodal_button_sprite_center(bounds.width);
    const float pitch = rows > 1 ? bounds.width * (37.0f / 70.0f) : 0.0f;
    const int row = std::clamp(static_cast<int>(std::lround(
                                  pitch > 0.0f ? (pos.y - first_center) / pitch : 0.0f)),
                               0, rows - 1);
    const int option = option_for_row(row);
    PULP_TRACE_INSTANT_ARGS("state", "nodal_choice_row", "row", row,
                            "options", option_count_, "value", option);
    value_ = option_count_ == 1
                 ? 0.0f
                 : static_cast<float>(option) / static_cast<float>(option_count_ - 1);
    request_repaint();
    if (on_control_changed) on_control_changed(value_);
  }

  void paint(pulp::canvas::Canvas& canvas) override {
    if (!wants_mouse_input())
      return;
    const auto bounds = local_bounds();
    // Choice controls cover authored multi-row lists. Draw one LED per row,
    // with the selected row green, while preserving every source label and
    // pill. A single-row choice naturally reduces to the ordinary toggle dot.
    const int rows = visible_rows();
    const float first_center = nodal_button_sprite_center(bounds.width);
    for (int row = 0; row < rows; ++row) {
      const float cx = nodal_button_sprite_center(bounds.width);
      const float cy = first_center + row_top(row) * bounds.width / 70.0f;
      draw_nodal_led(canvas, cx, cy, bounds.width,
                     id_ == "auto" || id_ == "unison" ? selected_index() == 1
                                   : option_for_row(row) == selected_index());
    }
  }

private:
  float row_top(int row) const {
    float top = static_cast<float>(row) * 37.0f;
    // The source RML nudges the final row of these stacks below the regular
    // 37dp rhythm. Keep the sprite and hit boundary on the authored row.
    if (id_ == "filter_keytrack" && row == 3) top += 2.0f;
    if ((id_ == "octave_shift" || id_ == "modwheel_dest") && row == 4)
      top += 1.0f;
    return top;
  }

  float source_hit_width() const {
    // Widths copied from n2xTrancy.rml buttonhittest declarations.
    if (id_ == "lfo2_dest") return lfo2_panel() ? 170.0f : 200.0f;
    if (id_ == "lfo1_waveform" || id_ == "lfo1_dest" ||
        id_ == "osc1_waveform" || id_ == "osc2_waveform") return 170.0f;
    if (id_ == "voice_mode" || id_ == "osc2_keytrack" || id_ == "auto")
      return 190.0f;
    if (id_ == "filter_type" || id_ == "mod_env_dest") return 200.0f;
    if (id_ == "filter_keytrack" || id_ == "octave_shift" ||
        id_ == "modwheel_dest") return 220.0f;
    return 170.0f;
  }

  bool lfo2_panel() const {
    const int value = selected_index();
    return value == 3 || value == 4 || value == 7;
  }
  int visible_rows() const {
    if (conditional_lfo2_) return lfo2_panel() ? 3 : 5;
    // AUTO is a single authored footer pill. Its parameter metadata is
    // represented as a choice, but the source skin has one button and one
    // LED; never paint the extra metadata rows into the footer.
    if (id_ == "auto" || id_ == "unison") return 1;
    // The parameter has five possible values, but this skin exposes three
    // Mod Env destination buttons. Painting all five adds stray dots below
    // the source artwork and reads past mod_env_values in option_for_row.
    if (id_ == "mod_env_dest") return 3;
    return option_count_;
  }
  int option_for_row(int row) const {
    static constexpr int lfo2_values[] = {4, 3, 7};
    static constexpr int arp_values[] = {6, 1, 0, 2, 5};
    if (conditional_lfo2_) return lfo2_panel() ? lfo2_values[row] : arp_values[row];
    static constexpr int lfo1_values[] = {4, 2, 0, 3, 1};
    static constexpr int osc1_values[] = {3, 2, 1, 0};
    static constexpr int osc2_values[] = {2, 1, 0, 3};
    static constexpr int mod_env_values[] = {1, 2, 0};
    static constexpr int filter_values[] = {2, 1, 0, 3, 4, 5};
    static constexpr int voice_values[] = {2, 1, 0};
    static constexpr int modwheel_values[] = {4, 2, 0, 3, 1};
    if (id_ == "lfo1_waveform" || id_ == "lfo1_dest" || id_ == "modwheel_dest")
      return id_ == "modwheel_dest" ? modwheel_values[row] : lfo1_values[row];
    if (id_ == "osc1_waveform") return osc1_values[row];
    if (id_ == "osc2_waveform") return osc2_values[row];
    if (id_ == "mod_env_dest") return mod_env_values[row];
    if (id_ == "filter_type") return filter_values[row];
    if (id_ == "voice_mode") return voice_values[row];
    return row;
  }
  int selected_index() const {
    return std::clamp(static_cast<int>(std::lround(
                           value_ * static_cast<float>(option_count_ - 1))),
                      0, option_count_ - 1);
  }

  int option_count_ = 1;
  std::string id_;
  bool conditional_lfo2_ = false;
  float value_ = 0.0f;
};

class NodalNumericChoice final : public pulp::view::ComboBox,
                                public pulp::view::DesignControl {
public:
  NodalNumericChoice(int option_count, std::vector<std::string> labels = {},
                     int label_offset = 0, std::string id = {})
      : option_count_(std::max(1, option_count)), labels_(std::move(labels)),
        label_offset_(label_offset), id_(std::move(id)) {
    if (labels_.size() != static_cast<std::size_t>(option_count_)) {
      labels_.clear();
      labels_.reserve(static_cast<std::size_t>(option_count_));
      const bool midi_channel = id_.find("midi_channel") != std::string::npos;
      const bool note_number = id_.find("split_point") != std::string::npos ||
                               id_.find("_note_") != std::string::npos;
      static constexpr const char* notes[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
      for (int i = 0; i < option_count_; ++i) {
        const int value = i + label_offset_;
        if (midi_channel) labels_.push_back(value == 16 ? "Off" : std::to_string(value + 1));
        else if (note_number) {
          const int octave = value / 12 - 2;
          labels_.push_back(value >= 0 && value < 128 ? std::string(notes[value % 12]) + std::to_string(octave) : std::to_string(value));
        } else labels_.push_back(std::to_string(value));
      }
    }
    set_items(labels_);
    set_selected_silent(0);
    on_change = [this](int index) {
      value_ = option_count_ == 1
                   ? 0.0f
                   : static_cast<float>(index) /
                         static_cast<float>(option_count_ - 1);
      PULP_TRACE_INSTANT_ARGS("state", "nodal_choice_select", "index", index,
                             "options", option_count_);
      if (on_control_changed) on_control_changed(value_);
      request_repaint();
    };
  }

  void set_control_value(float value) override {
    value_ = std::clamp(value, 0.0f, 1.0f);
    const int index = selected_index();
    set_selected_silent(index);
    request_repaint();
  }

  float control_value() const override { return value_; }
  bool wants_mouse_input() const override {
    return g_nodal_page.load(std::memory_order_acquire) == 2;
  }
  void on_mouse_event(const pulp::view::MouseEvent& event) override {
    const bool was_closed = !is_open();
    pulp::view::ComboBox::on_mouse_event(event);
    // The Cocoa probe uses this opt-in receipt to verify the labels rendered
    // by the live dropdown.  Keeping it behind an environment path makes the
    // check observational and leaves normal plugin instances untouched.
    if (was_closed && is_open()) {
      if (const char* path = NODAL_TEST_ENV("PULP_GUI_PROBE_COMBO_LABELS");
          path && *path) {
        std::ofstream output(path, std::ios::app);
        if (output) {
          output << id_ << "\t";
          for (std::size_t i = 0; i < labels_.size(); ++i) {
            if (i) output << '|';
            output << labels_[i];
          }
          output << '\n';
        }
      }
    }
  }
  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    return pulp::view::ComboBox::hit_test(point);
  }

  void paint(pulp::canvas::Canvas& canvas) override {
    if (g_nodal_page.load(std::memory_order_acquire) != 2)
      return;
    if (is_open()) {
      pulp::view::ComboBox::paint(canvas);
      return;
    }
    const auto bounds = local_bounds();
    // The performance skin already contains the rounded black dropdown and
    // arrow. Painting an opaque rectangle here erased that authored chrome
    // and produced the visibly wrong square bars in the AU. This overlay only
    // supplies the current value text.
    canvas.set_fill_color(pulp::canvas::Color::rgba8(230, 230, 230));
    canvas.set_font("system-ui", std::max(11.0f, bounds.height * 0.52f));
    canvas.set_text_align(pulp::canvas::TextAlign::center);
    const auto index = selected_index();
    const auto text = labels_.size() == static_cast<std::size_t>(option_count_)
                          ? labels_[static_cast<std::size_t>(index)]
                          : std::to_string(index);
    canvas.fill_text(text, bounds.width * 0.5f, bounds.height * 0.72f);
  }

private:
  int selected_index() const {
    return std::clamp(static_cast<int>(std::lround(
                           value_ * static_cast<float>(option_count_ - 1))),
                      0, option_count_ - 1);
  }

  int option_count_ = 1;
  int label_offset_ = 0;
  float value_ = 0.0f;
  std::vector<std::string> labels_;
  std::string id_;
};

class NodalMidiPortChoice final : public pulp::view::ComboBox {
public:
  explicit NodalMidiPortChoice(bool input, NodalPhysicalMidi* manager)
      : input_(input), manager_(manager) {
    on_change = [this](int index) {
      if (!manager_) return;
      if (index < 0 || static_cast<std::size_t>(index) >= ids_.size()) return;
      manager_->select(input_ ? NodalMidiDirection::Input : NodalMidiDirection::Output,
                       ids_[static_cast<std::size_t>(index)]);
      refresh(false);
      request_repaint();
    };
    refresh();
  }

  bool wants_mouse_input() const override {
    return g_nodal_page.load(std::memory_order_acquire) == 2;
  }
  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    return pulp::view::ComboBox::hit_test(point);
  }
  void on_mouse_event(const pulp::view::MouseEvent& event) override {
    // Refresh only on the interaction that opens the menu. Enumerating
    // CoreMIDI is synchronous and must never run in paint() or knob drags.
    if (!is_open() && event.isPress()) refresh();
    pulp::view::ComboBox::on_mouse_event(event);
  }
  void paint(pulp::canvas::Canvas& canvas) override {
    if (!wants_mouse_input()) return;
    if (is_open()) {
      pulp::view::ComboBox::paint(canvas);
      return;
    }
    const auto bounds = local_bounds();
    canvas.set_fill_color(pulp::canvas::Color::rgba8(230, 230, 230));
    canvas.set_font("system-ui", std::max(11.0f, bounds.height * 0.52f));
    canvas.set_text_align(pulp::canvas::TextAlign::center);
    const auto index = std::clamp(selected_, 0, static_cast<int>(labels_.size()) - 1);
    canvas.fill_text(labels_.empty() || index == 0 ? "<none>" : labels_[static_cast<std::size_t>(index)],
                    bounds.width * 0.5f, bounds.height * 0.72f);
  }

private:
  void refresh(bool enumerate = true) {
    const auto snapshot = manager_ ? manager_->snapshot(
        input_ ? NodalMidiDirection::Input : NodalMidiDirection::Output, enumerate) : NodalMidiPorts{};
    std::vector<std::string> labels{"<none>"};
    ids_ = {""};
    selected_ = 0;
    for (const auto& port : snapshot.ports) {
      labels.push_back(port.name); ids_.push_back(port.id);
      if (port.id == snapshot.selected_id) selected_ = static_cast<int>(ids_.size()) - 1;
    }
    if (labels != labels_) { labels_ = std::move(labels); set_items(labels_); }
    set_selected_silent(selected_);
  }

  bool input_ = true;
  NodalPhysicalMidi* manager_ = nullptr;
  std::vector<std::string> ids_;
  int selected_ = 0;
  std::vector<std::string> labels_;
};

// The two main-page sync widgets are authored as horizontal range inputs in
// the original RML.  They are separate from the eight page-3 combo boxes.
class NodalHorizontalChoice final : public pulp::view::View,
                                    public pulp::view::DesignControl {
public:
  explicit NodalHorizontalChoice(int option_count)
      : option_count_(std::max(1, option_count)) {
    // The authored range is only 40 design px tall and becomes ~17 px at the
    // default AU size. Preserve the visual bounds while giving the gesture a
    // practical mouse target for REAPER/Logic's fitted editor.
    set_hit_slop(12.0f);
    // Keep the main-page range above the dense performance overlay list. The
    // latter is hidden visually on Main but remains a sibling in the native
    // tree, so insertion order alone is not a safe z-order contract.
    set_z_index(100);
  }

  void set_control_value(float value) override {
    value_ = std::clamp(value, 0.0f, 1.0f);
    request_repaint();
  }
  float control_value() const override { return value_; }
  bool wants_mouse_input() const override {
    return g_nodal_page.load(std::memory_order_acquire) == 0;
  }
  pulp::view::View* hit_test(pulp::view::Point point) override {
    if (!wants_mouse_input()) return nullptr;
    return pulp::view::View::hit_test(point);
  }
  void on_mouse_down(pulp::view::Point pos) override {
    set_from_x(pos.x);
  }
  void on_mouse_drag(pulp::view::Point pos) override {
    set_from_x(pos.x);
  }

  void paint(pulp::canvas::Canvas& canvas) override {
    if (g_nodal_page.load(std::memory_order_acquire) != 0) return;
    const auto bounds = local_bounds();
    // The range well is already baked into both source panels. Draw the
    // source's 40dp thumb at the matching 20..120dp center travel.
    const float thumb = bounds.height;
    const float marker = slider_inset(thumb) +
        (bounds.width - thumb) * value_;
    canvas.draw_image_from_static_data_rect(
        kNodalHSliderPng, kNodalHSliderPngSize,
        0.0f, 0.0f, 40.0f, 40.0f,
        marker - thumb * 0.5f, 0.0f, thumb, thumb);
  }

private:
  void set_from_x(float x) {
    const auto bounds = local_bounds();
    const float inset = slider_inset(bounds.height);
    const float normalized = (bounds.width > inset * 2.0f)
                                 ? (x - inset) / (bounds.width - inset * 2.0f)
                                 : 0.0f;
    const int index = std::clamp(static_cast<int>(std::lround(
                                      std::clamp(normalized, 0.0f, 1.0f) *
                                      static_cast<float>(option_count_ - 1))),
                                 0, option_count_ - 1);
    value_ = option_count_ == 1
                 ? 0.0f
                 : static_cast<float>(index) / static_cast<float>(option_count_ - 1);
    PULP_TRACE_INSTANT_ARGS("state", "nodal_sync_drag", "index", index,
                            "options", option_count_);
    request_repaint();
    if (on_control_changed) on_control_changed(value_);
  }
  static float slider_inset(float thumb) {
    return thumb * 0.5f;
  }
  int option_count_ = 1;
  float value_ = 0.0f;
};

class NodalConditionalLfo2Panel final : public pulp::view::View,
                                        public pulp::view::DesignControl {
public:
  void set_control_value(float value) override {
    value_ = std::clamp(value, 0.0f, 1.0f);
    const int destination = std::clamp(
        static_cast<int>(std::lround(value_ * 8.0f)), 0, 8);
    g_nodal_lfo2_panel_visible.store(destination == 3 || destination == 4 ||
                                         destination == 7,
                                     std::memory_order_release);
    request_repaint();
  }

  float control_value() const override { return value_; }

  void paint(pulp::canvas::Canvas& canvas) override {
    if (g_nodal_page.load(std::memory_order_acquire) != 0)
      return;
    const auto bounds = local_bounds();
    // The source RML condition selects the dedicated LFO2 panel for values
    // 3,4,7 and the arpeggiator panel for 0,1,2,5,6,8. The manifest range is
    // 0..8, so normalized values are converted to the source integer domain.
    const int destination = std::clamp(
        static_cast<int>(std::lround(value_ * 8.0f)), 0, 8);
    const bool lfo2 = destination == 3 || destination == 4 || destination == 7;
    const auto* data = lfo2 ? kNodalLfo2PanelPng : kNodalArpPanelPng;
    const auto size = lfo2 ? kNodalLfo2PanelPngSize : kNodalArpPanelPngSize;
    canvas.draw_image_from_static_data_rect(data, size, 0.0f, 0.0f, 661.0f, 268.0f,
                                     0.0f, 0.0f, bounds.width, bounds.height);
    if (!lfo2) {
      canvas.draw_image_from_static_data_rect(kNodalArpHoldPng, kNodalArpHoldPngSize,
                                       0.0f, 0.0f, 143.0f, 33.0f,
                                       bounds.width * (343.0f / 661.0f),
                                       bounds.height * (63.0f / 268.0f),
                                       bounds.width * (143.0f / 661.0f),
                                       bounds.height * (33.0f / 268.0f));
    }
  }

private:
  float value_ = 0.0f;
};

void register_nodal_sprite_knob() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.sprite_knob",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          const int sensitivity_mode = context.props.size() >= 5 &&
              context.props.compare(context.props.size() - 5, 5, "_sens") == 0 ? 1 : 0;
          const bool root_footer = nodal_is_footer_control(context.props);
          return std::make_unique<NodalSpriteKnob>(
              root_footer ? -1 : 0, sensitivity_mode, context.props);
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_detune_knob() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.detune_knob",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalSpriteKnob>(-1, -1, "perf_unison_detune");
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_performance_knob() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.performance_knob",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalSpriteKnob>(2, 0, "performance");
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_global_knob() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.global_knob",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalSpriteKnob>(-1, -1, "master_volume");
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_sprite_button() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.sprite_button",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          const auto delimiter = context.props.find(':');
          const std::string source_id = delimiter == std::string::npos
                                            ? context.props
                                            : context.props.substr(delimiter + 1);
          return std::make_unique<NodalSpriteButton>(
              nodal_is_footer_control(source_id) ? -1 : 0, std::string{}, source_id);
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_main_button() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.main_button",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          const auto& id = context.props;
          const bool global = id == "vm_map" || id == "load_program" ||
                              id == "load_performance" || id == "store";
          return std::make_unique<NodalSpriteButton>(global ? -1 : 0, id, std::string{},
                                                     g_nodal_build_actions,
                                                     g_nodal_build_vm_map_mode,
                                                     g_nodal_build_program_mode);
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_store_button() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.store_button",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          const auto context = g_nodal_build_store_context;
          if (!context || !context->service)
            return std::make_unique<NodalStoreButton>(
                [] { return NodalStoreButton::Menu{}; },
                [](NodalStoreMenuEntry) {}, [] { return std::string{}; });
          const auto menu = [context] {
            nodal_load_presets_once();
            std::vector<NodalStoreBank> banks;
            {
              std::scoped_lock lock(g_nodal_preset_mutex);
              std::map<std::filesystem::path, NodalStoreBank> grouped;
              for (const auto& preset : g_nodal_presets) {
                if (preset.source_kind != NodalPreset::SourceKind::LocalStorage ||
                    preset.local_bank_path.empty())
                  continue;
                auto& bank = grouped[preset.local_bank_path];
                bank.path = preset.local_bank_path;
                bank.name = preset.local_bank_path.stem().string();
                NodalStorePatch patch;
                patch.program = preset.sysex[n2x::IdxMsgSpec];
                patch.performance = preset.performance;
                patch.name = preset.name;
                patch.identity = preset.sysex;
                bank.patches.push_back(std::move(patch));
              }
              for (auto& [_, bank] : grouped)
                banks.push_back(std::move(bank));
            }
            const auto part = context->selection.part.load();
            const auto selected = context->selection.capture(part);
            auto entries = nodal_store_menu(banks, selected.value, part);
            const auto generation = context->generation.load();
            for (auto& entry : entries) {
              entry.session_generation = generation;
              entry.selection_generation = selected.generation;
            }
            return entries;
          };
          const auto submit = [context](NodalStoreMenuEntry command) {
            if (command.session_generation != context->generation.load()) {
              context->admission_error = "The plug-in state changed; open Store again.";
              return;
            }
            {
              std::scoped_lock lock(context->capture_mutex);
              if (context->capture_command) context->capture_command(command);
            }
            if (!command.capture_valid) {
              context->admission_error = "State changed; open Store again.";
              return;
            }
            const auto result = context->service->enqueue(std::move(command));
            if (!result.accepted) context->admission_error = result.error;
          };
          const auto poll = [context] {
            std::string error = std::exchange(context->admission_error, {});
            for (auto& completion : context->service->drain_completions(8)) {
              if (completion.command.session_generation != context->generation.load()) continue;
              if (completion.state == NodalStoreCompletionState::completed &&
                  completion.stored_entry) {
                NodalStorePatch patch;
                patch.program = completion.stored_entry->program;
                patch.performance = completion.stored_entry->performance;
                patch.identity = completion.stored_entry->sysex;
                patch.name = nodal_make_preset(patch.identity, completion.result.bank.path,
                    completion.result.bank.path.stem().string()).name;
                const bool select_stored = context->selection.set_if_generation(
                    completion.command.part, completion.command.selection_generation,
                    NodalStoreSelection{completion.result.bank.path, patch,
                                         NodalStoreSelectionKind::LocalStorage,
                                         completion.result.bank.path.stem().string(),
                                         {patch.performance ? "Performance" : "Program"},
                                         {patch.performance ? "Performance" : "Program"},
                                         true});
                {
                  std::scoped_lock lock(g_nodal_preset_mutex);
                  for (const auto& entry : completion.result.bank.entries) {
                    auto preset = nodal_make_preset(entry.sysex, completion.result.bank.path,
                        completion.result.bank.path.stem().string());
                    preset.source_kind = NodalPreset::SourceKind::LocalStorage;
                    preset.local_bank_path = completion.result.bank.path;
                    // Match nodal_scan_presets so a saved bank stays in the
                    // same Browser group before and after reopening.
                    preset.source_path = "User Bank";
                    const auto existing = std::find_if(g_nodal_presets.begin(), g_nodal_presets.end(),
                        [&](const auto& old) {
                          return nodal_preset_matches_local_entry(
                              old, preset.local_bank_path, entry.program, entry.performance);
                        });
                    std::size_t index = static_cast<std::size_t>(existing - g_nodal_presets.begin());
                    if (existing != g_nodal_presets.end()) *existing = preset;
                    else if (g_nodal_presets.size() < kNodalMaxImportedPresets)
                      g_nodal_presets.push_back(preset);
                    if (entry.program == patch.program && entry.performance == patch.performance) {
                      patch.name = preset.name;
                      if (select_stored && context->selection.part.load() == completion.command.part &&
                          index < g_nodal_presets.size()) {
                        context->patch_selection.store(
                            static_cast<int>(index + kNodalBrowserBuiltinEntries),
                            std::memory_order_release);
                        std::scoped_lock name_lock(context->patch_name_mutex);
                        context->active_patch_name = preset.name;
                      }
                    }
                  }
                }
                g_nodal_catalog_generation.fetch_add(1, std::memory_order_release);
                request_nodal_patch_name_repaint(context);
              } else if (completion.state != NodalStoreCompletionState::completed &&
                         error.empty()) {
                error = completion.error.empty() ? "Store failed" : completion.error;
              }
            }
            return error;
          };
          return std::make_unique<NodalStoreButton>(menu, submit, poll);
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_main_sync_slider() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.main_sync_slider",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          int option_count = 8;
          try { option_count = std::stoi(context.props); } catch (...) {}
          return std::make_unique<NodalHorizontalChoice>(option_count);
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_performance_button() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.performance_button",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          // Preserve the source manifest ID for the authored buttonhittest
          // width. The action remains parameter-routed by DesignFrameView.
          return std::make_unique<NodalSpriteButton>(2, std::string{}, context.props);
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_performance_choice() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.performance_choice",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          int option_count = 1;
          std::vector<std::string> labels;
          const auto separator = context.props.find(';');
          const auto offset_separator = separator == std::string::npos
                                            ? std::string::npos
                                            : context.props.find(';', separator + 1);
          const auto count_text = separator == std::string::npos
                                      ? context.props
                                      : context.props.substr(0, separator);
          try {
            option_count = std::stoi(count_text);
          } catch (...) {
          }
          if (separator != std::string::npos) {
            std::string label;
            const auto labels_end = offset_separator == std::string::npos
                                        ? context.props.size() : offset_separator;
            for (const char c : context.props.substr(separator + 1,
                                                     labels_end - separator - 1)) {
              if (c == '|') {
                labels.push_back(std::move(label));
                label.clear();
              } else {
                label.push_back(c);
              }
            }
            labels.push_back(std::move(label));
          }
          int label_offset = 0;
          std::string id;
          if (offset_separator != std::string::npos) {
            const auto id_separator = context.props.find(';', offset_separator + 1);
            const auto offset_text = id_separator == std::string::npos
                                         ? context.props.substr(offset_separator + 1)
                                         : context.props.substr(offset_separator + 1, id_separator - offset_separator - 1);
            try { label_offset = std::stoi(offset_text); } catch (...) {}
            if (id_separator != std::string::npos) id = context.props.substr(id_separator + 1);
          }
          return std::make_unique<NodalNumericChoice>(option_count, std::move(labels),
                                                       label_offset, std::move(id));
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_midi_port_choice() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.midi_port_choice",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalMidiPortChoice>(context.props != "out",
                                                       g_nodal_build_midi_manager);
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_sprite_choice() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.sprite_choice",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          int option_count = 1;
          try {
            option_count = std::stoi(context.props);
          } catch (...) {
            // A malformed importer property remains a safe one-state control.
          }
          const auto delimiter = context.props.find(':');
          return std::make_unique<NodalSpriteChoice>(
              option_count, delimiter == std::string::npos
                                ? std::string{}
                                : context.props.substr(delimiter + 1));
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_conditional_panel() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.lfo2_conditional_panel",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalConditionalLfo2Panel>();
        });
    return true;
  }();
  (void)registered;
}

void register_nodal_page_controls() {
  static const bool registered = [] {
    pulp::view::register_design_control_factory(
        "nodal.preset_button",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalPresetButton>(context.props,
                                                     g_nodal_build_patch_request,
                                                     g_nodal_build_program_mode,
                                                     g_nodal_build_store_context);
        });
    pulp::view::register_design_control_factory(
        "nodal.status_label",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalStatusLabel>(context.props);
        });
    pulp::view::register_design_control_factory(
        "nodal.patch_name_label",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalPatchNameLabel>(g_nodal_build_store_context);
        });
    pulp::view::register_design_control_factory(
        "nodal.osc2_octave_led",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalOsc2OctaveLed>();
        });
    pulp::view::register_design_control_factory(
        "nodal.background_surface",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalBackgroundSurface>();
        });
    pulp::view::register_design_control_factory(
        "nodal.page_surface",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalPageSurface>();
        });
    pulp::view::register_design_control_factory(
        "nodal.page_tabs",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalPageTabs>();
        });
    pulp::view::register_design_control_factory(
        "nodal.panic_button",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalPanicButton>(g_nodal_build_actions);
        });
    pulp::view::register_design_control_factory(
        "nodal.patch_browser",
        [](const pulp::view::DesignControlContext&) -> std::unique_ptr<pulp::view::View> {
          return std::make_unique<NodalPatchBrowser>(g_nodal_build_patch_request,
                                                     g_nodal_build_program_mode,
                                                     g_nodal_build_store_context);
        });
    pulp::view::register_design_control_factory(
        "nodal.part_selector",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          uint8_t part = 0;
          try {
            part = static_cast<uint8_t>(std::clamp(std::stoi(context.props), 0, 3));
          } catch (...) {
          }
          const auto store_context = g_nodal_build_store_context;
          return std::make_unique<NodalPartSelector>(part, [store_context](uint8_t selected) {
            if (store_context)
              store_context->selection.part.store(selected, std::memory_order_release);
          });
        });
    pulp::view::register_design_control_factory(
        "nodal.part_midi_led",
        [](const pulp::view::DesignControlContext& context) -> std::unique_ptr<pulp::view::View> {
          uint8_t part = 0;
          try {
            part = static_cast<uint8_t>(std::clamp(std::stoi(context.props), 0, 3));
          } catch (...) {
          }
          return std::make_unique<NodalPartMidiLed>(part);
        });
    return true;
  }();
  (void)registered;
}

std::vector<std::string> split_delimited(const char* csv, const char delimiter) {
  std::vector<std::string> out;
  if (!csv || !*csv) return out;
  std::string value;
  for (const char* p = csv;; ++p) {
    if (*p == delimiter || *p == '\0') {
      out.emplace_back(value);
      value.clear();
      if (*p == '\0') break;
    } else {
      value.push_back(*p);
    }
  }
  return out;
}

std::vector<std::string> split_options(const char* csv) {
  return split_delimited(csv, ',');
}

std::vector<std::string> split_labels(const char* labels) {
  return split_delimited(labels, '|');
}

// The source manifest stores MIDI CC numbers, while the N2X dump stores the
// same values at its SingleParam indices. Keep the translation local to the
// importer so a worker snapshot never has to synthesize MIDI just to read a
// recalled patch.
std::optional<n2x::SingleParam> nodal_single_param_for_cc(uint8_t cc) {
  switch (cc) {
    case n2x::CCGain: return n2x::Gain;
    case n2x::CCOctaveShift: return n2x::OctaveShift;
    case n2x::CCModWheelDest: return n2x::ModWheelDest;
    case n2x::CCUnison: return n2x::Unison;
    case n2x::CCVoiceMode: return n2x::VoiceMode;
    case n2x::CCAuto: return n2x::Auto;
    case n2x::CCPortamento: return n2x::Portamento;
    case n2x::CCLfo1Rate: return n2x::Lfo1Rate;
    case n2x::CCLfo1Waveform: return n2x::Lfo1Waveform;
    case n2x::CCLfo1Dest: return n2x::Lfo1Dest;
    case n2x::CCLfo1Level: return n2x::Lfo1Level;
    case n2x::CCLfo2Rate: return n2x::Lfo2Rate;
    case n2x::CCLfo2Dest: return n2x::Lfo2Dest;
    case n2x::CCArpRange: return n2x::ArpRange;
    case n2x::CCModEnvA: return n2x::ModEnvA;
    case n2x::CCModEnvD: return n2x::ModEnvD;
    case n2x::CCModEnvDest: return n2x::ModEnvDest;
    case n2x::CCModEnvLevel: return n2x::ModEnvLevel;
    case n2x::CCO1Waveform: return n2x::O1Waveform;
    case n2x::CCO2Waveform: return n2x::O2Waveform;
    case n2x::CCO2Pitch: return n2x::O2Pitch;
    case n2x::CCO2PitchFine: return n2x::O2PitchFine;
    case n2x::CCFmDepth: return n2x::FmDepth;
    case n2x::CCO2Keytrack: return n2x::O2Keytrack;
    case n2x::CCPW: return n2x::PW;
    case n2x::CCSync: return n2x::Sync;
    case n2x::CCMix: return n2x::Mix;
    case n2x::CCAmpEnvA: return n2x::AmpEnvA;
    case n2x::CCAmpEnvD: return n2x::AmpEnvD;
    case n2x::CCAmpEnvS: return n2x::AmpEnvS;
    case n2x::CCAmpEnvR: return n2x::AmpEnvR;
    case n2x::CCFilterEnvA: return n2x::FilterEnvA;
    case n2x::CCFilterEnvD: return n2x::FilterEnvD;
    case n2x::CCFilterEnvS: return n2x::FilterEnvS;
    case n2x::CCFilterEnvR: return n2x::FilterEnvR;
    case n2x::CCFilterType: return n2x::FilterType;
    case n2x::CCCutoff: return n2x::Cutoff;
    case n2x::CCResonance: return n2x::Resonance;
    case n2x::CCFilterEnvAmount: return n2x::FilterEnvAmount;
    case n2x::CCFilterVelocity: return n2x::FilterVelocity;
    case n2x::CCFilterKeytrack: return n2x::FilterKeytrack;
    case n2x::CCDistortion: return n2x::Distortion;
    default: return std::nullopt;
  }
}

float nodal_snapshot_single_value(const n2x::State::SingleDump& single,
                                  const NodalUiSpec& spec) {
  uint8_t raw = 0;
  if (spec.single_param >= 0) {
    raw = n2x::State::getSingleParam(
        single, static_cast<n2x::SingleParam>(spec.single_param), 0);
    return static_cast<float>(static_cast<int8_t>(raw));
  }
  const auto param = nodal_single_param_for_cc(spec.cc);
  if (!param) return spec.default_value;
  raw = n2x::State::getSingleParam(single, *param, 0);
  // Sync and Distortion share one source byte with Ring Mod. Their host
  // controls expose the authored one-bit projections, rather than the packed
  // byte that the emulator stores.
  if (spec.cc == n2x::CCSync) return static_cast<float>(raw & 0x01);
  if (spec.cc == n2x::CCDistortion) return static_cast<float>((raw >> 4) & 0x01);
  return static_cast<float>(raw);
}

// Read one host-visible parameter from the emulator's multi dump. Source
// indices are the n2x single/multi parameter numbers; Sync, Ring Mod and
// Distortion share the packed Sync byte, and negative ranges are signed bytes.
float nodal_host_source_value(const n2x::State::MultiDump& multi,
                              const std::array<n2x::State::SingleDump, 4>& singles,
                              const NodalHostParamSpec& spec) {
  int value = 0;
  if (spec.part < 4) {
    const auto& single = singles[spec.part];
    const bool packed = spec.source == "Sync" || spec.source == "RingMod" ||
                        spec.source == "Distortion";
    const auto raw = n2x::State::getSingleParam(
        single, packed ? n2x::SingleParam::Sync : static_cast<n2x::SingleParam>(spec.source_index), 0);
    if (spec.source == "Sync") value = raw & 0x01;
    else if (spec.source == "RingMod") value = (raw >> 1) & 0x01;
    else if (spec.source == "Distortion") value = (raw >> 4) & 0x01;
    else value = spec.minimum < 0 ? static_cast<int8_t>(raw) : raw;
  } else {
    // PerfSplitPoint is the second parameter registered at source index 352;
    // the multi dump stores it in the following slot.
    const auto param = spec.source == "PerfSplitPoint"
                           ? n2x::MultiParam::KeyboardSplitPointPoint
                           : static_cast<n2x::MultiParam>(spec.source_index);
    const auto raw = n2x::State::getMultiParam(multi, param, 0);
    value = spec.minimum < 0 ? static_cast<int8_t>(raw) : raw;
  }
  return static_cast<float>(std::clamp(value, static_cast<int>(spec.minimum),
                                       static_cast<int>(spec.maximum)));
}

// Write a host-surface value to the editor parameter it routes to, when the
// editor owns one for the selected part (or a performance value). Parts the
// editor does not show, and multi values without an editor control, are left
// to the processor's callback, which lowers them to the emulator.
inline void forward_host_write_to_editor(pulp::state::StateStore& store, std::size_t k, float value,
                                         uint8_t selected_part) {
  const auto& spec = kNodalHostSurface[k];
  const auto& route = nodal_host_routing().routes[k];
  const auto base = 100 + kNodalUiManifest.size();
  const auto tail = base + kNodalPerformanceManifest.size();
  const auto raw = static_cast<int>(value < 0 ? value - 0.5f : value + 0.5f);
  const auto write = [&store](std::size_t id, float v) {
    const auto pid = static_cast<pulp::state::ParamID>(id);
    if (store.get_value(pid) != v) store.set_value_rt(pid, v);
  };
  switch (route.kind) {
    case NodalHostRoute::Kind::Ui:
      if (spec.part == selected_part) write(100 + route.index, value);
      break;
    case NodalHostRoute::Kind::Ring:
      if (spec.part == selected_part) write(tail + 2, raw ? 1.0f : 0.0f);
      break;
    case NodalHostRoute::Kind::Performance:
      write(base + route.index, value);
      break;
    case NodalHostRoute::Kind::SelectedPart:
      write(tail, value);
      break;
    case NodalHostRoute::Kind::SlotActive:
      write(tail + 3 + route.index, raw ? 1.0f : 0.0f);
      break;
    case NodalHostRoute::Kind::OutMode:
      write(base + static_cast<std::size_t>(kNodalOutModeAbIndex), static_cast<float>(std::min(raw & 0x0f, 3)));
      write(base + static_cast<std::size_t>(kNodalOutModeCdIndex), static_cast<float>(std::min((raw >> 4) & 0x0f, 4)));
      break;
    case NodalHostRoute::Kind::Multi:
    case NodalHostRoute::Kind::None:
      break;
  }
}

float nodal_snapshot_performance_value(const n2x::State::MultiDump& multi,
                                       const NodalPerformanceSpec& spec) {
  const std::string_view route = spec.route;
  if (route == "master_tune") {
    return static_cast<float>(static_cast<int8_t>(
        n2x::State::getMultiParam(multi, n2x::MultiParam::MasterTune, 0)));
  }
  if (route == "bend_range")
    return static_cast<float>(n2x::State::getMultiParam(multi, n2x::MultiParam::BendRange, 0));
  if (route == "unison_detune")
    return static_cast<float>(n2x::State::getMultiParam(multi, n2x::MultiParam::UnisonDetune, 0));
  if (route == "keyboard_split")
    return static_cast<float>(n2x::State::getMultiParam(multi, n2x::MultiParam::KeyboardSplitActive, 0));
  if (route == "keyboard_split_point")
    return static_cast<float>(n2x::State::getMultiParam(multi, n2x::MultiParam::KeyboardSplitPointPoint, 0));

  const auto suffix = route.empty() ? '\0' : route.back();
  const auto slot = suffix >= 'a' && suffix <= 'd'
                        ? static_cast<uint8_t>(suffix - 'a') : uint8_t{0};
  const auto four = [&](n2x::MultiParam base) {
    return static_cast<float>(n2x::State::getMultiParam(multi,
        static_cast<n2x::MultiParam>(static_cast<int>(base) + slot), 0));
  };
  if (route.rfind("midi_channel_", 0) == 0) return four(n2x::MultiParam::SlotAMidiChannel);
  if (route.rfind("filter_trigger_midi_channel_", 0) == 0)
    return four(n2x::MultiParam::SlotAFilterEnvTrigMidiChannel);
  if (route.rfind("filter_trigger_note_", 0) == 0)
    return four(n2x::MultiParam::SlotAFilterEnvTrigMidiNoteNumber);
  if (route.rfind("filter_trigger_", 0) == 0)
    return four(n2x::MultiParam::SlotAFilterEnvTrigger);
  if (route.rfind("amp_trigger_midi_channel_", 0) == 0)
    return four(n2x::MultiParam::SlotAAmpEnvTrigMidiChannel);
  if (route.rfind("amp_trigger_note_", 0) == 0)
    return four(n2x::MultiParam::SlotAAmpEnvTrigMidiNoteNumber);
  if (route.rfind("amp_trigger_", 0) == 0)
    return four(n2x::MultiParam::SlotAAmpEnvTrigger);
  if (route.rfind("lfo1_sync_", 0) == 0)
    return four(n2x::MultiParam::SlotALfo1Sync);
  if (route.rfind("lfo2_sync_", 0) == 0)
    return four(n2x::MultiParam::SlotALfo2Sync);
  if (route.rfind("morph_trigger_midi_channel_", 0) == 0)
    return four(n2x::MultiParam::SlotAMorphTrigMidiChannel);
  if (route.rfind("morph_trigger_note_", 0) == 0)
    return four(n2x::MultiParam::SlotAMorphTrigMidiNoteNumber);
  if (route.rfind("morph_trigger_", 0) == 0)
    return four(n2x::MultiParam::SlotAMorphTrigger);
  if (route.rfind("channel_pressure_amount_", 0) == 0)
    return four(n2x::MultiParam::SlotAChannelPressureAmount);
  if (route.rfind("channel_pressure_dest_", 0) == 0)
    return four(n2x::MultiParam::SlotAChannelPressureDest);
  if (route.rfind("expression_pedal_amount_", 0) == 0)
    return four(n2x::MultiParam::SlotAExpressionPedalAmount);
  if (route.rfind("expression_pedal_dest_", 0) == 0)
    return four(n2x::MultiParam::SlotAExpressionPedalDest);
  if (route == "output_mode_ab")
    return static_cast<float>(n2x::State::getMultiParam(
        multi, n2x::MultiParam::OutModeABCD, 0) & 0x0f);
  if (route == "output_mode_cd")
    return static_cast<float>((n2x::State::getMultiParam(
        multi, n2x::MultiParam::OutModeABCD, 0) >> 4) & 0x0f);
  return spec.default_value;
}
}  // namespace


// The emulator is an existing application core, not an audio-thread-safe DSP
// implementation. This bridge keeps it entirely off the host callback. Slots
// are allocated before the callback starts; the callback only copies bounded
// MIDI/audio data and performs acquire/release state transitions.
class NodalWorkerBridge final {
public:
  // Slots hold one callback's input until the worker has rendered it; the
  // audio itself goes to a frame ring addressed by stream position, so a slot
  // is free again as soon as the worker finishes it, whatever the latency.
  // The count only bounds how far the worker may fall behind: 32 callbacks of
  // 32 frames is 1024 frames of worker backlog before a block is dropped.
  static constexpr std::size_t kSlots = 32;
  static constexpr std::size_t kMaxMidi = 128;
  // Device MIDI output waiting for its frame to play (arp-hold feedback,
  // sysex, notes to the host or the physical output).
  static constexpr std::size_t kOutputEvents = 1024;
  static constexpr uint32_t kMaxLatencyBlocks = 8;
  NodalWorkerBridge(std::unique_ptr<n2x::Device> device, std::size_t max_frames,
                    double host_sample_rate, NodalPhysicalMidi& physical_midi,
                    std::shared_ptr<NodalStoreInstanceContext> store_context, uint64_t generation = 0,
                    NodalWorkgroupPublication* workgroup = nullptr,
                    NodalResamplerMode initial_mode = kNodalDefaultResamplerMode,
                    uint32_t block_latency_samples = 0)
      : device_(std::move(device)), host_sample_rate_(host_sample_rate),
        physical_midi_(physical_midi),
        store_context_(std::move(store_context)), store_service_(store_context_->service),
        host_frames_capacity_(std::max<std::size_t>(max_frames, 1)),
        resampler_(device_ ? device_->getChannelCountIn() : 0,
                   device_ ? device_->getChannelCountOut() : 4) {
    workgroup_ = workgroup;
    // The original's synthLib::Plugin owns one ResamplerInOut between the
    // host rate and the device rate and runs the device through it. Do the
    // same on the worker: slots carry host-rate audio and MIDI offsets, and
    // the resampler drives device_->process at the device's own rate.
    if (device_) {
      std::vector<float> rates;
      device_->getDynamicSamplerates(rates);
      resampler_.prepareDeviceSamplerates(rates);
      resampler_.setSamplerates(static_cast<float>(host_sample_rate_), device_->getSamplerate());
      device_latency_samples_ = static_cast<uint32_t>(
          static_cast<double>(device_->getInternalLatencyMidiToOutput()) * host_sample_rate_ /
          device_->getSamplerate());
    }
    // Apply the instance's mode before the worker starts, so the first
    // reported latency is already the right one.
    requested_resampler_mode_.store(static_cast<uint8_t>(initial_mode), std::memory_order_relaxed);
    apply_requested_resampler_mode();
    block_latency_samples_.store(block_latency_samples, std::memory_order_relaxed);
    silence_.assign(host_frames_capacity_, 0.0f);
    generation_.store(generation);
    applied_state_.reset(generation);
    // The callback reads at most one block plus the largest latency behind
    // the frames already submitted, and the worker writes no further ahead
    // than what was submitted, so this span is never overwritten while it can
    // still be played.
    ring_capacity_ = 1;
    while (ring_capacity_ < (kMaxLatencyBlocks + 3) * host_frames_capacity_) ring_capacity_ <<= 1;
    for (auto& channel : ring_) channel.assign(ring_capacity_, 0.0f);
    ring_generation_.assign(ring_capacity_, 0);
    for (auto& channel : scratch_) channel.assign(host_frames_capacity_, 0.0f);
    output_events_.resize(kOutputEvents);
    for (auto& slot : slots_) {
      slot.midi.reserve(kMaxMidi);
      slot.midi_out.reserve(kMaxMidi);
      // One block can carry every performance control, the selected-part
      // route, all four appended slot-active flags, and a write to every
      // host-surface parameter. Reserve the complete bounded event set so
      // host gestures and automation never allocate on the callback.
      slot.performance.reserve(kNodalPerformanceManifest.size() + 5 + kNodalHostSurface.size());
      slot.part_controls.reserve(kNodalHostSurface.size());
      slot.patches.reserve(4);
      slot.revisions.reserve(256);
    }
    // Test control only: a positive value makes the idle worker poll at that
    // interval instead of sleeping, so the idle-wakeup test can prove it
    // detects a polling worker.
    if (const char* poll = NODAL_TEST_ENV("PULP_NODAL_WORKER_IDLE_POLL_US"); poll && *poll)
      idle_poll_us_ = std::max(0L, std::strtol(poll, nullptr, 10));
#if NODAL_TEST_HOOKS
    if (const char* stall = NODAL_TEST_ENV("PULP_NODAL_TEST_WORKER_STALL"); stall && *stall) {
      char* end = nullptr;
      test_stall_sequence_ = std::strtoull(stall, &end, 10);
      if (end && *end == ':') test_stall_ms_ = std::max(0L, std::strtol(end + 1, nullptr, 10));
    }
#endif
    if (store_service_)
      store_listener_ = store_service_->add_request_listener([this] {
        store_request_hint_.store(true, std::memory_order_release);
        work_signal_.notify();
      });
    worker_ = std::thread([this] { run(); });
  }

  ~NodalWorkerBridge() {
    if (store_service_ && store_listener_)
      store_service_->remove_request_listener(store_listener_);
    stop_.store(true, std::memory_order_release);
    work_signal_.notify();
    if (worker_.joinable())
      worker_.join();
#if NODAL_TEST_HOOKS
    std::printf("NODAL_TEST_BRIDGE dropped_blocks=%llu missed_frames=%llu dropped_output_events=%llu "
                "dropped_carry_events=%llu\n",
                static_cast<unsigned long long>(dropped_blocks()),
                static_cast<unsigned long long>(missed_frames()),
                static_cast<unsigned long long>(dropped_output_events_.load()),
                static_cast<unsigned long long>(dropped_carry_events()));
    std::fflush(stdout);
#endif
  }

  NodalWorkerBridge(const NodalWorkerBridge&) = delete;
  NodalWorkerBridge& operator=(const NodalWorkerBridge&) = delete;

  // Worker -> audio SPSC feedback. Drain before the next submission; each
  // audio slot publishes at most one record before becoming Done. Together
  // with end-of-callback audio reclamation this bounds occupancy by kSlots.
  bool consume_parameter_snapshot(NodalParameterSnapshot& snapshot) noexcept {
    return parameter_snapshots_.try_pop(snapshot);
  }

  uint64_t current_generation() const noexcept {
    return generation_.load(std::memory_order_acquire);
  }

  // Any thread. The worker switches the resampler before its next block,
  // under the device lock, like synthLib::Plugin::setResamplerMode.
  void request_resampler_mode(NodalResamplerMode mode) noexcept {
    requested_resampler_mode_.store(static_cast<uint8_t>(mode), std::memory_order_release);
  }

  // Host workgroup barrier (AudioWorkgroupClient): wake the worker so it
  // adopts the current publication, then spin (CPU relax only) until it has.
  bool adopt_workgroup_now() noexcept {
    if (!workgroup_) return true;
    if (workgroup_->adopted()) return workgroup_->joined_current();
    work_signal_.notify();
    return workgroup_->await_adoption(
        [this] { return !stop_.load(std::memory_order_acquire); });
  }

  // The worker runs the host's and the MIDI inputs' events of every block
  // through `router` (it must outlive this bridge). Set before the first block.
  void set_midi_router(NodalDeviceMidiRouter* router) noexcept {
    midi_router_.store(router, std::memory_order_release);
  }

  // A momentary front-panel SysEx must wait until earlier device traffic has
  // completed on the worker. Checking only the current callback is not enough
  // because several published slots may still be queued.
  bool momentary_action_ready() const noexcept {
    const auto boundary = next_submit_sequence_;
    for (const auto& slot : slots_) {
      const auto state = slot.state.load(std::memory_order_acquire);
      if (state != State::Free && slot.sequence < boundary &&
          slot.has_device_traffic)
        return false;
    }
    return true;
  }

  bool submit(std::size_t frames, pulp::midi::MidiBuffer& input,
              std::span<const synthLib::SMidiEvent> controls = {},
              std::span<const NodalPerformanceEvent> performance = {},
              std::span<const NodalPartControlEvent> part_controls = {},
              std::span<const NodalPatchEvent> patches = {},
              std::span<const NodalStoreEventRevision> revisions = {},
              std::size_t* admitted_controls_out = nullptr,
              NodalFeedbackCapture feedback_capture = nullptr,
              void* feedback_context = nullptr,
              uint8_t feedback_part = 0) noexcept {
    if (admitted_controls_out) *admitted_controls_out = 0;
    if (frames == 0 || frames > host_frames_capacity_)
      return false;
    // An offline render, or a host pulling faster than real time, may wait
    // (bounded) for the worker to free a slot instead of dropping the block:
    // such a host would otherwise outrun the worker by the whole latency.
    if (wait_for_slot_.load(std::memory_order_relaxed) && !has_free_slot()) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
      offline_signal_.wait_until([this] {
        return has_free_slot() || stop_.load(std::memory_order_acquire);
      }, deadline);
    }
    for (auto& slot : slots_) {
      auto expected = State::Free;
      // Reserve the slot while it is still invisible to the worker. Publish
      // Ready only after every non-atomic field has been populated.
      if (!slot.state.compare_exchange_strong(expected, State::Processing,
                                               std::memory_order_acq_rel,
                                               std::memory_order_relaxed))
        continue;
      slot.host_frames = frames;
      slot.start_sample = submitted_samples_;
      submitted_samples_ += frames;
      slot.generation = generation_.load(std::memory_order_acquire);
      slot.sequence = next_submit_sequence_++;
      slot.has_device_traffic = false;
      slot.midi.clear();
      // Short MIDI of blocks dropped for want of a slot, at offset 0 and in
      // order, ahead of this block's own events.
      for (const auto& carried : carry_.events()) {
        if (slot.midi.size() >= kMaxMidi) break;
        slot.midi.emplace_back(static_cast<synthLib::MidiEventSource>(carried.origin), carried.status,
                               carried.data1, carried.data2, 0u);
      }
      carry_.clear();
      std::size_t input_index = 0;
      for (const auto& event : input) {
        // The first events are the host's; the rest were drained from the
        // physical input. Each keeps its origin for the routing matrix.
        const auto source = input_index++ < host_event_count_ ? synthLib::MidiEventSource::Host
                                                              : synthLib::MidiEventSource::Physical;
        const auto* bytes = event.data();
        if (bytes == nullptr || event.size() < 2 || event.size() > 3 ||
            slot.midi.size() >= kMaxMidi)
          continue;
        if (!routes(source, synthLib::MidiEventSource::Device, NodalRoutingMatrix::type_of(bytes[0], false)))
          continue;
        slot.midi.emplace_back(source, bytes[0],
                               event.size() > 1 ? bytes[1] : 0,
                               event.size() > 2 ? bytes[2] : 0,
                               static_cast<uint32_t>(event.sample_offset));
      }
      slot.host_midi_count = slot.midi.size();
      slot.has_device_traffic = !slot.midi.empty();
      std::size_t admitted_controls = 0;
      for (const auto& event : controls) {
        if (slot.midi.size() >= kMaxMidi)
          break;
        // Editor MIDI the matrix keeps from the device is still admitted (it
        // was handled), it just never reaches the emulator.
        if (routes(synthLib::MidiEventSource::Editor, synthLib::MidiEventSource::Device,
                   synthLib::MidiRoutingMatrix::getEventType(event)))
          slot.midi.push_back(event);
        ++admitted_controls;
      }
      slot.has_device_traffic = slot.has_device_traffic || !controls.empty() ||
                                !performance.empty() || !part_controls.empty() ||
                                !patches.empty();
      slot.host_sysex_count = 0;
      const bool host_sysex_to_device = routes(synthLib::MidiEventSource::Host,
                                               synthLib::MidiEventSource::Device,
                                               NodalRoutingMatrix::EventType::SysEx);
      for (const auto& event : input.sysex()) {
        if (!host_sysex_to_device) break;
        if (event.data.empty() || event.data.size() > 1024 ||
            slot.host_sysex_count >= slot.host_sysex.size() ||
            slot.midi.size() + slot.host_sysex_count >= kMaxMidi)
          continue; // Same bounded capacity as the AU SysEx callback mailbox.
        const auto offset = static_cast<uint32_t>(event.sample_offset);
        if (slot.host_sysex[slot.host_sysex_count].copy_host(
                {event.data.data(), event.data.size()}, offset))
          ++slot.host_sysex_count;
      }
      // This selected physical-input route preserves origin through the
      // worker boundary; never relabel hardware SysEx as host automation.
      // Drain only after a slot is reserved, so failed submission retains it.
      const bool physical_sysex_to_device = routes(synthLib::MidiEventSource::Physical,
                                                   synthLib::MidiEventSource::Device,
                                                   NodalRoutingMatrix::EventType::SysEx);
      physical_midi_.drain_sysex([&slot, physical_sysex_to_device](NodalPhysicalSysex::PacketView packet) noexcept {
        if (!physical_sysex_to_device) return true;  // drained, not delivered
        if (slot.host_sysex_count >= slot.host_sysex.size() ||
            slot.midi.size() + slot.host_sysex_count >= kMaxMidi) return false;
        if (!slot.host_sysex[slot.host_sysex_count].copy_physical(packet)) return false;
        ++slot.host_sysex_count;
        return true;
      });
      slot.has_device_traffic = slot.has_device_traffic || slot.host_sysex_count != 0;
      // The editor's part controls are controller messages and its patch and
      // performance edits are SysEx dumps in the original, so the same
      // matrix cells decide whether they reach the device.
      const bool editor_cc = routes(synthLib::MidiEventSource::Editor, synthLib::MidiEventSource::Device,
                                    NodalRoutingMatrix::EventType::Controller);
      const bool editor_sysex = routes(synthLib::MidiEventSource::Editor, synthLib::MidiEventSource::Device,
                                       NodalRoutingMatrix::EventType::SysEx);
      if (editor_sysex) slot.performance.assign(performance.begin(), performance.end());
      else slot.performance.clear();
      if (editor_cc) slot.part_controls.assign(part_controls.begin(), part_controls.end());
      else slot.part_controls.clear();
      if (editor_sysex) slot.patches.assign(patches.begin(), patches.end());
      else slot.patches.clear();
      slot.revisions.clear();
      for (const auto& revision : revisions)
        if (revision.admitted(admitted_controls)) slot.revisions.push_back(revision);
      // Reserve/fill/capture is the publication seam: the slot is owned by
      // this callback but remains invisible to the worker until every field,
      // including opaque StateStore baselines, is complete. A rejected slot
      // never invokes the capture callback and therefore cannot advance a
      // feedback watermark.
      slot.feedback.valid = false;
      uint8_t feedback_domains = 0;
      for (const auto& event : patches)
        if (event.row != kNodalPatchActionStoreProgram &&
            event.row != kNodalPatchActionStorePerformance)
          feedback_domains |= 1 | 2 | 4 | 8 | 64;
      // A part switch rehydrates every part-local editor value, including
      // Ring Mod, which lives outside the UI manifest.
      for (const auto& event : performance)
        if (event.route == 71) feedback_domains |= 1 | 8 | 32;
      // Ordinary part controls mutate the selected single-part state through
      // CCs. Admit a baseline for them just like performance edits so a
      // worker snapshot captured before the host edit cannot overwrite the
      // freshly submitted automation value.
      if (!part_controls.empty()) feedback_domains |= 1;
      // A program change of a bank with a data source becomes a single dump on
      // the worker (patch-manager routing): admit a baseline as for one.
      for (std::size_t i = 0; i < slot.host_midi_count; ++i)
        if ((slot.midi[i].a & 0xf0) == 0xc0) feedback_domains |= 1 | 8;
      for (std::size_t i = 0; i < slot.host_sysex_count; ++i) {
        const auto bytes = std::span<const uint8_t>(slot.host_sysex[i].bytes.data(),
                                                    slot.host_sysex[i].size);
        const auto kind = nodal_feedback_dump(bytes);
        if (kind == NodalFeedbackDump::Single)
          feedback_domains |= 1 | 8;
        else if (kind == NodalFeedbackDump::Multi)
          feedback_domains |= 1 | 2 | 4 | 8 | 64;
      }
      if (feedback_capture && feedback_domains != 0)
        feedback_capture(feedback_context, slot.feedback, feedback_part,
                         feedback_domains, slot.sequence, slot.generation);
      if (admitted_controls_out) *admitted_controls_out = admitted_controls;
      slot.state.store(State::Ready, std::memory_order_release);
      // Wake the worker if it is parked. No lock; a system call only when
      // the worker is actually asleep.
      work_signal_.notify();
      return true;
    }
    // Bounded backpressure: the block is dropped, but its frames still take
    // their place in the stream so everything after keeps its latency. They
    // play as silence (counted as missed frames).
    submitted_samples_ += frames;
    dropped_blocks_.fetch_add(1, std::memory_order_relaxed);
    // Its MIDI is not lost: short events wait for the next submitted block,
    // so a note-off in a dropped block cannot leave a note hanging.
    std::size_t input_index = 0;
    for (const auto& event : input) {
      const auto source = input_index++ < host_event_count_ ? synthLib::MidiEventSource::Host
                                                            : synthLib::MidiEventSource::Physical;
      const auto* bytes = event.data();
      if (bytes == nullptr || event.size() < 2 || event.size() > 3) continue;
      if (!routes(source, synthLib::MidiEventSource::Device, NodalRoutingMatrix::type_of(bytes[0], false)))
        continue;
      carry_.push({bytes[0], event.size() > 1 ? bytes[1] : uint8_t{0},
                   event.size() > 2 ? bytes[2] : uint8_t{0}, static_cast<uint8_t>(source)});
    }
    dropped_carry_events_.store(carry_.dropped(), std::memory_order_relaxed);
    control_audit_.rejected();
    return false;
  }

  // Diagnostics: callbacks dropped for want of a slot, and frames played as
  // silence because the worker had not rendered them in time (or dropped).
  uint64_t dropped_blocks() const noexcept { return dropped_blocks_.load(std::memory_order_relaxed); }
  uint64_t missed_frames() const noexcept { return missed_frames_.load(std::memory_order_relaxed); }
  uint64_t dropped_carry_events() const noexcept { return dropped_carry_events_.load(std::memory_order_relaxed); }

  // Audio thread, before submit(): whether this callback may wait for a free
  // slot (offline render or faster-than-real-time pull).
  void set_wait_for_slot(bool wait) noexcept { wait_for_slot_.store(wait, std::memory_order_relaxed); }

  NodalControlAuditSnapshot control_audit_snapshot() const noexcept {
    return control_audit_.snapshot();
  }

  // Waits for the block with `sequence` to complete. Used when the callback
  // must not emit silence for an unfinished block: an offline render, a host
  // pulling faster than real time, or zero latency blocks (where the block
  // the callback just submitted is the one it outputs, as the original's
  // inline emulator does). Bounded so a failed worker cannot hang the host.
  bool wait_for_frames(uint64_t position) const noexcept {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    bool done = false;
    // The worker posts after every completed block while this thread is
    // parked, so the wait ends as soon as the frames exist, without polling.
    offline_signal_.wait_until([&] {
      if (produced_.load(std::memory_order_acquire) >= position) return done = true;
      return stop_.load(std::memory_order_acquire);
    }, deadline);
    return done;
  }

  // Latency blocks (the original's Settings "Latency"): the callback outputs
  // the audio of the samples submitted `delay` samples earlier, delay =
  // blocks * the prepared maximum block size. The delay is exact and fixed:
  // a block that is not finished in time is replaced by silence and its late
  // samples are discarded rather than shifting everything after it.
  void set_block_latency_samples(uint32_t delay) noexcept {
    block_latency_samples_.store(delay, std::memory_order_release);
  }
  uint32_t block_latency_samples() const noexcept {
    return block_latency_samples_.load(std::memory_order_acquire);
  }
  // Host samples the resampler adds between a MIDI event and its output,
  // published by the worker after each mode change; ~0u until known.
  uint32_t resampler_output_latency() const noexcept {
    return resampler_output_latency_.load(std::memory_order_acquire);
  }
  uint32_t device_latency_samples() const noexcept { return device_latency_samples_; }

  // Reboot: swap in a freshly built device carrying the current device state,
  // under the device lock (the worker finishes its block first). The
  // resampler keeps the host rate and mode; its stream restarts on the new
  // device as the original's synthLib::Plugin::setDevice does.
  bool replace_device(std::unique_ptr<n2x::Device> device) {
    if (!device) return false;
    std::scoped_lock lock(state_mutex_);
    std::vector<uint8_t> state;
    if (device_ && device_->getState(state, synthLib::StateTypeGlobal) && !state.empty())
      device->setState(state, synthLib::StateTypeGlobal);
    std::vector<float> rates;
    device->getDynamicSamplerates(rates);
    resampler_.prepareDeviceSamplerates(rates);
    resampler_.setSamplerates(static_cast<float>(host_sample_rate_), device->getSamplerate());
    device_ = std::move(device);
    return true;
  }

  void consume(pulp::audio::BufferView<float>& output,
               pulp::audio::BufferView<float>* output_cd = nullptr,
               bool wait_for_unfinished = false,
               pulp::midi::MidiBuffer* host_out = nullptr) noexcept {
    for (std::size_t c = 0; c < output.num_channels(); ++c)
      std::fill(output.channel(c).begin(), output.channel(c).end(), 0.0f);
    if (output_cd)
      for (std::size_t c = 0; c < output_cd->num_channels(); ++c)
        std::fill(output_cd->channel(c).begin(), output_cd->channel(c).end(), 0.0f);

    const auto frames = output.num_samples();
    // Source window: the submitted samples this callback's output reflects.
    // Latency is defined on stream positions, so it is exact for any host
    // block-size sequence, and a frame the worker has not rendered in time
    // plays as silence and is never played late.
    const int64_t window_start = static_cast<int64_t>(delivered_samples_) -
                                 static_cast<int64_t>(block_latency_samples());
    const int64_t window_end = window_start + static_cast<int64_t>(frames);
    delivered_samples_ += frames;
    if (wait_for_unfinished && window_end > 0)
      (void)wait_for_frames(static_cast<uint64_t>(window_end));
    const uint64_t produced = produced_.load(std::memory_order_acquire);
    const uint64_t generation = generation_.load(std::memory_order_acquire);
    uint64_t missed = 0;
    for (int64_t p = std::max<int64_t>(window_start, 0); p < window_end; ++p) {
      const auto position = static_cast<uint64_t>(p);
      if (position >= produced) {
        ++missed;
        continue;
      }
      const auto index = static_cast<std::size_t>(position & (ring_capacity_ - 1));
      // Output rendered for an older generation (before a state load or
      // reset) stays silent, as it did when slots carried their audio.
      if (ring_generation_[index] != generation) continue;
      const auto target = static_cast<std::size_t>(p - window_start);
      output.channel(0)[target] = ring_[0][index];
      if (output.num_channels() > 1) output.channel(1)[target] = ring_[1][index];
      if (output_cd && output_cd->num_channels() > 0 && target < output_cd->num_samples()) {
        output_cd->channel(0)[target] = ring_[2][index];
        if (output_cd->num_channels() > 1) output_cd->channel(1)[target] = ring_[3][index];
      }
    }
    if (missed) missed_frames_.fetch_add(missed, std::memory_order_relaxed);
    // Device MIDI output goes out with the callback that plays the last frame
    // of the block that produced it.
    auto read = output_read_.load(std::memory_order_relaxed);
    const auto write = output_write_.load(std::memory_order_acquire);
    while (read != write) {
      const auto& pending = output_events_[read % kOutputEvents];
      if (static_cast<int64_t>(pending.position) >= window_end) break;
      if (pending.generation == generation) emit_midi_out(pending.event, host_out);
      ++read;
    }
    output_read_.store(read, std::memory_order_release);
  }

  // Device MIDI to the editor (arp-hold feedback), the physical output and
  // the host's MIDI output, each where the matrix sends it. Host delivery
  // depends on the format adapter: one that does not forward a processor's
  // MIDI output simply drops it.
  void emit_midi_out(const synthLib::SMidiEvent& event, pulp::midi::MidiBuffer* host_out) noexcept {
    do {
      if (host_out && routes(synthLib::MidiEventSource::Device, synthLib::MidiEventSource::Host,
                             synthLib::MidiRoutingMatrix::getEventType(event))) {
        if (!event.sysex.empty())
          (void)host_out->add_sysex_copy(event.sysex.data(), event.sysex.size(), 0);
        else if (event.a != 0)
          (void)host_out->add(pulp::midi::MidiEvent{choc::midi::ShortMessage(event.a, event.b, event.c), 0, 0.0});
      }
      if (!event.sysex.empty()) {
        if (!routes(synthLib::MidiEventSource::Device, synthLib::MidiEventSource::Editor,
                    NodalRoutingMatrix::EventType::SysEx))
          continue;
        if (const auto mask = nodal_arp_hold_feedback(event.sysex)) {
          g_nodal_arp_hold_mask.store(*mask, std::memory_order_release);
          g_nodal_arp_hold_feedback_generation.fetch_add(1, std::memory_order_release);
        }
        continue;
      }
      if (event.a == 0) continue;
      if (!routes(synthLib::MidiEventSource::Device, synthLib::MidiEventSource::Physical,
                  NodalRoutingMatrix::type_of(event.a, false)))
        continue;
      physical_midi_.send_output(
          pulp::midi::MidiEvent{choc::midi::ShortMessage(event.a, event.b, event.c), 0, 0.0});
    } while (false);
  }

  // The routing matrix the processor owns; null routes everything (tests).
  void set_routing(const NodalRoutingMatrix* routing) noexcept { routing_ = routing; }
  // Audio thread, before submit(): how many of the input's events came from
  // the host (the rest were drained from the physical input).
  void set_host_event_count(std::size_t count) noexcept { host_event_count_ = count; }
  bool routes(synthLib::MidiEventSource source, synthLib::MidiEventSource destination,
              NodalRoutingMatrix::EventType type) const noexcept {
    return routing_ == nullptr || routing_->enabled(source, destination, type);
  }

  std::vector<uint8_t> get_state() const {
    std::scoped_lock lock(state_mutex_);
    if (!device_)
      return {};
    std::vector<uint8_t> state;
    const_cast<n2x::Device&>(*device_).getState(state, synthLib::StateTypeGlobal);
    return state;
  }

  struct LifecycleSnapshot {
    std::vector<uint8_t> dsp;
    NodalAppliedState applied;
    uint64_t generation = 0;
  };
  // Host/main only, after callbacks stop. Completed output need not be
  // consumed, but every accepted control before this boundary must finish.
  std::optional<LifecycleSnapshot> capture_lifecycle() const {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    const auto boundary = next_submit_sequence_;
    const bool drained = lifecycle_signal_.wait_until([&] {
      for (const auto& slot : slots_) {
        const auto status = slot.state.load(std::memory_order_acquire);
        if ((status == State::Ready || status == State::Processing) &&
            slot.sequence < boundary) return false;
      }
      return true;
    }, deadline);
    if (!drained) return {};
    std::unique_lock lock(state_mutex_, std::defer_lock);
    if (!lock.try_lock_until(deadline) || !device_) return {};
    LifecycleSnapshot result;
    if (!device_->getState(result.dsp, synthLib::StateTypeGlobal) || result.dsp.empty()) return {};
    result.applied = applied_state_;
    result.generation = current_generation();
    return result;
  }

  bool set_state(std::span<const uint8_t> bytes) {
    if (!nodal_valid_lifecycle_state(bytes)) return false;
    std::scoped_lock lock(state_mutex_);
    if (!device_)
      return false;
    // Invalidate queued work from the previous state. The worker and consumer
    // use this generation to discard an event that was already in flight when
    // the host requested restore, so stale MIDI cannot overwrite the recall.
    generation_.fetch_add(1, std::memory_order_acq_rel);
    applied_state_.reset(current_generation());
    std::vector<uint8_t> state(bytes.begin(), bytes.end());
    const bool upstream_result =
        device_->setState(state, synthLib::StateTypeGlobal);
    std::vector<uint8_t> recalled;
    const bool readable =
        device_->getState(recalled, synthLib::StateTypeGlobal);
    // The current upstream setter can return false after applying the bytes.
    // Equal readable bytes are the authoritative success signal; unreadable
    // or different bytes remain a hard restore failure.
    if (readable && recalled == state) {
      // Global state is a multi dump, while Sync/RingMod/Distortion live in
      // each embedded single. Extract slot A before reading the compound byte;
      // indexing the multi header as a single would silently preserve garbage.
      n2x::State::MultiDump multi{};
      const auto copied = std::min(state.size(), multi.size());
      std::copy_n(state.begin(), copied, multi.begin());
      for (uint8_t part = 0; part < sync_ring_distortion_.size(); ++part) {
        n2x::State::SingleDump single{};
        n2x::State::extractSingleFromMulti(single, multi, part);
        const auto offset = n2x::State::getOffsetInSingleDump(n2x::Sync);
        if (single.size() > offset + 1)
          sync_ring_distortion_[part] = n2x::State::unpackNibbles(single, offset);
      }
    }
    return readable && recalled == state && (upstream_result || readable);
  }

  void apply_filter_type_state(uint8_t part, uint8_t value) {
    if (!device_ || part >= 4)
      return;
    std::vector<uint8_t> state;
    if (!device_->getState(state, synthLib::StateTypeGlobal) || state.empty())
      return;
    n2x::State::MultiDump multi{};
    const auto copied = std::min(state.size(), multi.size());
    std::copy_n(state.begin(), copied, multi.begin());
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, multi, part);
    if (!n2x::State::changeSingleParameter(single, n2x::FilterType, value))
      return;
    n2x::State::copySingleToMulti(multi, single, part);
    std::copy_n(multi.begin(), copied, state.begin());
    device_->setState(state, synthLib::StateTypeGlobal);
  }

  void apply_single_part_state(uint8_t part, uint8_t raw_param,
                               uint8_t raw_value) {
    if (!device_ || part >= 4)
      return;
    std::vector<uint8_t> state;
    if (!device_->getState(state, synthLib::StateTypeGlobal) || state.empty())
      return;
    n2x::State::MultiDump multi{};
    const auto copied = std::min(state.size(), multi.size());
    std::copy_n(state.begin(), copied, multi.begin());
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, multi, part);

    // Sensitivity entries are raw signed bytes at source indices 25..49.
    // The event carries the two's-complement byte unchanged (for example
    // -1 is 0xff), and the state helper packs its two nibbles.
    const auto offset = n2x::State::getOffsetInSingleDump(
        static_cast<n2x::SingleParam>(raw_param));
    if (offset + 1 >= single.size() ||
        !n2x::State::changeDumpParameter(single, offset, raw_value))
      return;
    n2x::State::copySingleToMulti(multi, single, part);
    std::copy_n(multi.begin(), copied, state.begin());
    device_->setState(state, synthLib::StateTypeGlobal);
  }

  void apply_patch_state(uint8_t part, uint32_t row, bool program_mode) {
    if (!device_ || part >= 4)
      return;
    if (row == kNodalPatchActionPrevious || row == kNodalPatchActionNext) {
      std::size_t selected_id = 0;
      {
        std::scoped_lock lock(g_nodal_preset_mutex);
        if (g_nodal_visible_presets.empty()) return;
        const auto selected = store_context_->patch_selection.load(std::memory_order_acquire);
        const auto it = std::find(g_nodal_visible_presets.begin(), g_nodal_visible_presets.end(),
                                  static_cast<std::size_t>(std::max(0, selected)));
        const auto position = it == g_nodal_visible_presets.end()
                                  ? std::size_t{0}
                                  : static_cast<std::size_t>(it - g_nodal_visible_presets.begin());
        const auto next = row == kNodalPatchActionPrevious
                              ? (position == 0 ? g_nodal_visible_presets.size() - 1 : position - 1)
                              : (position + 1) % g_nodal_visible_presets.size();
        selected_id = g_nodal_visible_presets[next];
      }
      store_context_->patch_selection.store(static_cast<int>(selected_id),
                                            std::memory_order_release);
      {
        std::scoped_lock name_lock(g_nodal_preset_mutex, store_context_->patch_name_mutex);
        if (selected_id >= 5 && selected_id - 5 < g_nodal_presets.size())
          store_context_->active_patch_name = g_nodal_presets[selected_id - 5].name;
        else
          store_context_->active_patch_name = nodal_current_entry_name(selected_id);
      }
      request_nodal_patch_name_repaint(store_context_);
      apply_patch_state(part, static_cast<uint32_t>(selected_id), program_mode);
      return;
    }
    std::vector<uint8_t> preset;
    std::optional<NodalStoreSelection> selected_identity;
    if (row == kNodalPatchActionDatabase) {
      std::optional<NodalStoreInstanceContext::DatabaseActivation> activation;
      {
        std::scoped_lock lock(store_context_->db_activation_mutex);
        activation.swap(store_context_->db_activation);
      }
      if (!activation || !nodal_valid_preset_dump(activation->sysex)) return;
      preset = std::move(activation->sysex);
      if (activation->part < 4) part = activation->part;
      selected_identity = std::move(activation->identity);
    } else if (row >= 5) {
      std::scoped_lock lock(g_nodal_preset_mutex);
      const auto index = static_cast<std::size_t>(row - 5);
      if (index >= g_nodal_presets.size()) return;
      preset = g_nodal_presets[index].sysex;
      if (!nodal_valid_preset_dump(preset)) return;
      const auto& entry = g_nodal_presets[index];
      if (entry.source_kind == NodalPreset::SourceKind::LocalStorage) {
        selected_identity = NodalStoreSelection{
            entry.local_bank_path,
            NodalStorePatch{preset[n2x::IdxMsgSpec], entry.performance, entry.name, preset},
            NodalStoreSelectionKind::LocalStorage,
            entry.local_bank_path.stem().string(), entry.categories, entry.tags, true};
      } else {
        selected_identity = NodalStoreSelection{
            entry.path,
            NodalStorePatch{preset[n2x::IdxMsgSpec], entry.performance, entry.name, preset},
            NodalStoreSelectionKind::ImportedFile,
            entry.path.filename().string(), entry.categories, entry.tags, false};
      }
    }
    std::vector<uint8_t> state;
    if (!device_->getState(state, synthLib::StateTypeGlobal) || state.empty())
      return;
    n2x::State::MultiDump multi{};
    const auto copied = std::min(state.size(), multi.size());
    std::copy_n(state.begin(), copied, multi.begin());
    // Locked regions keep the values they have now across this load.
    const auto previous_multi = multi;
    if (row < 4) {
      // Global state contains four embedded edit buffers without names. Build
      // a real edit-buffer dump, preserve its payload, and copy it into the
      // selected destination part. This is worker-only and bounded.
      n2x::State::SingleDump source{};
      n2x::State::extractSingleFromMulti(source, multi, row);
      n2x::State::SingleDump edit{};
      n2x::State::createDefaultSingle(edit, 0, n2x::SingleDumpBankEditBuffer);
      std::copy_n(source.begin() + n2x::g_sysexHeaderSize,
                  n2x::g_singleDataSize,
                  edit.begin() + n2x::g_sysexHeaderSize);
      n2x::State::copySingleToMulti(multi, edit, part);
      preset.assign(edit.begin(), edit.end());
      selected_identity = NodalStoreSelection{
          {}, NodalStorePatch{edit[n2x::IdxMsgSpec], false,
                              nodal_current_entry_name(row), preset},
          NodalStoreSelectionKind::CurrentBuffer, "Current edit buffer",
          {"Program"}, {"Program"}, false};
    } else if (row == 4) {
      // The fifth built-in row is the current multi/performance buffer.
      preset.assign(multi.begin(), multi.end());
      selected_identity = NodalStoreSelection{
          {}, NodalStorePatch{preset[n2x::IdxMsgSpec], true,
                              nodal_current_entry_name(row), preset},
          NodalStoreSelectionKind::CurrentBuffer, "Current performance",
          {"Performance"}, {"Performance"}, false};
    } else if (!nodal_apply_preset_to_multi(multi, preset, part)) {
      return;
    }
    // A single lands on one part; a performance can change every part.
    nodal_keep_locked_values(
        multi, previous_multi, store_context_->regions,
        row < 4 || (row != 4 && n2x::State::isSingleDump(preset)) ? std::optional<uint8_t>(part)
                                                                    : std::nullopt);
    // Program activation of a single/edit-buffer dump follows the source
    // editor's channel policy. Complete Performance dumps preserve all four
    // channels even when the UI is currently in Program mode.
    if (program_mode && (row < 4 || n2x::State::isSingleDump(preset)))
      nodal_apply_program_channel_policy(multi, part);
    std::copy_n(multi.begin(), copied, state.begin());
    // N2X State::setState applies the messages but unconditionally returns
    // false. Verify the resulting payload before assigning overwrite identity.
    // A failed/mismatched recall must also clear the previous local identity.
    (void)device_->setState(state, synthLib::StateTypeGlobal);
    std::vector<uint8_t> readback;
    const bool recalled = device_->getState(readback, synthLib::StateTypeGlobal) &&
        readback.size() >= n2x::g_multiDumpSize &&
        std::equal(multi.begin() + n2x::g_sysexHeaderSize,
                   multi.begin() + n2x::g_sysexHeaderSize + n2x::g_multiDataSize,
                   readback.begin() + n2x::g_sysexHeaderSize);
    store_context_->selection.set(part, recalled ? std::move(selected_identity)
                                                 : std::nullopt);
  }

  bool make_parameter_snapshot(uint8_t part, NodalParameterSnapshot& snapshot) {
    if (!device_ || (part >= 4 && part != 0xff)) return false;
    std::vector<uint8_t> state;
    if (!device_->getState(state, synthLib::StateTypeGlobal) || state.empty()) return false;
    n2x::State::MultiDump multi{};
    const auto copied = std::min(state.size(), multi.size());
    std::copy_n(state.begin(), copied, multi.begin());
    if (part == 0xff)
      part = static_cast<uint8_t>(std::min(
          n2x::State::getMultiParam(multi, n2x::MultiParam::SelectedChannel, 0),
          uint8_t{3}));
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, multi, part);
    snapshot = {};
    snapshot.part = part;
    snapshot.generation = generation_.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i)
      snapshot.ui[i] = nodal_snapshot_single_value(single, kNodalUiManifest[i]);
    for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i)
      snapshot.performance[i] = nodal_snapshot_performance_value(
          multi, kNodalPerformanceManifest[i]);
    for (std::size_t slot = 0; slot < snapshot.slot_active.size(); ++slot) {
      snapshot.slot_active[slot] = static_cast<float>(
          n2x::State::getMultiParam(
              multi, static_cast<n2x::MultiParam>(n2x::MultiParam::SlotAChannelActive + slot),
              0));
    }
    const auto packed = n2x::State::getSingleParam(single, n2x::SingleParam::Sync, 0);
    // Keep the worker's packed-byte cache aligned with the recalled dump.
    // A subsequent native Sync edit must preserve Ring Mod and Distortion
    // bits loaded by the patch instead of using the pre-recall cache. A
    // snapshot for an unselected part must not replace the cache used by the
    // currently selected part's CC35/80 edits.
    const auto selected_part = static_cast<uint8_t>(std::min(
        n2x::State::getMultiParam(multi, n2x::MultiParam::SelectedChannel, 0),
        uint8_t{3}));
    if (part == selected_part)
      sync_ring_distortion_[part] = static_cast<uint8_t>(packed & 0x13);
    snapshot.ring_mod = static_cast<float>((packed >> 1) & 0x01);
    std::array<n2x::State::SingleDump, 4> singles{};
    for (uint8_t p = 0; p < singles.size(); ++p) {
      n2x::State::extractSingleFromMulti(singles[p], multi, p);
      // Host automation may edit an unselected part's packed Sync byte; keep
      // its cache at the dump's value so a Ring Mod edit preserves Sync and
      // Distortion. The selected part's cache keeps the rule above.
      if (p != selected_part)
        sync_ring_distortion_[p] = static_cast<uint8_t>(
            n2x::State::getSingleParam(singles[p], n2x::SingleParam::Sync, 0) & 0x13);
    }
    for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k)
      snapshot.host[k] = nodal_host_source_value(multi, singles, kNodalHostSurface[k]);
    // Master Volume is a standalone emulator knob, not part of the multi
    // dump. Leave it NaN so the audio callback preserves the host's current
    // value while still synchronizing every serialized patch parameter.
    snapshot.master_volume = std::numeric_limits<float>::quiet_NaN();
    return true;
  }

  void publish_parameter_snapshot(uint8_t part,
                                  const NodalFeedbackMetadata& feedback) noexcept {
    NodalParameterSnapshot snapshot;
    if (!make_parameter_snapshot(part, snapshot)) return;
    snapshot.admission_sequence = feedback.admission_sequence;
    snapshot.feedback_valid = feedback.valid;
    snapshot.ui_baselines = feedback.ui_baselines;
    snapshot.performance_baselines = feedback.performance_baselines;
    snapshot.slot_active_baselines = feedback.slot_active_baselines;
    snapshot.ring_mod_baseline = feedback.ring_mod_baseline;
    snapshot.master_volume_baseline = feedback.master_volume_baseline;
    snapshot.host_baselines = feedback.host_baselines;
    // A full queue here violates the slot lifecycle invariant above. Report
    // the defect on the worker rather than silently calling it backpressure.
    if (!parameter_snapshots_.try_push(snapshot))
      std::fprintf(stderr, "NODAL_FEEDBACK_INVARIANT queue_full sequence=%llu\n",
                   static_cast<unsigned long long>(feedback.admission_sequence));
  }

private:
  enum class State : uint8_t { Free, Ready, Processing, Done };
  struct Slot {
    // AU supplies SysEx separately from short MIDI. Copy it without allocating
    // on the audio callback; construct Gearmulator vectors only on the worker.
    std::array<NodalSysexIngress, 32> host_sysex;
    std::size_t host_sysex_count = 0;
    std::vector<synthLib::SMidiEvent> midi;
    std::vector<synthLib::SMidiEvent> midi_out;
    std::vector<NodalPerformanceEvent> performance;
    std::vector<NodalPartControlEvent> part_controls;
    std::vector<NodalPatchEvent> patches;
    std::vector<NodalStoreEventRevision> revisions;
    NodalFeedbackMetadata feedback{};
    std::atomic<State> state{State::Free};
    std::size_t host_frames = 0;
    uint64_t start_sample = 0;  // position of its first sample in the submitted stream
    uint64_t sequence = 0;
    uint64_t generation = 0;
    std::size_t host_midi_count = 0;  // slot.midi starts with this many host/MIDI-input events
    bool has_device_traffic = false;
  };

  void process_store_request() noexcept {
    if (!store_service_ || !store_request_) return;
    try {
      std::optional<std::vector<uint8_t>> snapshot;
      {
        std::scoped_lock lock(state_mutex_);
        std::vector<uint8_t> global;
        if (capture_store_state(*store_request_, global))
          snapshot = nodal_store_snapshot(global, store_request_->command.performance,
                                          store_request_->command.part);
      }
      if (snapshot) {
        if (!store_service_->submit_snapshot(store_request_->sequence, std::move(*snapshot)))
          (void)store_service_->report_snapshot_failure(store_request_->sequence,
                                                       "Store snapshot rejected");
      } else {
        (void)store_service_->report_snapshot_failure(store_request_->sequence,
                                                     "Emulator state unavailable");
      }
      store_request_.reset();
    } catch (...) {
      (void)store_service_->report_snapshot_failure(store_request_->sequence,
                                                   "Store snapshot failed");
      store_request_.reset();
    }
  }

  void claim_store_request() noexcept {
    if (!store_service_ || store_request_) return;
    NodalStoreRequest request;
    if (!store_service_->try_take_request(request)) return;
    store_request_ = std::move(request);
    store_watermark_ = 0;
    for (const auto& slot : slots_) {
      if (slot.state.load(std::memory_order_acquire) == State::Ready)
        store_watermark_ = std::max(store_watermark_, slot.sequence);
    }
  }

  bool store_watermark_drained() const noexcept {
    if (!store_request_) return false;
    for (const auto& slot : slots_) {
      const auto state = slot.state.load(std::memory_order_acquire);
      if ((state == State::Ready || state == State::Processing) &&
          slot.sequence <= store_watermark_)
        return false;
    }
    return true;
  }

  // Like the source controller's createMultiDump: fold current edits into a
  // copy. Saving must never reset live voices or acknowledge unapplied audio.
  bool capture_store_state(const NodalStoreRequest& request, std::vector<uint8_t>& state) {
    if (!device_ || !device_->getState(state, synthLib::StateTypeGlobal) ||
        state.size() < n2x::g_multiDumpSize) return false;
    n2x::State::MultiDump multi{};
    std::copy_n(state.begin(), n2x::g_multiDumpSize, multi.begin());
    for (const auto& captured : request.command.captured_parameters) {
      // Audio queued before the Store request may have applied this edit
      // and then recalled a new patch. Never replay it over that recall.
      if (captured.revision <= store_context_->revisions.acknowledged(captured.id)) continue;
      if (!nodal_patch_parameter(multi, captured.id, captured.value, request.command.part))
        return false;
    }
    std::copy_n(multi.begin(), n2x::g_multiDumpSize, state.begin());
    return true;
  }

  void apply_requested_resampler_mode() {
    const auto mode = requested_resampler_mode_.load(std::memory_order_acquire);
    if (mode == applied_resampler_mode_ || !nodal_valid_resampler_mode(mode)) return;
    resampler_.setResamplerMode(static_cast<synthLib::Resampler::Mode>(mode));
    applied_resampler_mode_ = mode;
    resampler_output_latency_.store(resampler_.getOutputLatency(), std::memory_order_release);
  }

  // Worker: the slot's audio (silence when the device skipped it, e.g. for
  // an older generation) into the ring at its stream positions, after any
  // gap a dropped block left; then its MIDI output, stamped with the last
  // frame of the block; then the new produced frontier.
  void publish_rendered(Slot& slot) noexcept {
    const auto start = slot.start_sample;
    const auto frames = slot.host_frames;
    for (uint64_t position = worker_produced_; position < start; ++position) {
      const auto index = static_cast<std::size_t>(position & (ring_capacity_ - 1));
      for (auto& channel : ring_) channel[index] = 0.0f;
      ring_generation_[index] = slot.generation;
    }
    for (std::size_t i = 0; i < frames; ++i) {
      const auto index = static_cast<std::size_t>((start + i) & (ring_capacity_ - 1));
      for (std::size_t c = 0; c < ring_.size(); ++c) ring_[c][index] = scratch_[c][i];
      ring_generation_[index] = slot.generation;
    }
    const uint64_t last = start + (frames ? frames - 1 : 0);
    for (auto& event : slot.midi_out) {
      const auto write = output_write_.load(std::memory_order_relaxed);
      if (write - output_read_.load(std::memory_order_acquire) >= kOutputEvents) {
        dropped_output_events_.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      auto& entry = output_events_[write % kOutputEvents];
      entry.position = last;
      entry.generation = slot.generation;
      entry.event = event;  // worker thread: may grow the entry's SysEx storage
      output_write_.store(write + 1, std::memory_order_release);
    }
    slot.midi_out.clear();
    worker_produced_ = start + frames;
    produced_.store(worker_produced_, std::memory_order_release);
  }

  bool has_free_slot() const noexcept {
    for (const auto& slot : slots_)
      if (slot.state.load(std::memory_order_acquire) == State::Free) return true;
    return false;
  }

  bool has_ready_slot() const noexcept {
    for (const auto& slot : slots_)
      if (slot.state.load(std::memory_order_acquire) == State::Ready) return true;
    return false;
  }

  void run() noexcept {
#if defined(__APPLE__)
    pthread_setname_np("Nodal emulator worker");
#endif
    // The audio callback consumes this thread's block one callback later, and
    // the emulator's DSP and MC68331 threads it drives already run with
    // realtime policy. The original renders on the host's audio thread
    // itself. The worker joins the host's render workgroup when the host
    // publishes one (nodal_workgroup.hpp) and otherwise keeps the SDK's
    // no-workgroup realtime fallback: at default or user-interactive QoS it
    // missed a callback a few times every two minutes under a
    // core-saturating load.
    {
      NodalWorkgroupMembership membership;
      run_blocks(membership);
    }
    if (workgroup_) workgroup_->worker_exited();
  }

  void run_blocks(NodalWorkgroupMembership& membership) noexcept {
    while (!stop_.load(std::memory_order_acquire)) {
      if (workgroup_) membership.adopt(*workgroup_);
      store_request_hint_.store(false, std::memory_order_relaxed);
      claim_store_request();
      if (store_watermark_drained())
        process_store_request();
      Slot* candidate = nullptr;
      for (auto& slot : slots_) {
        if (slot.state.load(std::memory_order_acquire) != State::Ready)
          continue;
        if (candidate == nullptr || slot.sequence < candidate->sequence)
          candidate = &slot;
      }
      if (candidate == nullptr) {
        claim_store_request();
        if (store_watermark_drained()) process_store_request();
        if (idle_poll_us_ > 0) {
          std::this_thread::sleep_for(std::chrono::microseconds(idle_poll_us_));
          continue;
        }
        // Sleep until submit() publishes a slot, a Store request arrives, or
        // the bridge stops. Polling here (every 50 us, say) wakes the host
        // process ~10,000 times a second with nothing queued. The backstop
        // only bounds the cost of a missed hint; it is not part of normal
        // scheduling.
        work_signal_.wait_until([this] {
          return stop_.load(std::memory_order_acquire) ||
                 store_request_hint_.load(std::memory_order_acquire) ||
                 has_ready_slot() || (workgroup_ && !workgroup_->adopted());
        }, std::chrono::steady_clock::now() + kIdleBackstop);
        continue;
      }
      auto expected = State::Ready;
      if (!candidate->state.compare_exchange_strong(
              expected, State::Processing, std::memory_order_acq_rel,
              std::memory_order_relaxed))
        continue;
#if NODAL_TEST_HOOKS
      if (test_stall_ms_ > 0 && candidate->sequence == test_stall_sequence_)
        std::this_thread::sleep_for(std::chrono::milliseconds(test_stall_ms_));
#endif
      std::array<float*, 12> raw{};
      for (std::size_t c = 0; c < scratch_.size(); ++c) {
        raw[c] = scratch_[c].data();
        std::fill_n(raw[c], candidate->host_frames, 0.0f);
      }
      std::array<const float*, 4> inputs{};
      candidate->midi_out.clear();
      bool parameter_snapshot_pending = false;
      uint8_t parameter_snapshot_part = 0;
      {
        std::scoped_lock lock(state_mutex_);
        if (device_ && candidate->generation ==
                          generation_.load(std::memory_order_acquire)) {
          // State::setState queues a complete multi dump into Gearmulator's
          // emulated MIDI input.  Coalesce all direct state edits in this
          // slot so a burst of UI feedback cannot bury a following action
          // behind dozens of full dumps. Ordinary part CC events remain
          // queued below in their authored order.
          for (const auto& event : candidate->performance) {
            if (event.route == 71) {
              parameter_snapshot_pending = true;
              parameter_snapshot_part = std::min(event.value, uint8_t{3});
            }
          }
          for (const auto& control : candidate->part_controls) {
            control_audit_.processed(control.cc, control.kind == NodalPartControlKind::PackedRing);
            // This is deliberately off the host callback. createPartCC is the
            // Gearmulator State helper that preserves part/channel semantics.
            synthLib::SMidiEvent event(control.source);
            event.a = synthLib::M_CONTROLCHANGE;
            event.b = control.cc;
            event.c = control.value;
            if (control.kind == NodalPartControlKind::Sensitivity) {
              apply_single_part_state(control.part, control.raw_param, control.value);
              continue;
            }
            if (control.kind == NodalPartControlKind::FilterType) {
              apply_filter_type_state(control.part, control.value);
              continue;
            }
            if (control.part >= sync_ring_distortion_.size()) continue;
            if (control.kind == NodalPartControlKind::PackedSync) {
              sync_ring_distortion_[control.part] = static_cast<uint8_t>(
                  (sync_ring_distortion_[control.part] & ~uint8_t{1}) |
                  (control.value & 1));
              event.b = 35;
              event.c = sync_ring_distortion_[control.part] & 0x03;
            } else if (control.kind == NodalPartControlKind::PackedRing) {
              sync_ring_distortion_[control.part] = static_cast<uint8_t>(
                  (sync_ring_distortion_[control.part] & ~uint8_t{0x02}) |
                  ((control.value > 0 ? uint8_t{1} : uint8_t{0}) << 1));
              event.b = 35;
              event.c = sync_ring_distortion_[control.part] & 0x03;
            } else if (control.kind == NodalPartControlKind::PackedDistortion) {
              sync_ring_distortion_[control.part] = static_cast<uint8_t>(
                  (sync_ring_distortion_[control.part] & ~uint8_t{0x10}) |
                  ((control.value > 0 ? uint8_t{1} : uint8_t{0}) << 4));
            }
            n2x::State::createPartCC(control.part, event);
            candidate->midi.push_back(std::move(event));
          }
          for (const auto& event : candidate->patches) {
            apply_patch_state(event.part, event.row, event.program_mode);
            // Store actions only serialize the current edit/performance state;
            // they do not recall a dump, so they must not consume a snapshot
            // slot or cause a redundant host-state write.
            if (event.row != kNodalPatchActionStoreProgram &&
                event.row != kNodalPatchActionStorePerformance) {
              parameter_snapshot_pending = true;
              parameter_snapshot_part = event.part;
            }
          }
          for (std::size_t i = 0; i < candidate->host_sysex_count; ++i) {
            const auto& packet = candidate->host_sysex[i];
            auto event = packet.materialize();
            if (nodal_feedback_dump(event.sysex) != NodalFeedbackDump::None) {
              parameter_snapshot_pending = true;
              parameter_snapshot_part = candidate->feedback.part; // Preserve the admitted host selection.
            }
            candidate->midi.push_back(std::move(event));
          }
          if (auto* router = midi_router_.load(std::memory_order_acquire)) {
            // Host and MIDI-input events: the leading short messages and the
            // trailing SysEx. The editor's controls in between pass as they are.
            const auto host_short = candidate->host_midi_count;
            const auto host_sysex_start = candidate->midi.size() - candidate->host_sysex_count;
            const auto loaded = router->route(candidate->midi, [&](std::size_t i) {
              return i < host_short || i >= host_sysex_start;
            });
            if (loaded != 0) {
              parameter_snapshot_pending = true;
              const auto selected = candidate->feedback.part;
              parameter_snapshot_part = selected < 4 && (loaded & (1u << selected))
                                            ? selected
                                            : static_cast<uint8_t>(__builtin_ctz(loaded));
            }
          }
          // Host MIDI remains ordinary MIDI. Native UI controls were lowered
          // above with an explicit part and never use marker CCs on this path.
          for (auto& event : candidate->midi) {
            if (!event.sysex.empty()) continue;
          }
          candidate->midi.erase(
              std::remove_if(candidate->midi.begin(), candidate->midi.end(),
                             [](const auto& event) {
                               return event.a == 0 && event.sysex.empty();
                             }),
              candidate->midi.end());
          apply_requested_resampler_mode();
          // Host-rate in, host-rate out; the resampler calls the device at
          // its own rate and rescales MIDI offsets both ways, exactly as
          // synthLib::Plugin::process does in the original.
          for (auto& input : inputs) input = silence_.data();
          resampler_.process(inputs, raw, candidate->midi, candidate->midi_out,
                             static_cast<uint32_t>(candidate->host_frames),
                             [this](const synthLib::TAudioInputs& in,
                                    const synthLib::TAudioOutputs& out, std::size_t frames,
                                    const synthLib::ResamplerInOut::TMidiVec& midi_in,
                                    synthLib::ResamplerInOut::TMidiVec& midi_out) {
                               device_->process(in, out, frames, midi_in, midi_out);
                             });
          if (!candidate->performance.empty()) {
            // Keep performance dump emission after ordinary controls (placing
            // it first can swallow Arp Hold/Panic), but capture its baseline
            // HERE. A snapshot from before process/patch recall contains stale
            // single-patch bytes and would revert those changes when the full
            // multi dump is emitted. Never fall back to a pre-process snapshot.
            n2x::State::MultiDump state_multi{};
            std::vector<uint8_t> state_bytes;
            if (device_->getState(state_bytes, synthLib::StateTypeGlobal) &&
                state_bytes.size() >= n2x::g_multiDumpSize) {
              state_multi = *nodal_copy_multi_state(state_bytes);
              bool changed = false;
              for (const auto& event : candidate->performance)
                changed |= apply_performance_state(state_multi, event.route, event.value);
              if (changed) {
                nodal_write_multi_state(state_bytes, state_multi);
                device_->setState(state_bytes, synthLib::StateTypeGlobal);
              }
            }
          }
          // Admission alone is not application: failed state setters and later
          // recalls in this slot may supersede a submitted value. Grant opaque
          // lifecycle authority only when final device readback agrees.
          std::array<NodalParameterSnapshot, 4> applied_snapshots{};
          std::array<bool, 4> read_attempted{}, read_valid{};
          for (const auto& revision : candidate->revisions) {
            store_context_->revisions.acknowledge(revision.id, revision.revision);
            if (!revision.baseline) continue;
            const auto domain = revision.domain < 4 ? revision.domain : uint8_t{0};
            if (!read_attempted[domain]) {
              read_attempted[domain] = true;
              read_valid[domain] = make_parameter_snapshot(domain, applied_snapshots[domain]);
            }
            if (!read_valid[domain]) continue;
            const auto& actual = applied_snapshots[domain];
            constexpr auto base = 100+kNodalUiManifest.size();
            constexpr auto part_id = base+kNodalPerformanceManifest.size();
            float value = std::numeric_limits<float>::quiet_NaN();
            if (revision.id >= 100 && revision.id < base && revision.domain < 4)
              value = actual.ui[revision.id-100];
            else if (revision.id >= base && revision.id < part_id)
              value = actual.performance[revision.id-base];
            else if (revision.id == part_id+2 && revision.domain < 4)
              value = actual.ring_mod;
            else if (revision.id >= part_id+3 && revision.id < part_id+7)
              value = actual.slot_active[revision.id-part_id-3];
            if (value == revision.value)
              applied_state_.record(*revision.baseline, revision.domain, candidate->generation);
          }
          // Publish after the dump and this block's controls have all been
          // applied. If a Browser recall and a host CC share one block, the
          // snapshot therefore describes the emulator's final state and the
          // audio callback can update StateStore before the next block.
          if (parameter_snapshot_pending)
            if (routes(synthLib::MidiEventSource::Device, synthLib::MidiEventSource::Editor,
                       NodalRoutingMatrix::EventType::SysEx))
              publish_parameter_snapshot(parameter_snapshot_part, candidate->feedback);
        }
      }
      // Destroy worker-created SysEx storage here, never on the next audio
      // callback when this slot is reclaimed. Vector capacity remains reserved.
      candidate->midi.clear();
      publish_rendered(*candidate);
      candidate->state.store(State::Free, std::memory_order_release);
      offline_signal_.notify();
      lifecycle_signal_.notify();
      // Store snapshots are serviced after the completed audio block, so a
      // finite stream of queued audio cannot leave a request behind forever.
      claim_store_request();
      if (store_watermark_drained()) process_store_request();
    }
  }

  bool apply_performance_state(n2x::State::MultiDump& multi,
                               uint8_t route, uint8_t value) {
    if (route >= kNodalMultiRouteBase) {
      // A host-visible multi parameter without an editor control. The source
      // index is the n2x multi parameter number.
      const auto index = 264 + (route - kNodalMultiRouteBase);
      if (index > 353) return false;
      const auto param = static_cast<n2x::MultiParam>(index);
      if (n2x::State::getMultiParam(multi, param, 0) == value) return false;
      n2x::State::setMultiParam(multi, param, 0, value);
      return true;
    }
    if (route == 71) {
      // The native A-D selector is the importer-side projection of the
      // source controller's SelectedChannel multi parameter. Keep it in the
      // worker state path so subsequent part-sensitive events address the
      // same part as the original editor.
      n2x::State::setMultiParam(multi, n2x::MultiParam::SelectedChannel, 0,
                                static_cast<uint8_t>(std::min(value, uint8_t{3})));
    } else if (route == 72) {
      n2x::State::setMultiParam(multi, n2x::MultiParam::UnisonDetune, 0,
                                static_cast<uint8_t>(std::min(value, uint8_t{8})));
    } else if (route >= 73 && route <= 76) {
      // n2x's MultiParam values are consecutive for SlotA-DChannelActive
      // (324..327). These are independent of SelectedChannel (322), matching
      // the source Parts/PartButton contract and preserving per-slot recall.
      const auto part = static_cast<uint8_t>(route - 73);
      n2x::State::setMultiParam(
          multi, static_cast<n2x::MultiParam>(n2x::MultiParam::SlotAChannelActive + part),
          0, static_cast<uint8_t>(value > 0 ? 1 : 0));
    } else if (route >= 5 && route <= 12) {
      const auto base = route <= 8
                                 ? n2x::MultiParam::SlotAFilterEnvTrigger
                                 : n2x::MultiParam::SlotAAmpEnvTrigger;
      const auto part = static_cast<uint8_t>((route - 5) % 4);
      n2x::State::setMultiParam(
          multi, static_cast<n2x::MultiParam>(base + part), 0, value);
    } else if (route >= 13 && route <= 16) {
      const auto part = static_cast<uint8_t>(route - 13);
      n2x::State::setMultiParam(
          multi, static_cast<n2x::MultiParam>(n2x::MultiParam::SlotAMidiChannel + part), 0, value);
    } else if (route >= 17 && route <= 32) {
      const bool filter = route <= 24;
      const bool channel = (route >= 17 && route <= 20) ||
                           (route >= 25 && route <= 28);
      const auto base = filter
                                 ? (channel
                                        ? n2x::MultiParam::SlotAFilterEnvTrigMidiChannel
                                        : n2x::MultiParam::SlotAFilterEnvTrigMidiNoteNumber)
                                 : (channel
                                        ? n2x::MultiParam::SlotAAmpEnvTrigMidiChannel
                                        : n2x::MultiParam::SlotAAmpEnvTrigMidiNoteNumber);
      const auto route_base = route <= 20 ? 17 : route <= 24 ? 21 : route <= 28 ? 25 : 29;
      n2x::State::setMultiParam(
          multi, static_cast<n2x::MultiParam>(base + (route - route_base)), 0, value);
    } else if (route >= 33 && route <= 40) {
      const bool lfo1 = route <= 36;
      const auto route_base = lfo1 ? 33 : 37;
      const auto base = lfo1 ? n2x::MultiParam::SlotALfo1Sync
                             : n2x::MultiParam::SlotALfo2Sync;
      n2x::State::setMultiParam(
          multi, static_cast<n2x::MultiParam>(base + (route - route_base)), 0, value);
    } else if (route >= 41 && route <= 52) {
      const auto slot = static_cast<uint8_t>((route - 41) % 4);
      const auto base = route <= 44
                            ? n2x::MultiParam::SlotAMorphTrigger
                            : route <= 48
                                  ? n2x::MultiParam::SlotAMorphTrigMidiChannel
                                  : n2x::MultiParam::SlotAMorphTrigMidiNoteNumber;
      n2x::State::setMultiParam(
          multi, static_cast<n2x::MultiParam>(base + slot), 0, value);
    } else if (route == 53 || route == 54) {
      auto packed = n2x::State::getMultiParam(multi, n2x::MultiParam::OutModeABCD, 0);
      if (route == 53)
        packed = static_cast<uint8_t>((packed & 0xf0) | (value & 0x0f));
      else
        packed = static_cast<uint8_t>((packed & 0x0f) | ((value & 0x0f) << 4));
      n2x::State::setMultiParam(multi, n2x::MultiParam::OutModeABCD, 0, packed);
    } else if (route >= 55 && route <= 70) {
      const auto slot = static_cast<uint8_t>((route - 55) % 4);
      const auto base = route <= 58
                            ? n2x::MultiParam::SlotAChannelPressureAmount
                            : route <= 62
                                  ? n2x::MultiParam::SlotAChannelPressureDest
                                  : route <= 66
                                        ? n2x::MultiParam::SlotAExpressionPedalAmount
                                        : n2x::MultiParam::SlotAExpressionPedalDest;
      n2x::State::setMultiParam(
          multi, static_cast<n2x::MultiParam>(base + slot), 0, value);
    } else {
      const auto parameter = route == 1
                                 ? n2x::MultiParam::MasterTune
                                 : (route == 2
                                        ? n2x::MultiParam::BendRange
                                        : (route == 3
                                               ? n2x::MultiParam::KeyboardSplitActive
                                               : n2x::MultiParam::KeyboardSplitPointPoint));
      if (!n2x::State::changeDumpParameter(
              multi, n2x::State::getOffsetInMultiDump(parameter), value))
        return false;
    }
    return true;
  }

  NodalControlAuditCounters control_audit_;
  std::unique_ptr<n2x::Device> device_;
  const double host_sample_rate_;
  NodalPhysicalMidi& physical_midi_;
  std::shared_ptr<NodalStoreInstanceContext> store_context_;
  std::shared_ptr<NodalStoreService> store_service_;
  std::optional<NodalStoreRequest> store_request_;
  uint64_t store_watermark_ = 0;
  const std::size_t host_frames_capacity_;
  synthLib::ResamplerInOut resampler_;
  std::vector<float> silence_;
  std::atomic<uint8_t> requested_resampler_mode_{static_cast<uint8_t>(kNodalDefaultResamplerMode)};
  uint8_t applied_resampler_mode_ = 0xff;  // worker-owned
  std::atomic<uint32_t> block_latency_samples_{0};
  std::atomic<uint32_t> resampler_output_latency_{~0u};
  uint32_t device_latency_samples_ = 0;
  const NodalRoutingMatrix* routing_ = nullptr;
  std::size_t host_event_count_ = ~std::size_t{0};
  uint64_t submitted_samples_ = 0;  // audio thread
  uint64_t delivered_samples_ = 0;  // audio thread
  // Rendered output by stream position: written by the worker, read by the
  // callback for positions below produced_.
  std::size_t ring_capacity_ = 0;
  std::array<std::vector<float>, 4> ring_;
  std::vector<uint64_t> ring_generation_;
  std::array<std::vector<float>, 4> scratch_;  // worker
  uint64_t worker_produced_ = 0;               // worker
  std::atomic<uint64_t> produced_{0};
  struct OutputEvent {
    uint64_t position = 0;
    uint64_t generation = 0;
    synthLib::SMidiEvent event;
  };
  std::vector<OutputEvent> output_events_;
  std::atomic<uint64_t> output_write_{0};  // worker
  std::atomic<uint64_t> output_read_{0};   // audio thread
  std::atomic<uint64_t> dropped_blocks_{0};
  std::atomic<uint64_t> missed_frames_{0};
  std::atomic<uint64_t> dropped_output_events_{0};
  std::atomic<bool> wait_for_slot_{false};
  // MIDI of dropped blocks waiting for the next submitted one (audio thread).
  NodalMidiCarry<kMaxMidi> carry_;
  std::atomic<uint64_t> dropped_carry_events_{0};
#if NODAL_TEST_HOOKS
  // PULP_NODAL_TEST_WORKER_STALL="SEQ:MS": the worker sleeps MS before the
  // block with sequence SEQ, so tests can force backpressure.
  uint64_t test_stall_sequence_ = 0;
  long test_stall_ms_ = 0;
#endif
  std::array<Slot, kSlots> slots_;
  static constexpr std::size_t kParameterSnapshotSlots = kSlots;
  NodalFeedbackQueue<NodalParameterSnapshot, kParameterSnapshotSlots> parameter_snapshots_;
  std::array<uint8_t, 4> sync_ring_distortion_{};
  uint64_t next_submit_sequence_ = 1;
  mutable std::timed_mutex state_mutex_;
  NodalAppliedState applied_state_;
  std::atomic<bool> stop_{false};
  std::atomic<uint64_t> generation_{0};
  static constexpr auto kIdleBackstop = std::chrono::seconds(10);
  long idle_poll_us_ = 0;
  NodalWakeSignal work_signal_;
  mutable NodalWakeSignal offline_signal_;
  mutable NodalWakeSignal lifecycle_signal_;
  std::atomic<bool> store_request_hint_{false};
  uint64_t store_listener_ = 0;
  NodalWorkgroupPublication* workgroup_ = nullptr;
  std::atomic<NodalDeviceMidiRouter*> midi_router_{nullptr};
  std::thread worker_;
};

class NativeNodalProcessor final : public pulp::format::Processor,
                                   public pulp::format::AudioWorkgroupClient,
                                   public NodalRmlHostAccess,
                                   public NodalSettingsEngine,
                                   public NodalControlAuditAccess {
public:
  // AudioWorkgroupClient. A format adapter that knows the host's render
  // workgroup publishes it here and the emulator worker joins it. With an
  // SDK whose adapter never calls these (the AU v2 adapter before it gained
  // a render-context observer), the worker keeps its realtime fallback, so
  // the processor behaves the same on old and new SDKs.
  void set_audio_workgroup(void* workgroup) noexcept override {
    workgroup_publication_.publish(workgroup, false);
  }
  void set_audio_workgroup_from_render_context(void* workgroup) noexcept override {
    workgroup_publication_.publish(workgroup, true);
  }
  bool prepare_audio_workgroup_for_render() noexcept override {
    return bridge_ ? bridge_->adopt_workgroup_now() : true;
  }
  void wait_for_audio_workgroup_update() noexcept override {
    (void)prepare_audio_workgroup_for_render();
  }

  NativeNodalProcessor()
      : store_context_(std::make_shared<NodalStoreInstanceContext>(nodal_preset_directory())) {
    (void)nodal_configure_skin_variables(*rml_skin_variables());
    load_default_midi_learn();
    learn_scratch_.reserve(512);
#if defined(NODAL_PATCH_MANAGER)
    create_patch_manager();
#endif
  }
  ~NativeNodalProcessor() override {
    join_reboot();
#if defined(NODAL_PULP_RMLUI_PRODUCTION)
    // Editor views can outlive this instance (hosts retain them), and a
    // parked document may wait for the next editor. Both read this
    // processor, so close them and make retained views inert first.
    NodalRmlView::release_host(*this);
#endif
#if defined(NODAL_PATCH_MANAGER)
    patch_manager_.reset();
#endif
    {
      std::scoped_lock lock(store_context_->capture_mutex);
      store_context_->capture_command = {};
    }
    focus_transport_->end();
    focus_host_listener_.reset();
    host_forward_listener_.reset();
    store_listener_tokens_.clear();
  }

  pulp::format::PluginDescriptor descriptor() const override {
#if defined(NODAL_PULP_RMLUI_PRODUCTION)
    constexpr auto name = "Native Nodal RmlUi Proof";
    constexpr auto bundle_id = "com.pulp.importer.native-nodal-rml-proof";
#else
    constexpr auto name = "Native Nodal Proof";
    constexpr auto bundle_id = "com.pulp.importer.native-nodal-proof";
#endif
    return {.name = name, .manufacturer = "Pulp Importer Proof",
            .bundle_id = bundle_id, .version = NODAL_PRODUCT_VERSION,
            .category = pulp::format::PluginCategory::Instrument, .input_buses = {},
            .output_buses = {{"Out AB", 2}, {"Out CD", 2}}, .accepts_midi = true,
            // The original routes device MIDI and editor changes to the host
            // (MIDI routing matrix defaults). Declared so every format adapter
            // that can carry MIDI output offers it.
            .produces_midi = true};
  }

  // As the original's synthLib::Plugin: latency blocks x the prepared block
  // size, plus the device's internal MIDI-to-output latency, plus the
  // resampler's output latency, all in host samples. The bridge plays its
  // output exactly that many block samples late (consume), so the report is
  // the measured delay rather than an estimate.
  int latency_samples() const override {
    if (!bridge_) return 0;
    const auto resampler = bridge_->resampler_output_latency();
    return static_cast<int>(bridge_->block_latency_samples() + bridge_->device_latency_samples() +
                            (resampler == ~0u ? 0u : resampler));
  }

#if defined(NODAL_PULP_RMLUI_PRODUCTION)
  // Fixed design space, uniformly scaled by the host, opening at the stored
  // editor scale, with the authored aspect locked so every editor size stays
  // proportional.
  pulp::format::ViewSize view_size() const override {
    return nodal_editor_view_size(nodal_stored_editor_scale());
  }

  void on_view_resized(pulp::view::View&, uint32_t width, uint32_t height) override {
    if (width > 0 && height > 0) editor_live_size_ = {width, height};
  }

 private:
  // A scale picked from the editor menu: remembered for the next open, and
  // applied now where the host lets the plug-in resize its editor.
  void choose_editor_scale(double percent) {
    percent = nodal_sanitize_scale_percent(percent);
    (void)nodal_store_editor_scale(percent);
    const auto size = nodal_editor_size_for_scale(percent);
    (void)request_editor_resize(size.width, size.height);
  }

  // Last host-reported editor size; the resize grip measures drags from it.
  // UI thread only.
  NodalEditorSize editor_live_size_{};

 public:
#endif
  std::pair<uint32_t, uint32_t> editor_size() const override {
    // The authored 2275:1197 aspect at the stored editor scale; 100 % when
    // the user never chose one.
#if defined(NODAL_PULP_RMLUI_PRODUCTION)
    const auto size = nodal_editor_size_for_scale(nodal_stored_editor_scale());
    return {size.width, size.height};
#else
    return {840, 442};
#endif
  }

  // The host-visible surface: one parameter per public source description
  // (parts A-D plus the performance values), with the source's identity,
  // name, range, default, grouping and value text. The editor-facing store
  // parameters above stay registered for the editor, saved state and older
  // sessions, but are hidden from hosts.
  static void define_host_surface(pulp::state::StateStore& store) {
    (void)nodal_host_routing();
    static constexpr std::array<const char*, 5> kGroups{"A", "B", "C", "D", "Global"};
    for (std::size_t g = 0; g < kGroups.size(); ++g)
      store.add_group({.id = static_cast<int>(g + 1), .name = kGroups[g]});
    for (const auto& spec : kNodalHostSurface) {
      pulp::state::ParamInfo info{
          .id = static_cast<pulp::state::ParamID>(spec.id),
          .name = std::string(spec.name),
          .unit = "",
          .range = {static_cast<float>(spec.minimum), static_cast<float>(spec.maximum),
                    static_cast<float>(spec.default_value), 1.0f},
          .group_id = spec.part < 4 ? spec.part + 1 : 5};
      const auto* row = &spec;
      info.to_string = [row](float value) {
        return std::string(nodal_host_text(*row, static_cast<int>(std::lround(value))));
      };
      info.from_string = [row](const std::string& text) {
        const auto parsed = nodal_host_parse(*row, text);
        return parsed ? static_cast<float>(*parsed) : std::numeric_limits<float>::quiet_NaN();
      };
      if (spec.is_discrete) {
        info.kind = pulp::state::ParamKind::Enum;
        for (int value = spec.minimum; value <= spec.maximum; ++value)
          info.value_labels.emplace_back(nodal_host_text(spec, value));
      }
      store.add_parameter(std::move(info));
    }
  }

  void define_parameters(pulp::state::StateStore& store) override {
    for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i) {
      const auto& spec = kNodalUiManifest[i];
      auto options = split_options(spec.options_csv);
      const bool toggle = std::string_view(spec.kind) == "toggle";
      const bool discrete = toggle || std::string_view(spec.kind) == "dropdown";
      const bool single = spec.single_param >= 0;
      const float minimum = single ? static_cast<float>(spec.value_min) : 0.0f;
      const float maximum = single ? static_cast<float>(spec.value_max)
                                   : (discrete ? static_cast<float>(options.size() - 1) : 127.0f);
      pulp::state::ParamInfo info{
          .id = static_cast<pulp::state::ParamID>(100 + i),
          .name = spec.id,
          .unit = single ? "signed256" : (discrete ? "" : "MIDI"),
          .range = {minimum, maximum, spec.default_value, single ? 1.0f : (discrete ? 1.0f : 0.0f)},
          .kind = toggle ? pulp::state::ParamKind::Toggle
                         : (discrete ? pulp::state::ParamKind::Enum
                                      : pulp::state::ParamKind::Continuous),
          .value_labels = std::move(options)};
      info.hidden = true;
      store.add_parameter(std::move(info));
    }
    for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i) {
      const auto& spec = kNodalPerformanceManifest[i];
      const bool toggle = std::string_view(spec.kind) == "toggle";
      const bool choice = std::string_view(spec.kind) == "choice";
      std::vector<std::string> labels;
      if (choice) {
        labels = split_labels(spec.options);
        if (labels.empty()) {
          labels.reserve(static_cast<std::size_t>(spec.option_count));
          for (int value = 0; value < spec.option_count; ++value)
            labels.push_back(std::to_string(value));
        }
      }
      pulp::state::ParamInfo info{
          .id = static_cast<pulp::state::ParamID>(100 + kNodalUiManifest.size() + i),
          .name = spec.id,
          .unit = "",
          .range = {spec.min_value, spec.max_value, spec.default_value,
                    spec.step},
          .kind = toggle ? pulp::state::ParamKind::Toggle
                         : (choice ? pulp::state::ParamKind::Enum
                                   : pulp::state::ParamKind::Continuous),
          .value_labels = std::move(labels)};
      info.hidden = true;
      store.add_parameter(std::move(info));
    }
    pulp::state::ParamInfo selected_part{
        .id = static_cast<pulp::state::ParamID>(100 + kNodalUiManifest.size() +
                                                 kNodalPerformanceManifest.size()),
        .name = "selected_part",
        .unit = "",
        .range = {0.0f, 3.0f, 0.0f, 1.0f},
        .kind = pulp::state::ParamKind::Enum,
        .value_labels = {"A", "B", "C", "D"}};
    selected_part.hidden = true;
    store.add_parameter(std::move(selected_part));
    pulp::state::ParamInfo master_volume{
        .id = static_cast<pulp::state::ParamID>(100 + kNodalUiManifest.size() +
                                                 kNodalPerformanceManifest.size() + 1),
        .name = "master_volume",
        .unit = "",
        .range = {0.0f, 255.0f, 255.0f, 1.0f},
        .kind = pulp::state::ParamKind::Continuous};
    master_volume.hidden = true;
    store.add_parameter(std::move(master_volume));
    // Ring Mod is packed with Sync in the source CC35 byte. Append this
    // parameter after the established IDs so existing host automation remains
    // stable while the native overlay gets per-instance persisted state.
    pulp::state::ParamInfo ring_mod{
        .id = static_cast<pulp::state::ParamID>(100 + kNodalUiManifest.size() +
                                                 kNodalPerformanceManifest.size() + 2),
        .name = "ring_mod",
        .unit = "",
        .range = {0.0f, 1.0f, 0.0f, 1.0f},
        .kind = pulp::state::ParamKind::Toggle};
    ring_mod.hidden = true;
    store.add_parameter(std::move(ring_mod));
    // Keep these appended after the established native IDs. The original AU
    // exposes them as PerfSlotActiveA-D (parameter IDs 324..327 in the source
    // controller); host IDs here remain stable for existing automation while
    // state serialization gains the missing per-slot active controls.
    constexpr std::array<const char*, 4> kSlotActiveNames{
        "perf_slot_active_a", "perf_slot_active_b", "perf_slot_active_c",
        "perf_slot_active_d"};
    for (std::size_t slot = 0; slot < kSlotActiveNames.size(); ++slot) {
      pulp::state::ParamInfo active{
          .id = static_cast<pulp::state::ParamID>(100 + kNodalUiManifest.size() +
                                                   kNodalPerformanceManifest.size() + 3 +
                                                   slot),
          .name = kSlotActiveNames[slot],
          .unit = "",
          // A is active in the source default multi dump; B-D are inactive.
          .range = {0.0f, 1.0f, slot == 0 ? 1.0f : 0.0f, 1.0f},
          .kind = pulp::state::ParamKind::Toggle};
      active.hidden = true;
      store.add_parameter(std::move(active));
    }
    define_host_surface(store);
    for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k)
      host_definition_baselines_[k] = store.capture_feedback_baseline(
          static_cast<pulp::state::ParamID>(kNodalHostSurface[k].id));
    constexpr uint16_t kStoreParameterEnd = static_cast<uint16_t>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 7);
    for (uint16_t id = 100; id < kStoreParameterEnd; ++id)
      store_context_->revisions.seed(id, store.get_value(static_cast<pulp::state::ParamID>(id)));
    static_assert(kStoreParameterEnd <= NodalBootstrapState::capacity);
    for (uint16_t id = 100; id < kStoreParameterEnd; ++id)
      bootstrap_state_.capture(store, static_cast<pulp::state::ParamID>(id));
    (void)nodal_host_surface_index(0);  // build the lookup off the listener path
    store_listener_tokens_.push_back(store.add_audio_listener(
        [context = store_context_, &store](pulp::state::ParamID id, float) {
          // Host-surface IDs are 31-bit hashes; truncating one could alias an
          // editor slot in the revision ledger. Record when the host wrote one.
          if (id >= NodalStoreRevisionLedger::kSlots) {
            if (const auto k = nodal_host_surface_index(id); k >= 0)
              context->host_written_at[static_cast<std::size_t>(k)].store(
                  context->revisions.tick(), std::memory_order_release);
            return;
          }
          context->revisions.mark(static_cast<uint16_t>(id));
          context->revisions.observe(static_cast<uint16_t>(id), store.get_value(id));
          constexpr auto part_id = 100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size();
          if (id == part_id)
            context->selection.part.store(static_cast<uint8_t>(std::clamp(
                std::lround(store.get_value(id)), 0l, 3l)), std::memory_order_release);
        }));
    const std::weak_ptr<NodalStoreInstanceContext> weak_context = store_context_;
    store_context_->capture_command = [weak_context, &store](
        NodalStoreMenuEntry& command) {
      const auto context = weak_context.lock();
      if (!context) return;
      command.capture_valid = false;
      for (int attempt = 0; attempt != 4; ++attempt) {
        const auto generation = store.state_generation();
        command.capture_generation = generation;
        command.captured_parameters.clear();
        bool coherent = true;
        for (uint16_t id = 100; id < kStoreParameterEnd; ++id) {
          const auto revision = context->revisions.revision(id);
          const auto value = store.get_value(static_cast<pulp::state::ParamID>(id));
          const auto observed = context->revisions.observed(id);
          if (revision != context->revisions.revision(id) || value != observed) {
            coherent = false;
            break;
          }
          // Master volume is an emulator knob, not serialized patch data.
          constexpr auto master_id = 100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 1;
          if (id != master_id && revision > context->revisions.acknowledged(id))
            command.captured_parameters.push_back({id, value, revision});
        }
        if (coherent && store.state_snapshot_is_current(generation) &&
            command.part == context->selection.part.load(std::memory_order_acquire)) {
          command.capture_valid = true;
          return;
        }
      }
      command.captured_parameters.clear();

    };
  }

  std::unique_ptr<pulp::view::View> create_view() override {
#if defined(NODAL_PULP_RMLUI_PRODUCTION)
    const auto [width, height] = editor_size();
    auto view = make_nodal_rml_view(*this, width, height);
    editor_live_size_ = {width, height};
    if (view) {
      static_cast<NodalRmlView*>(view.get())->set_scale_menu(
          [] { return nodal_stored_editor_scale(); },
          [this](double percent) { choose_editor_scale(percent); });
    }
    if (view && nodal_editor_owns_resize_grip()) {
      auto grip = std::make_unique<NodalResizeGrip>(
          [this] { return editor_live_size_; },
          [this](std::uint32_t w, std::uint32_t h) { return request_editor_resize(w, h); },
          NodalEditorSize{width, height});
      grip->on_settled = [](NodalEditorSize size) {
        (void)nodal_store_editor_scale(nodal_scale_percent_for_width(size.width));
      };
      view->add_child(std::move(grip));
    }
    return view;
#else
    g_nodal_build_store_context = store_context_;
    g_nodal_build_midi_manager = &physical_midi_;
    g_nodal_build_patch_request = &patch_request_;
    g_nodal_build_actions = &actions_;
    g_nodal_build_vm_map_mode = &vm_map_mode_;
    g_nodal_build_program_mode = &program_mode_;
    register_nodal_sprite_knob();
    register_nodal_performance_knob();
    register_nodal_detune_knob();
    register_nodal_global_knob();
    register_nodal_sprite_button();
    register_nodal_main_button();
    register_nodal_store_button();
    register_nodal_main_sync_slider();
    register_nodal_performance_button();
    register_nodal_performance_choice();
    register_nodal_midi_port_choice();
    register_nodal_sprite_choice();
    register_nodal_conditional_panel();
    register_nodal_page_controls();
    register_nodal_rom_selector();
    // The parameter model remains complete (all 79 product entries are registered),
    // while this fidelity slice deliberately lowers the source performance
    // controls whose geometry and routes are known. Remaining controls stay
    // available to the processor and are reported as explicit follow-up work.
    std::string svg = kNodalSkinSvg;
    std::vector<pulp::view::DesignFrameElement> elements;
    struct PanelControl { const char* id; float x; float y; float w; float h; };
    // Coordinates are taken from n2xTrancy.rml (source pixels) and multiplied
    // by the authored rootScale 0.5. Choice controls use the first source
    // button in their valueOn group; DesignFrameView owns the value domain.
    // This covers every parameter in the semantic manifest on the main page;
    // browser actions and the remaining performance matrix remain follow-up work.
    constexpr PanelControl panel[] = {
        {"portamento", 715, 960, 113, 113},
        {"voice_mode", 518, 927, 70, 70},
        {"unison", 857, 881, 70, 70},
        {"octave_shift", 1053, 938, 70, 70},
        {"modwheel_dest", 1222, 938, 70, 70},
        {"lfo1_rate", 36, 88, 113, 113},
        {"lfo1_waveform", 162, 50, 70, 70},
        {"lfo1_dest", 313, 50, 70, 70},
        {"lfo1_level", 508, 88, 113, 113},
        {"lfo2_rate", 36, 350, 113, 113},
        {"lfo2_dest", 162, 45, 70, 70},
        {"arp_range", 508, 350, 113, 113},
        {"mod_env_attack", 36, 619, 113, 113},
        {"mod_env_decay", 196, 619, 113, 113},
        {"mod_env_dest", 323, 611, 70, 70},
        {"mod_env_level", 508, 619, 113, 113},
        {"osc1_waveform", 684, 79, 70, 70},
        {"osc2_waveform", 1101, 79, 70, 70},
        {"osc2_pitch", 921, 107, 113, 113},
        {"osc2_pitch_fine", 923, 377, 113, 113},
        {"fm_depth", 719, 377, 113, 113},
        {"osc2_keytrack", 1082, 398, 70, 70},
        {"pulse_width", 719, 619, 113, 113},
        {"sync", 888, 602, 70, 70},
        {"mix", 1102, 619, 113, 113},
        {"amp_env_attack", 1344, 88, 113, 113},
        {"amp_env_decay", 1504, 88, 113, 113},
        {"amp_env_sustain", 1664, 88, 113, 113},
        {"amp_env_release", 1824, 88, 113, 113},
        {"filter_env_attack", 1344, 377, 113, 113},
        {"filter_env_decay", 1505, 377, 113, 113},
        {"filter_env_sustain", 1666, 377, 113, 113},
        {"filter_env_release", 1826, 377, 113, 113},
        {"filter_type", 1954, 369, 70, 70},
        {"cutoff", 1344, 619, 113, 113},
        {"resonance", 1504, 619, 113, 113},
        {"filter_env_amount", 1664, 619, 113, 113},
        {"filter_velocity", 1627, 548, 70, 70},
        {"filter_keytrack", 1791, 592, 70, 70},
        {"distortion", 1954, 705, 70, 70},
        {"auto", 685, 1071, 70, 70},
        {"mix_secondary", 1102, 619, 113, 113},
        // The manifest's `output` alias is CCGain, the amplifier Gain knob.
        // MasterVolume has its own global SysEx control in the footer.
        {"output", 1987, 88, 113, 113},
        {"o2_pitch_sens", 921, 107, 113, 113},
        {"o2_pitch_fine_sens", 923, 377, 113, 113},
        {"mix_sens", 1102, 619, 113, 113},
        {"cutoff_sens", 1344, 619, 113, 113},
        {"resonance_sens", 1504, 619, 113, 113},
        {"filter_env_amount_sens", 1664, 619, 113, 113},
        {"pw_sens", 719, 619, 113, 113},
        {"fm_depth_sens", 719, 377, 113, 113},
        {"filter_env_a_sens", 1344, 377, 113, 113},
        {"filter_env_d_sens", 1505, 377, 113, 113},
        {"filter_env_s_sens", 1666, 377, 113, 113},
        {"filter_env_r_sens", 1826, 377, 113, 113},
        {"amp_env_a_sens", 1344, 88, 113, 113},
        {"amp_env_d_sens", 1504, 88, 113, 113},
        {"amp_env_s_sens", 1664, 88, 113, 113},
        {"amp_env_r_sens", 1824, 88, 113, 113},
        {"portamento_sens", 715, 960, 113, 113},
        {"gain_sens", 1987, 88, 113, 113},
        {"mod_env_a_sens", 36, 619, 113, 113},
        {"mod_env_d_sens", 196, 619, 113, 113},
        {"mod_env_level_sens", 508, 619, 113, 113},
        {"lfo1_rate_sens", 36, 88, 113, 113},
        {"lfo1_level_sens", 508, 88, 113, 113},
        {"lfo2_rate_sens", 36, 350, 113, 113},
        {"arp_range_sens", 508, 350, 113, 113},
    };
    constexpr PanelControl performance_panel[] = {
        {"perf_midi_channel_a", 40, 88, 315, 35},
        {"perf_midi_channel_b", 450, 88, 315, 35},
        {"perf_midi_channel_c", 864, 88, 315, 35},
        {"perf_midi_channel_d", 1280, 88, 315, 35},
        {"perf_master_tune", 1754, 80, 113, 113},
        {"perf_bend_range", 1931, 80, 113, 113},
        {"perf_keyboard_split", 1668, 254, 70, 70},
        {"perf_split_point", 1700, 346, 420, 35},
        {"perf_filter_trigger_a", 9, 188, 70, 70},
        {"perf_filter_trigger_b", 424, 188, 70, 70},
        {"perf_filter_trigger_c", 839, 188, 70, 70},
        {"perf_filter_trigger_d", 1254, 188, 70, 70},
        {"perf_amp_trigger_a", 9, 297, 70, 70},
        {"perf_amp_trigger_b", 424, 297, 70, 70},
        {"perf_amp_trigger_c", 839, 297, 70, 70},
        {"perf_amp_trigger_d", 1254, 297, 70, 70},
        {"perf_filter_trigger_midi_channel_a", 40, 264, 150, 35},
        {"perf_filter_trigger_midi_channel_b", 450, 264, 150, 35},
        {"perf_filter_trigger_midi_channel_c", 864, 264, 150, 35},
        {"perf_filter_trigger_midi_channel_d", 1280, 264, 150, 35},
        {"perf_filter_trigger_note_a", 205, 264, 150, 35},
        {"perf_filter_trigger_note_b", 615, 264, 150, 35},
        {"perf_filter_trigger_note_c", 1029, 264, 150, 35},
        {"perf_filter_trigger_note_d", 1445, 264, 150, 35},
        {"perf_amp_trigger_midi_channel_a", 40, 375, 150, 35},
        {"perf_amp_trigger_midi_channel_b", 450, 375, 150, 35},
        {"perf_amp_trigger_midi_channel_c", 864, 375, 150, 35},
        {"perf_amp_trigger_midi_channel_d", 1280, 375, 150, 35},
        {"perf_amp_trigger_note_a", 205, 375, 150, 35},
        {"perf_amp_trigger_note_b", 615, 375, 150, 35},
        {"perf_amp_trigger_note_c", 1029, 375, 150, 35},
        {"perf_amp_trigger_note_d", 1445, 375, 150, 35},
        {"perf_lfo1_sync_a", 40, 159, 150, 35},
        {"perf_lfo1_sync_b", 450, 159, 150, 35},
        {"perf_lfo1_sync_c", 864, 159, 150, 35},
        {"perf_lfo1_sync_d", 1280, 159, 150, 35},
        {"perf_lfo2_sync_a", 205, 159, 150, 35},
        {"perf_lfo2_sync_b", 615, 159, 150, 35},
        {"perf_lfo2_sync_c", 1029, 159, 150, 35},
        {"perf_lfo2_sync_d", 1445, 159, 150, 35},
        {"perf_morph_trigger_a", 9, 406, 70, 70},
        {"perf_morph_trigger_b", 424, 406, 70, 70},
        {"perf_morph_trigger_c", 839, 406, 70, 70},
        {"perf_morph_trigger_d", 1254, 406, 70, 70},
        {"perf_morph_trigger_midi_channel_a", 40, 482, 150, 35},
        {"perf_morph_trigger_midi_channel_b", 450, 482, 150, 35},
        {"perf_morph_trigger_midi_channel_c", 864, 482, 150, 35},
        {"perf_morph_trigger_midi_channel_d", 1280, 482, 150, 35},
        {"perf_morph_trigger_note_a", 205, 482, 150, 35},
        {"perf_morph_trigger_note_b", 615, 482, 150, 35},
        {"perf_morph_trigger_note_c", 1029, 482, 150, 35},
        {"perf_morph_trigger_note_d", 1445, 482, 150, 35},
        {"perf_output_mode_ab", 1700, 423, 420, 35},
        {"perf_output_mode_cd", 1700, 483, 420, 35},
        {"perf_channel_pressure_amount_a", 40, 553, 315, 35},
        {"perf_channel_pressure_amount_b", 450, 553, 315, 35},
        {"perf_channel_pressure_amount_c", 864, 553, 315, 35},
        {"perf_channel_pressure_amount_d", 1280, 553, 315, 35},
        {"perf_channel_pressure_dest_a", 40, 613, 315, 35},
        {"perf_channel_pressure_dest_b", 450, 613, 315, 35},
        {"perf_channel_pressure_dest_c", 864, 613, 315, 35},
        {"perf_channel_pressure_dest_d", 1280, 613, 315, 35},
        {"perf_expression_pedal_amount_a", 40, 685, 315, 35},
        {"perf_expression_pedal_amount_b", 450, 685, 315, 35},
        {"perf_expression_pedal_amount_c", 864, 685, 315, 35},
        {"perf_expression_pedal_amount_d", 1280, 685, 315, 35},
        {"perf_expression_pedal_dest_a", 40, 746, 315, 35},
        {"perf_expression_pedal_dest_b", 450, 746, 315, 35},
        {"perf_expression_pedal_dest_c", 864, 746, 315, 35},
        {"perf_expression_pedal_dest_d", 1280, 746, 315, 35},
    };
    elements.reserve(std::size(panel));
    pulp::view::DesignFrameElement background_surface;
    background_surface.kind = pulp::view::DesignFrameElement::Kind::custom;
    background_surface.factory_id = "nodal.background_surface";
    background_surface.x = 0.0f;
    background_surface.y = 0.0f;
    background_surface.w = 2275.0f * kNodalUiScale;
    background_surface.h = 1197.0f * kNodalUiScale;
    elements.push_back(std::move(background_surface));
    pulp::view::DesignFrameElement page_surface;
    page_surface.kind = pulp::view::DesignFrameElement::Kind::custom;
    page_surface.factory_id = "nodal.page_surface";
    page_surface.x = 60.0f * kNodalUiScale;
    page_surface.y = 60.0f * kNodalUiScale;
    page_surface.w = 2153.0f * kNodalUiScale;
    page_surface.h = 803.0f * kNodalUiScale;
    elements.push_back(std::move(page_surface));
    pulp::view::DesignFrameElement patch_browser;
    patch_browser.kind = pulp::view::DesignFrameElement::Kind::custom;
    patch_browser.factory_id = "nodal.patch_browser";
    patch_browser.x = 75.0f * kNodalUiScale;
    patch_browser.y = 105.0f * kNodalUiScale;
    patch_browser.w = 2128.0f * kNodalUiScale;
    patch_browser.h = 745.0f * kNodalUiScale;
    patch_browser.cx = patch_browser.x + patch_browser.w * 0.5f;
    patch_browser.cy = patch_browser.y + patch_browser.h * 0.5f;
    patch_browser.hit_radius = std::min(patch_browser.w, patch_browser.h) * 0.5f;
    elements.push_back(std::move(patch_browser));
    pulp::view::DesignFrameElement page_tabs;
    page_tabs.kind = pulp::view::DesignFrameElement::Kind::custom;
    page_tabs.factory_id = "nodal.page_tabs";
    page_tabs.x = 1658.0f * kNodalUiScale;
    page_tabs.y = 897.0f * kNodalUiScale;
    // The authored buttons include a small inter-tab seam. Give the overlay
    // the full three-button span so PERF remains reachable at the right edge.
    page_tabs.w = 546.0f * kNodalUiScale;
    page_tabs.h = 67.5f * kNodalUiScale;
    elements.push_back(std::move(page_tabs));
    pulp::view::DesignFrameElement panic;
    panic.kind = pulp::view::DesignFrameElement::Kind::custom;
    panic.factory_id = "nodal.panic_button";
    panic.x = 2095.0f * kNodalUiScale;
    panic.y = 990.0f * kNodalUiScale;
    panic.w = 109.0f * kNodalUiScale;
    panic.h = 40.0f * kNodalUiScale;
    panic.cx = panic.x + panic.w * 0.5f;
    panic.cy = panic.y + panic.h * 0.5f;
    panic.hit_radius = std::min(panic.w, panic.h) * 0.5f;
    elements.push_back(std::move(panic));
    pulp::view::DesignFrameElement master_volume;
    master_volume.kind = pulp::view::DesignFrameElement::Kind::custom;
    master_volume.factory_id = "nodal.global_knob";
    master_volume.x = 74.0f * kNodalUiScale;
    master_volume.y = 961.0f * kNodalUiScale;
    master_volume.w = 113.0f * kNodalUiScale;
    master_volume.h = 113.0f * kNodalUiScale;
    master_volume.cx = master_volume.x + master_volume.w * 0.5f;
    master_volume.cy = master_volume.y + master_volume.h * 0.5f;
    master_volume.hit_radius = std::min(master_volume.w, master_volume.h) * 0.5f;
    master_volume.param_key = "master_volume";
    master_volume.placeholder = "Master Volume";
    master_volume.value = 1.0f;
    elements.push_back(std::move(master_volume));
    for (int part = 0; part < 4; ++part) {
      pulp::view::DesignFrameElement selector;
      selector.kind = pulp::view::DesignFrameElement::Kind::custom;
      selector.factory_id = "nodal.part_selector";
      selector.custom_props = std::to_string(part);
      selector.param_key = "selected_part";
      selector.x = (218.0f + static_cast<float>(part) * 73.0f) * kNodalUiScale;
      selector.y = 1023.0f * kNodalUiScale;
      selector.w = 74.0f * kNodalUiScale;
      selector.h = 56.0f * kNodalUiScale;
      selector.cx = selector.x + selector.w * 0.5f;
      selector.cy = selector.y + selector.h * 0.5f;
      selector.hit_radius = std::min(selector.w, selector.h) * 0.5f;
      elements.push_back(std::move(selector));
      pulp::view::DesignFrameElement midi_led;
      midi_led.kind = pulp::view::DesignFrameElement::Kind::custom;
      midi_led.factory_id = "nodal.part_midi_led";
      midi_led.custom_props = std::to_string(part);
      midi_led.x = (203.0f + static_cast<float>(part) * 73.0f) * kNodalUiScale;
      midi_led.y = 1063.0f * kNodalUiScale;
      midi_led.w = 70.0f * kNodalUiScale;
      midi_led.h = 70.0f * kNodalUiScale;
      elements.push_back(std::move(midi_led));
    }
    pulp::view::DesignFrameElement conditional_panel;
    conditional_panel.kind = pulp::view::DesignFrameElement::Kind::custom;
    conditional_panel.factory_id = "nodal.lfo2_conditional_panel";
    conditional_panel.param_key = "lfo2_dest";
    conditional_panel.x = 60.0f * kNodalUiScale;
    conditional_panel.y = (60.0f + 267.0f) * kNodalUiScale;
    conditional_panel.w = 661.0f * kNodalUiScale;
    conditional_panel.h = 268.0f * kNodalUiScale;
    conditional_panel.value = 0.0f;
    elements.push_back(std::move(conditional_panel));
    for (const auto& placed : panel) {
      if (std::string_view(placed.id) == "mix_secondary")
        continue;  // explicit source alias; do not stack two hit regions
      const auto it = std::find_if(kNodalUiManifest.begin(), kNodalUiManifest.end(),
                                   [&](const auto& spec) { return std::string_view(spec.id) == placed.id; });
      if (it == kNodalUiManifest.end())
        continue;
      const auto& spec = *it;
      pulp::view::DesignFrameElement element;
      element.kind = pulp::view::DesignFrameElement::Kind::knob;
      if (std::string_view(spec.kind) == "fader" &&
          std::string_view(placed.id) != "output")
        element.kind = pulp::view::DesignFrameElement::Kind::fader;
      else if (std::string_view(spec.kind) == "toggle") {
        element.kind = pulp::view::DesignFrameElement::Kind::custom;
        element.factory_id = "nodal.sprite_button";
      }
      else if (std::string_view(spec.kind) == "dropdown")
      {
        element.kind = pulp::view::DesignFrameElement::Kind::custom;
        element.factory_id = "nodal.sprite_choice";
      }
      if (element.kind == pulp::view::DesignFrameElement::Kind::knob) {
        element.kind = pulp::view::DesignFrameElement::Kind::custom;
        element.factory_id = "nodal.sprite_knob";
      }
      // Controls declared inside the RML `page_1_main` image are relative to
      // that image (60,60) rather than the root document. The few performance
      // controls below the image are already root-relative. Preserve the
      // source hierarchy instead of baking an unexplained visual offset.
      const bool nested_main_panel = !nodal_is_footer_control(placed.id);
      const float source_x = placed.x + (nested_main_panel ? 60.0f : 0.0f);
      const bool lfo2_destination = std::string_view(placed.id) == "lfo2_dest";
      const float source_y = placed.y + (nested_main_panel ? 60.0f : 0.0f) +
                             (lfo2_destination ? 267.0f : 0.0f);
      element.x = source_x * kNodalUiScale;
      element.y = source_y * kNodalUiScale;
      element.w = placed.w * kNodalUiScale;
      element.h = placed.h * kNodalUiScale;
      element.cx = element.x + element.w * 0.5f;
      element.cy = element.y + element.h * 0.5f;
      element.hit_radius = std::min(element.w, element.h) * 0.5f;
      element.bg_color = "#39414d";
      element.options = split_options(spec.options_csv);
      if (element.factory_id == "nodal.sprite_choice" && element.options.size() > 1) {
        // Stacked source buttons are 37dp apart but each has a 70dp hit box.
        // Keep one overlay for the shared parameter while covering the full
        // authored stack so every LED row can receive a click.
        const std::size_t visible_options =
            std::string_view(placed.id) == "auto" ? 1
            : lfo2_destination ? 5
            : std::string_view(placed.id) == "mod_env_dest" ? 3
            : element.options.size();
        const float final_row_offset =
            std::string_view(placed.id) == "filter_keytrack" ? 2.0f
            : (std::string_view(placed.id) == "octave_shift" ||
               std::string_view(placed.id) == "modwheel_dest") ? 1.0f : 0.0f;
        element.h = (70.0f + 37.0f * static_cast<float>(visible_options - 1)) *
                        kNodalUiScale + final_row_offset * kNodalUiScale;
      }
      element.param_key = spec.id;
      element.placeholder = spec.label;
      if (element.kind == pulp::view::DesignFrameElement::Kind::custom)
      {
        if (element.factory_id == "nodal.sprite_knob") {
          element.custom_props = spec.id;
          const float minimum = spec.single_param >= 0 ? static_cast<float>(spec.value_min) : 0.0f;
          const float maximum = spec.single_param >= 0 ? static_cast<float>(spec.value_max) : 127.0f;
          element.value = maximum > minimum
                              ? std::clamp((spec.default_value - minimum) / (maximum - minimum), 0.0f, 1.0f)
                              : 0.0f;
        } else {
          const int option_count = std::max(1, static_cast<int>(element.options.size()));
          element.custom_props = std::to_string(option_count) + ":" + spec.id;
          const float maximum = static_cast<float>(option_count - 1);
          element.value = maximum > 0.0f
                              ? std::clamp(spec.default_value / maximum, 0.0f, 1.0f)
                              : 0.0f;
        }
      }
      elements.push_back(std::move(element));
    }

    // PerfUnisonDetune is authored in the root footer (alongside Unison), not
    // inside a page panel. Keep it on every page with the same host route as
    // the performance manifest entry.
    pulp::view::DesignFrameElement detune;
    detune.kind = pulp::view::DesignFrameElement::Kind::custom;
    detune.factory_id = "nodal.detune_knob";
    detune.x = 892.0f * kNodalUiScale;
    detune.y = 960.0f * kNodalUiScale;
    detune.w = 113.0f * kNodalUiScale;
    detune.h = 113.0f * kNodalUiScale;
    detune.cx = detune.x + detune.w * 0.5f;
    detune.cy = detune.y + detune.h * 0.5f;
    detune.hit_radius = std::min(detune.w, detune.h) * 0.5f;
    detune.param_key = "perf_unison_detune";
    detune.placeholder = "Unison Detune";
    detune.value = 0.0f;
    elements.push_back(std::move(detune));

    // O2Pitch_LED is a derived source indicator. Bind it to osc2_pitch so
    // host automation and the octave click share one parameter surface.
    pulp::view::DesignFrameElement osc2_octave_led;
    osc2_octave_led.kind = pulp::view::DesignFrameElement::Kind::custom;
    osc2_octave_led.factory_id = "nodal.osc2_octave_led";
    osc2_octave_led.x = (60.0f + 942.0f) * kNodalUiScale;
    osc2_octave_led.y = (60.0f + 27.0f) * kNodalUiScale;
    osc2_octave_led.w = 70.0f * kNodalUiScale;
    osc2_octave_led.h = 70.0f * kNodalUiScale;
    osc2_octave_led.cx = osc2_octave_led.x + osc2_octave_led.w * 0.5f;
    osc2_octave_led.cy = osc2_octave_led.y + osc2_octave_led.h * 0.5f;
    osc2_octave_led.hit_radius = std::min(osc2_octave_led.w, osc2_octave_led.h) * 0.5f;
    osc2_octave_led.param_key = "osc2_pitch";
    osc2_octave_led.placeholder = "Osc 2 Octave";
    osc2_octave_led.value = 72.0f / 127.0f;
    elements.push_back(std::move(osc2_octave_led));

    // Root-level source buttons whose artwork is part of the baked skin. Keep
    // their native LED hit regions explicit so the authored arrows, VM map,
    // Hold/ARP, and load-mode labels remain visible underneath.
    const auto add_main_button = [&](const char* id, float x, float y,
                                     float w = 70.0f, float h = 70.0f) {
      pulp::view::DesignFrameElement button;
      button.kind = pulp::view::DesignFrameElement::Kind::custom;
      button.factory_id = std::string_view(id) == "store" ? "nodal.store_button" :
                          (std::string_view(id) == "preset_previous" ||
                           std::string_view(id) == "preset_next")
                              ? "nodal.preset_button"
                              : "nodal.main_button";
      button.x = x * kNodalUiScale;
      button.y = y * kNodalUiScale;
      button.w = w * kNodalUiScale;
      button.h = h * kNodalUiScale;
      button.cx = button.x + button.w * 0.5f;
      button.cy = button.y + button.h * 0.5f;
      button.hit_radius = std::min(button.w, button.h) * 0.5f;
      if (std::string_view(id) == "arp_hold" || std::string_view(id) == "vm_map" ||
          std::string_view(id) == "ring_mod")
        button.value = 0.0f;
      // These two buttons have no synth parameter in the core-only proof.
      // Binding their action IDs as parameters let unrelated defaults light
      // them on startup; their event/toggle behavior is owned by this view.
      if (std::string_view(id) == "arp_hold" || std::string_view(id) == "vm_map")
        button.param_key.clear();
      else
        button.param_key = std::string_view(id) == "arp_enabled" ? "lfo2_dest" : id;
      button.custom_props = id;
      elements.push_back(std::move(button));
    };
    // ArpHold lives inside the nested ARP image; ArpEnabled is a root-level
    // sibling below that image. Keep their overlays on the authored dots.
    add_main_button("arp_hold", 60.0f + 324.0f, 60.0f + 267.0f + 45.0f);
    // ArpEnabled is authored inside the 60dp main content inset, like the
    // other controls in the nested panel. Keep the overlay on its actual dot.
    add_main_button("arp_enabled", 60.0f + 485.0f, 60.0f + 254.0f);
    // Ring Mod is a source button packed into the same CC35 byte as Sync.
    // Keep its separate hit/LED overlay without introducing a new manifest
    // parameter (which would renumber the existing public StateStore IDs).
    add_main_button("ring_mod", 60.0f + 888.0f, 60.0f + 565.0f);
    add_main_button("vm_map", 41.0f, 1071.0f);
    add_main_button("preset_next", 225.0f, 910.0f, 99.0f, 47.0f);
    add_main_button("preset_previous", 225.0f, 957.0f, 99.0f, 47.0f);
    add_main_button("load_program", 1391.0f, 938.0f);
    add_main_button("load_performance", 1391.0f, 975.0f);
    add_main_button("store", 560.0f, 1065.0f, 99.0f, 47.0f);

    // Footer labels are authored as RML text over the background. Keep the
    // proof honest about its embedded ROM and expose the same version/ROM
    // values the original footer shows.
    const auto add_status = [&](const char* text, float x, float y, float w) {
      pulp::view::DesignFrameElement label;
      label.kind = pulp::view::DesignFrameElement::Kind::custom;
      label.factory_id = "nodal.status_label";
      label.x = x * kNodalUiScale;
      label.y = y * kNodalUiScale;
      label.w = w * kNodalUiScale;
      label.h = 32.0f * kNodalUiScale;
      label.cx = label.x + label.w * 0.5f;
      label.cy = label.y + label.h * 0.5f;
      label.custom_props = text;
      elements.push_back(std::move(label));
    };
    add_status(kNodalProductVersion, 725.0f, 1155.0f, 200.0f);
    pulp::view::DesignFrameElement rom_selector;
    rom_selector.kind = pulp::view::DesignFrameElement::Kind::custom;
    rom_selector.factory_id = "nodal.rom_selector";
    rom_selector.x = 995.0f * kNodalUiScale;
    rom_selector.y = 1154.0f * kNodalUiScale;
    rom_selector.w = 400.0f * kNodalUiScale;
    rom_selector.h = 32.0f * kNodalUiScale;
    rom_selector.cx = rom_selector.x + rom_selector.w * 0.5f;
    rom_selector.cy = rom_selector.y + rom_selector.h * 0.5f;
    elements.push_back(std::move(rom_selector));
    pulp::view::DesignFrameElement patch_name;
    patch_name.kind = pulp::view::DesignFrameElement::Kind::custom;
    patch_name.factory_id = "nodal.patch_name_label";
    patch_name.x = 380.0f * kNodalUiScale;
    patch_name.y = 925.0f * kNodalUiScale;
    patch_name.w = 150.0f * kNodalUiScale;
    patch_name.h = 62.0f * kNodalUiScale;
    patch_name.cx = patch_name.x + patch_name.w * 0.5f;
    patch_name.cy = patch_name.y + patch_name.h * 0.5f;
    elements.push_back(std::move(patch_name));

    // Main RML range inputs omitted by the first native overlay pass. These
    // route to the same eight-value host parameters as the performance page.
    const auto add_main_sync = [&](const char* id, float x, float y) {
      pulp::view::DesignFrameElement slider;
      slider.kind = pulp::view::DesignFrameElement::Kind::custom;
      slider.factory_id = "nodal.main_sync_slider";
      slider.x = x * kNodalUiScale;
      slider.y = y * kNodalUiScale;
      slider.w = 140.0f * kNodalUiScale;
      slider.h = 40.0f * kNodalUiScale;
      slider.cx = slider.x + slider.w * 0.5f;
      slider.cy = slider.y + slider.h * 0.5f;
      slider.hit_radius = std::min(slider.w, slider.h) * 0.5f;
      slider.param_key = id;
      slider.custom_props = "8";
      slider.value = 0.0f;
      elements.push_back(std::move(slider));
    };
    add_main_sync("perf_lfo1_sync_a", 560.0f, 62.0f);
    add_main_sync("perf_lfo2_sync_a", 412.0f, 329.0f);

    for (const auto& placed : performance_panel) {
      const auto it = std::find_if(
          kNodalPerformanceManifest.begin(), kNodalPerformanceManifest.end(),
          [&](const auto& spec) { return std::string_view(spec.id) == placed.id; });
      if (it == kNodalPerformanceManifest.end())
        continue;
      const auto& spec = *it;
      pulp::view::DesignFrameElement element;
      element.kind = pulp::view::DesignFrameElement::Kind::custom;
      element.factory_id = std::string_view(spec.kind) == "toggle"
                               ? "nodal.performance_button"
                               : (std::string_view(spec.kind) == "choice"
                                      ? "nodal.performance_choice"
                                      : "nodal.performance_knob");
      element.x = (placed.x + 60.0f) * kNodalUiScale;
      element.y = (placed.y + 60.0f) * kNodalUiScale;
      element.w = placed.w * kNodalUiScale;
      element.h = placed.h * kNodalUiScale;
      element.cx = element.x + element.w * 0.5f;
      element.cy = element.y + element.h * 0.5f;
      element.hit_radius = std::min(element.w, element.h) * 0.5f;
      element.param_key = spec.id;
      element.placeholder = spec.label;
      // Toggle controls need their source ID even though they have no option
      // list; the native factory uses it to reproduce the RML pill hit width.
      element.custom_props = spec.id;
      if (spec.option_count > 0) {
        element.custom_props = std::to_string(spec.option_count) + ";;" +
                               std::to_string(static_cast<int>(spec.min_value)) + ";" +
                               spec.id;
        if (spec.options[0] != '\0')
          element.custom_props = std::to_string(spec.option_count) + ";" +
                                 std::string(spec.options) + ";" +
                                 std::to_string(static_cast<int>(spec.min_value)) + ";" +
                                 spec.id;

      }
      element.value = (spec.max_value > spec.min_value)
                          ? (spec.default_value - spec.min_value) /
                                (spec.max_value - spec.min_value)
                          : 0.0f;
      elements.push_back(std::move(element));
    }

    // The source Performance page exposes real physical MIDI routing controls
    // at these two positions. They intentionally have no host parameter: the
    // overlay owns CoreMIDI enumeration and selected-port lifetime.
    for (const auto& port : {std::pair{"in", 1700.0f}, std::pair{"out", 1700.0f}}) {
      pulp::view::DesignFrameElement element;
      element.kind = pulp::view::DesignFrameElement::Kind::custom;
      element.factory_id = "nodal.midi_port_choice";
      element.custom_props = port.first;
      element.x = (port.second + 60.0f) * kNodalUiScale;
      element.y = (port.first == std::string_view("in") ? 620.0f : 681.0f) * kNodalUiScale;
      element.w = 420.0f * kNodalUiScale;
      element.h = 35.0f * kNodalUiScale;
      elements.push_back(std::move(element));
    }
    auto view = std::make_unique<pulp::view::DesignFrameView>(
        std::move(svg), std::move(elements), 0.0f, 0.0f, 2275.0f, 1197.0f);
    // Test-only foreign-host sweep. DesignFrameView owns the authoritative
    // panel fit and hit-test transform; exercise it directly rather than
    // duplicating coordinates in an AU probe. The environment gate is never
    // enabled by production builds.
    if (NODAL_TEST_ENV("PULP_NODAL_AUTOMATION_SELFTEST")) {
      int attempted = 0;
      int hit = 0;
      for (int i = 0; i < view->element_count(); ++i) {
        pulp::view::Point point{};
        ++attempted;
        if (!view->element_hit_point(i, point)) continue;
        ++hit;
        auto* target = view->hit_test(point);
        if (!target) continue;
        constexpr uint16_t modifiers = 0;
        pulp::view::deliver_mouse_down(*view, target, point, modifiers, 1, true,
                                       pulp::view::MouseButton::left);
        pulp::view::deliver_mouse_drag(*view, target,
                                       {point.x + 20.0f, point.y}, modifiers, 1,
                                       pulp::view::MouseButton::left,
                                       pulp::view::PointerAttributes{});
        pulp::view::deliver_mouse_up(*view, target, point, modifiers, 1,
                                     pulp::view::MouseUpHost{},
                                     pulp::view::MouseButton::left,
                                     pulp::view::PointerAttributes{});
      }
      std::fprintf(stderr, "NODAL_AUTOMATION_SELFTEST attempted=%d hit=%d\n",
                   attempted, hit);
    }
    g_nodal_build_midi_manager = nullptr;
    g_nodal_build_patch_request = nullptr;
    g_nodal_build_actions = nullptr;
    g_nodal_build_vm_map_mode = nullptr;
    g_nodal_build_program_mode = nullptr;
    g_nodal_build_store_context.reset();
    // DesignFrameView keeps user edits local unless its normalized-value
    // channel is explicitly routed to the processor's HostParamSurface.  The
    // custom Nodal controls already emit gesture/value callbacks; enable the
    // host route so AU/VST3 parameter automation and touched-parameter state
    // receive those edits as well as the visual overlay.
    view->route_changes_to_host_params(true);
    view->set_requires_gpu_host(true);
    return view;
#endif
  }

  void prepare(const pulp::format::PrepareContext& context) override {
    join_reboot();
#if NODAL_TEST_HOOKS
    test_block_ = 0;
    // Test hook: start from the routing matrix in this .mmcfg file.
    if (const char* preset = NODAL_TEST_ENV("PULP_NODAL_TEST_ROUTING_MMCFG"); preset && *preset) {
      std::ifstream file(preset);
      (void)routing_.from_text(std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()});
    }
#endif
    if (focus_host_predicate_ && !focus_host_registered_) {
      focus_host_listener_ = nodal_focus_host_listener(state(), focus_transport_, focus_bindings_,
          focus_host_predicate_, [context = store_context_] {
            return context->selection.part.load(std::memory_order_acquire);
          });
      // A host write to a host parameter the editor owns updates that editor
      // parameter on the host's own thread, so an edit made while no audio
      // renders is what a Store or a state save captures. The callback's
      // host-surface scan then finds the two already equal.
      host_forward_listener_ = state().add_listener(
          [&store = state(), context = store_context_, predicate = focus_host_predicate_](
              pulp::state::ParamID id, float value) {
            if (id < NodalStoreRevisionLedger::kSlots || !predicate || !predicate()) return;
            const auto k = nodal_host_parameter_index(id);
            if (!k) return;
            forward_host_write_to_editor(store, *k, value,
                                         context->selection.part.load(std::memory_order_acquire));
          },
          pulp::state::ListenerThread::Audio, pulp::state::ListenerRestoreBehavior::Silent);
      focus_host_registered_ = true;
    }

    // Production RmlUi uses the source patch-manager template directly; load
    // the catalog here because the fallback native browser is not constructed
    // on that path. The scan reads every preset file (~10 ms) and needs nothing
    // from this instance, so it runs beside the emulator boot below, which
    // blocks this thread for ~0.5 s, instead of before it. The catalog is
    // loaded whenever prepare() returns, as before: the scan is joined right
    // after the device boots and on every earlier return.
    NodalBackgroundLoad preset_scan(nodal_load_presets_once);
    store_context_->service->set_available(false);
    store_context_->generation.fetch_add(1);
    reset_rml_midi_queue();
    if (bridge_) release();
    if (bridge_) return; // A timed-out drain retains ownership; do not replace it.
    store_context_->selection.clear();
    reset_admission_state();
    g_nodal_arp_hold_mask.store(0, std::memory_order_release);
    g_nodal_arp_hold_feedback_generation.store(0, std::memory_order_release);
    g_nodal_rom_status.store(0, std::memory_order_release);
    set_nodal_rom_display_name({});
    request_nodal_status_repaint();
    const auto rom_path = nodal_rom_path();
    const auto display_name = rom_path.empty()
                                  ? std::string{}
                                  : std::filesystem::path(rom_path).filename().string();
    set_nodal_rom_display_name(display_name);
    const char* path = rom_path.empty() ? nullptr : rom_path.c_str();
    if (!path)
      return;
    // Gearmulator's diagnostic logger writes to the console from the emulated
    // processing path. Keep that I/O out of the native proof's worker; the
    // hybrid integration retains its own logging policy.
    Logging::setLogFunc([](const std::string&) {});
    std::ifstream input(path, std::ios::binary);
    std::vector<uint8_t> rom{std::istreambuf_iterator<char>(input),
                             std::istreambuf_iterator<char>()};
    if (rom.size() != 524288) {
      g_nodal_rom_status.store(1, std::memory_order_release);
      store_context_->service->set_available(false);
      request_nodal_status_repaint();
      return;
    }
    synthLib::DeviceCreateParams params;
    params.preferredSamplerate = n2x::g_samplerate;
    params.hostSamplerate = static_cast<float>(context.sample_rate);
    params.romName = path;
    params.romData = std::move(rom);
    device_params_ = params;  // copied before the move: reboot builds the same device
    auto device = std::make_unique<n2x::Device>(params);
    preset_scan.join();
    if (!device || !device->isValid()) {
      g_nodal_rom_status.store(1, std::memory_order_release);
      store_context_->service->set_available(false);
      request_nodal_status_repaint();
      return;
    }
    g_nodal_rom_status.store(2, std::memory_order_release);
    request_nodal_status_repaint();
    // The source framework editor serializes the front-panel MasterVolume knob as
    // a standalone SysEx message. Seed the same default (255) before the
    // first host snapshot so save/restore includes the knob state even when
    // no UI event has occurred yet.
    const auto master_knob = n2x::State::createKnobSysex(
        n2x::KnobType::MasterVol, static_cast<uint8_t>(255));
    device->setState(std::vector<uint8_t>(master_knob.begin(), master_knob.end()),
                     synthLib::StateTypeGlobal);
    last_values_.fill(-std::numeric_limits<float>::infinity());
    last_performance_values_.fill(-std::numeric_limits<float>::infinity());
    last_ring_mod_ = -std::numeric_limits<float>::infinity();
    last_slot_active_.fill(-std::numeric_limits<float>::infinity());
    last_selected_part_ = 0xff;
    last_master_volume_ = -std::numeric_limits<float>::infinity();
    last_host_values_.fill(std::numeric_limits<float>::quiet_NaN());
    ++lifecycle_generation_;
    publication_state_.reset(lifecycle_generation_);
    if (!retained_dsp_.empty()) {
      device->setState(retained_dsp_, synthLib::StateTypeGlobal);
      std::vector<uint8_t> check;
      if (!device->getState(check, synthLib::StateTypeGlobal) || check != retained_dsp_)
        return; // Keep retained bytes and pending identities for a later retry.
    }
    hydrate_initial_device_state(*device);
    control_events_.reserve(kNodalUiManifest.size() +
                            NodalPanicScheduler::max_events_per_block(
                                static_cast<uint32_t>(std::max(0, context.max_buffer_size))));
    // Host-surface writes add explicit-part controls for every part and
    // direct multi writes; reserve for all of them so the callback never
    // allocates.
    performance_events_.reserve(kNodalPerformanceManifest.size() + 5 + kNodalHostSurface.size());
    part_control_events_.reserve(kNodalHostSurface.size());
    patch_events_.reserve(8);
    store_revisions_.reserve(256);
    if (!std::isfinite(context.sample_rate) || context.sample_rate <= 0.0)
      return;
    // Gearmulator's front-panel firmware needs roughly 200 ms of emulated
    // time between Panic and Arp Hold. Keep a bounded host-time barrier so
    // two momentary actions cannot be consumed in one firmware transaction.
    momentary_cooldown_host_frames_ = static_cast<std::size_t>(std::ceil(
        context.sample_rate * 0.300));
    pull_rate_.reset();
    output_gain_.prepare(context.sample_rate);
    max_block_frames_ = static_cast<uint32_t>(std::max(0, context.max_buffer_size));
    bridge_ = std::make_unique<NodalWorkerBridge>(
        std::move(device), static_cast<std::size_t>(std::max(0, context.max_buffer_size)),
        context.sample_rate, physical_midi_, store_context_, lifecycle_generation_,
        &workgroup_publication_, resampler_mode(),
        latency_blocks_.load(std::memory_order_acquire) * max_block_frames_);
    bridge_->set_routing(&routing_);
#if defined(NODAL_PATCH_MANAGER)
    bridge_->set_midi_router(program_change_routing_.get());
#endif
    reconcile_store_capture(true);
    store_context_->service->set_available(true);
#if defined(NODAL_PULP_RMLUI_PRODUCTION)
    // Keep the RmlUi compatibility layer in the selected edit buffer before
    // the browser has been visited. Read the host-facing selector first: AU
    // validation and host automation may set B/C/D before initialize(), and
    // forcing Part A here would silently discard that parameter value.
    constexpr auto selected_part_id = static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size());
    const auto initial_part = static_cast<uint8_t>(std::clamp(
        std::lround(state().get_value(selected_part_id)), 0l, 3l));
    (void)rml_select_part(initial_part);
#endif
  }

  void release() override {
    join_reboot();
    store_context_->service->set_available(false);
    if (bridge_) {
      const auto captured = bridge_->capture_lifecycle();
      if (!captured) {
        // Keep the worker and all pending submissions alive. A failed capture
        // never licenses destruction or replacement by an older snapshot.
        lifecycle_capture_failed_ = true;
        return;
      }
      retained_dsp_ = captured->dsp;
      bootstrap_state_.clear();
      constexpr auto part_id = 100+kNodalUiManifest.size()+kNodalPerformanceManifest.size();
      const auto selected = store_context_->selection.part.load(std::memory_order_acquire);
      for (pulp::state::ParamID id=100; id<NodalAppliedState::capacity; ++id) {
        const unsigned domain = (id < 100+kNodalUiManifest.size() || id==part_id+2)
            ? selected : NodalAppliedState::global;
        auto token = captured->applied.current(state(),id,domain,captured->generation);
        if (!token) token = publication_state_.current(state(),id,domain,captured->generation);
        if (token) bootstrap_state_.retain(*token);
      }
      lifecycle_generation_ = captured->generation;
      bridge_.reset();
      lifecycle_capture_failed_ = false;
    }
    store_context_->generation.fetch_add(1);
    reset_rml_midi_queue();
    reset_admission_state();
  }

  std::vector<uint8_t> serialize_plugin_state() const override {
    const auto dsp = bridge_ ? bridge_->get_state() : retained_dsp_;
    const auto [input, output] = physical_midi_.selected_ids();
    const auto skin = nodal_encode_skin_state(rml_skin_variables()->snapshot());
    if (!skin) return {};
    std::vector<uint8_t> patch_manager_state;
#if defined(NODAL_PATCH_MANAGER)
    // the selected patch of every part, as upstream's PMST chunk holds it
    if (patch_manager_) patch_manager_->getPerInstanceConfig(patch_manager_state);
#endif
    const auto links = nodal_encode_region_links(store_context_->regions);
    // The mappings and sources, only when they are not the defaults, so a state of an
    // instance that never used MIDI Learn is what it was before.
    std::vector<uint8_t> learn_state;
    if (const auto preset = learn_.preset();
        !preset.mappings.empty() || learn_.input_sources() != kNodalLearnDefaultSources)
      learn_state = nodal_learn_encode_state(preset, learn_.input_sources());
    // RSMP is always written (as the original does), so a state without it
    // can only be older than the setting.
    const auto routing = routing_.bytes();
    const auto engine = nodal_encode_engine_state(resampler_mode(), output_gain_.target_linear(), 1.0f,
                                                  routing);
    const auto encoded = nodal_encode_midi_state(dsp, input, output, *skin, patch_manager_state,
                                                 links, learn_state, engine);
    return encoded ? *encoded : std::vector<uint8_t>{};
  }

  bool deserialize_plugin_state(std::span<const uint8_t> bytes) override {
    if (bytes.empty()) {
      n2x::State defaults(nullptr, nullptr);
      defaults.setState(n2x::State::createKnobSysex(n2x::KnobType::MasterVol, 255));
      std::vector<uint8_t> reset;
      if (!defaults.getState(reset)) return false;
      return deserialize_plugin_state(reset);
    }
    const auto decoded = nodal_decode_midi_state(bytes);
    if (decoded.error != NodalMidiStateError::None) return false;
    const auto skin = nodal_decode_skin_state(decoded.skinvars);
    if (!skin || !nodal_valid_lifecycle_state(decoded.dsp)) return false;
    reset_admission_state();
    store_context_->service->set_available(false);
    store_context_->generation.fetch_add(1);
    if (bridge_ && !bridge_->set_state(decoded.dsp)) {
      store_context_->service->set_available(true);
      return false;
    }
    retained_dsp_.assign(decoded.dsp.begin(), decoded.dsp.end());
    bootstrap_state_.clear(); // Host-restored StateStore values remain explicit intent.
    lifecycle_generation_ = bridge_ ? bridge_->current_generation() : lifecycle_generation_+1;
    publication_state_.reset(lifecycle_generation_);
    // Upstream registers a SKNV chunk callback; an absent chunk preserves
    // existing variables (including legacy raw DSP state).
    if (!decoded.skinvars.empty())
      (void)rml_skin_variables()->restore_instance(*skin);
#if defined(NODAL_PATCH_MANAGER)
    if (patch_manager_ && !decoded.patch_manager.empty())
      patch_manager_->setPerInstanceConfig({decoded.patch_manager.begin(), decoded.patch_manager.end()});
#endif
    // A state carries its own resampler mode; one that predates RSMP leaves
    // the instance on its configured default.
    if (!decoded.engine.empty())
      if (const auto engine = nodal_decode_engine_state(decoded.engine)) {
        if (engine->resampler_mode) apply_resampler_mode(*engine->resampler_mode);
        if (engine->output_gain) output_gain_.restore_linear(*engine->output_gain);
        if (engine->routing) (void)routing_.set_bytes(*engine->routing);
      }
    // A state without links leaves the current ones as they are.
    if (!decoded.links.empty()) nodal_restore_region_links(store_context_->regions, decoded.links);
    // So does one without MIDI Learn; the mappings of the default file stay.
    if (!decoded.learn.empty())
      if (auto learned = nodal_learn_decode_state(decoded.learn.data(), decoded.learn.size()))
        learn_.set_state(std::move(learned->preset), learned->sources);
    // Legacy blobs contain no port preferences and preserve the current
    // routing. Valid versioned states reopen saved IDs; an unavailable device
    // leaves none selected and exposes its error through the cached UI seam.
    if (!decoded.legacy) {
      physical_midi_.select(NodalMidiDirection::Input, decoded.input);
      physical_midi_.select(NodalMidiDirection::Output, decoded.output);
    }
    store_context_->selection.clear();
    reconcile_store_capture(true);
    store_context_->service->set_available(true);
    // Force the next audio block to re-emit every semantic control after a
    // host restore. StateStore and the emulator blob are separate layers; the
    // sentinel avoids retaining a pre-restore comparison cache.
    last_values_.fill(-std::numeric_limits<float>::infinity());
    last_performance_values_.fill(-std::numeric_limits<float>::infinity());
    last_ring_mod_ = -std::numeric_limits<float>::infinity();
    last_slot_active_.fill(-std::numeric_limits<float>::infinity());
    last_selected_part_ = 0xff;
    last_master_volume_ = -std::numeric_limits<float>::infinity();
    last_host_values_.fill(std::numeric_limits<float>::quiet_NaN());
    adopt_clamped_restore_caches(decoded.dsp);
    feedback_watermarks_.reset();
    return true;
  }

  std::optional<NodalProductModelSnapshot> rml_snapshot() const override {
    if (!bridge_) return std::nullopt;
    const auto part = store_context_->selection.part.load(std::memory_order_acquire);
    auto selection = store_context_->selection.capture(part);
    return nodal_product_model_snapshot(bridge_->get_state(), part, selection.value);
  }

  void set_focus_host_predicate(bool (*predicate)() noexcept) { focus_host_predicate_ = predicate; }
  uint64_t rml_focus_begin() override { return focus_transport_->begin(); }
  void rml_focus_end() override { focus_transport_->end(); }
  std::optional<NodalFocusActivity> rml_poll_focus_activity() override { return focus_transport_->queue.pop(); }
  uint64_t rml_focus_dropped() const override { return focus_transport_->queue.dropped(); }

  NodalRmlDisplayState rml_display_state() const override {
    NodalRmlDisplayState display;
    {
      std::lock_guard lock(store_context_->patch_name_mutex);
      display.patch_name = store_context_->active_patch_name;
      // Before any browser activation the source LCD shows the part's own
      // default name (edit buffer "e.00"), never the "---" placeholder.
      // Each part's edit-buffer single carries its part number as its program,
      // so the default name follows the selected part: e.00 .. e.03.
      if (display.patch_name.empty())
        display.patch_name = nodal_default_patch_name(true, true, 0, rml_selected_part());
    }
    if (g_nodal_rom_status.load(std::memory_order_acquire) == 2)
      display.rom_name = nodal_rom_display_name();
    display.version = NODAL_PRODUCT_VERSION;
    return display;
  }

  NodalMidiPorts rml_midi_ports(NodalMidiDirection direction, bool refresh) override {
    return physical_midi_.snapshot(direction, refresh);
  }
  bool rml_select_midi_port(NodalMidiDirection direction, std::string_view id) override {
    return physical_midi_.select(direction, id);
  }

  // NodalSettingsEngine: what the Settings pages drive (the original's
  // SettingsMidi and SettingsDspAudio). UI thread.
  bool supports(NodalSettingsControl control) const override {
    switch (control) {
      case NodalSettingsControl::LatencyBlocks:
      case NodalSettingsControl::OutputGain:
      case NodalSettingsControl::ResamplerMode:
      case NodalSettingsControl::PanicAllNotesOff:
      case NodalSettingsControl::PanicNoteOffEveryNote:
      case NodalSettingsControl::MidiRoutingMatrix:
        return true;
      // Off before the first prepare and while a reboot is running.
      case NodalSettingsControl::RebootDevice:
        return device_params_.has_value() && !reboot_busy_.load(std::memory_order_acquire);
      default:
        return false;
    }
  }

  // The original's MIDI routing matrix page: cells, and the whole matrix as
  // the original's .mmcfg text (presets are files the page reads/writes).
  bool routing_enabled(NodalMidiSource from, NodalMidiSource to, NodalMidiEventType type) const override {
    return routing_.enabled(nodal_matrix_source(from), nodal_matrix_source(to), nodal_matrix_type(type));
  }
  void set_routing_enabled(NodalMidiSource from, NodalMidiSource to, NodalMidiEventType type,
                           bool on) override {
    routing_.set_enabled(nodal_matrix_source(from), nodal_matrix_source(to), nodal_matrix_type(type), on);
  }
  std::string routing_matrix_text() const override { return routing_.to_text(); }
  bool set_routing_matrix_text(const std::string& text) override { return routing_.from_text(text); }

  // The original's MIDI Settings panic buttons.
  void panic_all_notes_off() override { panic_.request_all_notes_off(); }
  void panic_note_off_every_note() override { panic_.request_note_off_every_note(); }

  // The original's "Reboot Device": a fresh emulator with this instance's
  // device state, built off the audio and UI threads; the worker switches to
  // it between blocks. Ignored while a reboot is already running or before
  // the first prepare.
  void reboot_device() override {
    if (!bridge_ || !device_params_ || reboot_busy_.exchange(true)) return;
    if (reboot_thread_.joinable()) reboot_thread_.join();
    reboot_thread_ = std::thread([this, params = *device_params_] () mutable {
      auto device = std::make_unique<n2x::Device>(params);
      if (device && device->isValid() && bridge_) bridge_->replace_device(std::move(device));
      reboot_count_.fetch_add(1, std::memory_order_release);
      reboot_busy_.store(false, std::memory_order_release);
    });
  }

#if NODAL_TEST_HOOKS
  // Test hook PULP_NODAL_TEST_ENGINE_ACTIONS="panic-all@100,panic-every@100,
  // reboot@200": press the Settings actions at those block indices of the
  // current render (counted from prepare). Test-hook builds only; it calls
  // the same entry points the page uses (reboot spawns its thread from the
  // audio thread, which only a test may do).
  void run_test_engine_actions() {
    if (!test_actions_parsed_) {
      test_actions_parsed_ = true;
      if (const char* spec = NODAL_TEST_ENV("PULP_NODAL_TEST_ENGINE_ACTIONS"); spec && *spec) {
        std::string text(spec);
        std::size_t start = 0;
        while (start < text.size() && test_action_count_ < test_actions_.size()) {
          const auto comma = text.find(',', start);
          const auto item = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
          const auto at = item.find('@');
          if (at != std::string::npos)
            test_actions_[test_action_count_++] = {item.substr(0, at), std::strtoull(item.c_str() + at + 1, nullptr, 10)};
          if (comma == std::string::npos) break;
          start = comma + 1;
        }
      }
    }
    for (std::size_t i = 0; i < test_action_count_; ++i) {
      if (test_actions_[i].second != test_block_) continue;
      const auto& name = test_actions_[i].first;
      if (name == "panic-all") panic_all_notes_off();
      else if (name == "panic-every") panic_note_off_every_note();
      else if (name == "reboot") {
        // The Settings page greys the button out while a reboot runs.
        const bool before = supports(NodalSettingsControl::RebootDevice);
        reboot_device();
        const bool during = supports(NodalSettingsControl::RebootDevice);
        std::printf("NODAL_TEST_REBOOT supported_before=%d supported_during=%d\n", before, during);
        std::fflush(stdout);
      }
    }
    ++test_block_;
  }
#endif

  // A reboot thread uses bridge_; finish it before the bridge can go away.
  void join_reboot() {
    if (reboot_thread_.joinable()) reboot_thread_.join();
  }

  // The original's Settings "Latency" buttons: 0/1/2/4/8 blocks. Like the
  // original, every change is also the new default (config "latencyBlocks").
  // The reported latency changes with it; the adapter notifies the host.
  uint32_t latency_blocks() const override { return latency_blocks_.load(std::memory_order_acquire); }
  bool set_latency_blocks(uint32_t blocks) override {
    if (!nodal_valid_latency_blocks(blocks)) return false;
    latency_blocks_.store(blocks, std::memory_order_release);
    if (bridge_) bridge_->set_block_latency_samples(blocks * max_block_frames_);
    (void)nodal_store_latency_blocks_default(blocks);
    return true;
  }

  // The original's Output Gain slider: -24..+24 dB as a linear factor, per
  // instance (GAIN state chunk). Ramped in the audio path; a value outside
  // the slider's range is ignored.
  float output_gain() const override { return output_gain_.target_linear(); }
  void set_output_gain(float gain) override {
    if (!(gain > 0.0f)) return;
    const float db = 20.0f * std::log10(gain);
    if (db < NodalOutputGain::kMinDb - 0.001f || db > NodalOutputGain::kMaxDb + 0.001f) return;
    output_gain_.set_target_db(db);
  }

  // The original's SettingsDspAudio: a click switches this instance and makes
  // the mode the default for new ones. A state load uses apply_resampler_mode,
  // which never touches the default.
  NodalResamplerMode resampler_mode() const noexcept override {
    return static_cast<NodalResamplerMode>(resampler_mode_.load(std::memory_order_acquire));
  }
  void set_resampler_mode(NodalResamplerMode mode) override {
    if (!nodal_valid_resampler_mode(static_cast<uint8_t>(mode))) return;
    apply_resampler_mode(mode);
    (void)nodal_store_resampler_mode_default(mode);
  }
  void apply_resampler_mode(NodalResamplerMode mode) noexcept {
    resampler_mode_.store(static_cast<uint8_t>(mode), std::memory_order_release);
    if (bridge_) bridge_->request_resampler_mode(mode);
  }

  bool rml_program_mode() const override {
    return program_mode_.load(std::memory_order_acquire);
  }
  bool rml_vm_map_mode() const override {
    return vm_map_mode_.load(std::memory_order_acquire);
  }

  uint64_t rml_model_generation() const override {
    // Fold the independent authoritative publication domains into one edge.
    // NodalRmlView performs the inexpensive read every frame and dirties its
    // bound fields only when this value changes.
    uint64_t value = 1469598103934665603ULL;
    const auto mix = [&value](uint64_t input) {
      value ^= input + 0x9e3779b97f4a7c15ULL + (value << 6) + (value >> 2);
    };
    mix(state().state_generation());
    mix(learn_.generation());
    mix(store_context_->generation.load(std::memory_order_acquire));
    mix(store_context_->label_generation.load(std::memory_order_acquire));
    mix(g_nodal_catalog_generation.load(std::memory_order_acquire));
    mix(g_nodal_arp_hold_feedback_generation.load(std::memory_order_acquire));
    mix(g_nodal_rom_status.load(std::memory_order_acquire));
    mix(rml_program_mode());
    mix(rml_vm_map_mode());
    const auto part = store_context_->selection.part.load(std::memory_order_acquire);
    mix(part);
    mix(store_context_->selection.capture(part).generation);
    return value;
  }

  NodalRmlBrowserCatalog rml_browser_catalog() const override {
    nodal_load_presets_once();
    NodalRmlBrowserCatalog catalog;
    catalog.generation = g_nodal_catalog_generation.load(std::memory_order_acquire);
    std::scoped_lock lock(g_nodal_preset_mutex);
    catalog.rows.reserve(g_nodal_presets.size() + 5);
#if !defined(NODAL_PATCH_MANAGER)
    // The catalog browser's own rows for the edit buffers. The original's patch
    // manager has none; with it, only imported presets remain (their ids unchanged).
    static constexpr const char* current_names[] = {
        "Current Edit A", "Current Edit B", "Current Edit C",
        "Current Edit D", "Current Performance"};
    for (uint32_t row = 0; row < 5; ++row) {
      NodalRmlBrowserRow item;
      item.row = row;
      item.name = current_names[row];
      item.datasource = row == 4 ? "Current Performance" : "Current Edit";
      item.categories = row == 4 ? "Performance" : "Program";
      item.tags = item.categories;
      item.performance = row == 4;
      catalog.rows.push_back(std::move(item));
    }
#endif
    for (std::size_t i = 0; i < g_nodal_presets.size(); ++i) {
      const auto& preset = g_nodal_presets[i];
      NodalRmlBrowserRow item;
      item.row = static_cast<uint32_t>(i + 5);
      item.name = preset.name;
      item.datasource = preset.source;
      item.performance = preset.performance;
      const auto join = [](const std::vector<std::string>& values) {
        std::string result;
        for (const auto& value : values) {
          if (!result.empty()) result += ", ";
          result += value;
        }
        return result;
      };
      item.categories = join(preset.categories);
      item.tags = join(preset.tags);
      catalog.rows.push_back(std::move(item));
    }
    return catalog;
  }

  NodalStoreSelectionState::Snapshot rml_selection() const override {
    const auto part = store_context_->selection.part.load(std::memory_order_acquire);
    return store_context_->selection.capture(part);
  }

  uint8_t rml_selected_part() const override {
    return store_context_->selection.part.load(std::memory_order_acquire);
  }

  bool rml_arp_hold_lit() const override {
    return nodal_arp_hold_for_part(
        g_nodal_arp_hold_mask.load(std::memory_order_acquire),
        store_context_->selection.part.load(std::memory_order_acquire));
  }

  uint64_t rml_arp_hold_feedback_generation() const override {
    return g_nodal_arp_hold_feedback_generation.load(std::memory_order_acquire);
  }

  NodalControlAuditSnapshot nodal_control_audit_snapshot() const noexcept override {
    return bridge_ ? bridge_->control_audit_snapshot() : NodalControlAuditSnapshot{};
  }

  bool rml_write_lfo2_dest(int value) override {
    return rml_write_parameter("Lfo2Dest", value);
  }

  bool rml_write_cutoff(int value) override {
    return rml_write_parameter("Cutoff", value);
  }

  bool rml_write_parameter(std::string_view parameter, int value) override {
    return write_named_parameter(parameter, value, true);
  }
  void rml_begin_parameter_gesture(std::string_view parameter) override {
    const auto id = rml_gesture_parameter_id(parameter);
    if (id) state().begin_gesture(*id);
  }
  void rml_end_parameter_gesture(std::string_view parameter) override {
    const auto id = rml_gesture_parameter_id(parameter);
    if (id) state().end_gesture(*id);
  }
  // Gestures bracket the host-visible parameter the edit lands on (the
  // selected part's, or the performance value), which is what hosts record.
  std::optional<pulp::state::ParamID> rml_gesture_parameter_id(std::string_view parameter) const {
    const auto id = rml_parameter_id(parameter);
    if (!id) return std::nullopt;
    const auto k = host_index_for_editor_parameter(
        *id, store_context_->selection.part.load(std::memory_order_acquire));
    if (k < 0) return id;
    return static_cast<pulp::state::ParamID>(kNodalHostSurface[static_cast<std::size_t>(k)].id);
  }
  bool rml_lua_write_parameter(std::string_view parameter, int value) override {
    return write_named_parameter(parameter, value, false);
  }
  std::optional<pulp::state::ParamID> rml_parameter_id(std::string_view parameter) const {
    // Sensitivity names resolve through the manifest, not the generic
    // attack/decay spelling rewrite below (FilterEnvASens is filter_env_a_sens).
    const auto sens_id = nodal_sens_manifest_id(parameter);
    if (!sens_id.empty()) parameter = sens_id;
    if (parameter == "RingMod" || parameter == "ring_mod")
      return static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2);
    for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i)
      if (std::string_view(kNodalUiManifest[i].id) == parameter)
        return static_cast<pulp::state::ParamID>(100 + i);
    for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i)
      if (std::string_view(kNodalPerformanceManifest[i].id) == parameter)
        return static_cast<pulp::state::ParamID>(100 + kNodalUiManifest.size() + i);
    // Do not match source metadata ordinals against manifest MIDI CC values.
    // They are different namespaces (the source table has 158 ordinals while
    // the imported manifest has 43 CC assignments); doing so silently routed
    // several authored controls to unrelated AU parameters. Keep aliases
    // name-based and fail closed when no exact mapping exists.
    // Complete the source-name alias surface, including the sensitivity and
    // performance controls that do not have entries in nodal_parameter_text.
    std::string id;
    for (std::size_t i = 0; i < parameter.size(); ++i) {
      const char c = parameter[i];
      if (std::isupper(static_cast<unsigned char>(c)) && i != 0 &&
          !(i == 1 && parameter[0] == 'O')) id.push_back('_');
      id.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    for (const auto& [from, to] : {std::pair<std::string_view, std::string_view>{"_a_", "_attack_"},
                                   {"_d_", "_decay_"}, {"_s_", "_sustain_"},
                                   {"_r_", "_release_"}}) {
      const auto pos = id.find(from);
      if (pos != std::string::npos) id.replace(pos, from.size(), to);
    }
    if (id.starts_with("perf_")) {
      const auto perf_id = nodal_performance_parameter_id(parameter);
      if (!perf_id.empty()) id = perf_id;
    }
    // Keep gesture IDs on the same explicit source-name mapping used by
    // write_named_parameter/read_named_parameter.  Canonical snake_case
    // alone is insufficient for names such as O2Pitch and FilterEnvA.
    const auto source_alias = [&](const auto& spec) {
      const auto manifest_id = std::string_view(spec.id);
      return (parameter == "O2Pitch" || parameter == "Osc2Pitch") && manifest_id == "osc2_pitch" ||
             (parameter == "O2PitchFine" || parameter == "Osc2PitchFine") && manifest_id == "osc2_pitch_fine" ||
             (parameter == "O2Waveform" || parameter == "Osc2Waveform") && manifest_id == "osc2_waveform" ||
             (parameter == "O1Waveform" || parameter == "Osc1Waveform") && manifest_id == "osc1_waveform" ||
             (parameter == "Lfo2Dest" && manifest_id == "lfo2_dest") ||
             (parameter == "Lfo1Rate" && manifest_id == "lfo1_rate") ||
             (parameter == "Lfo1Level" && manifest_id == "lfo1_level") ||
             (parameter == "Lfo2Rate" && manifest_id == "lfo2_rate") ||
             (parameter == "ArpRange" && manifest_id == "arp_range") ||
             (parameter == "OctaveShift" && manifest_id == "octave_shift") ||
             (parameter == "FilterEnvA" && manifest_id == "filter_env_attack") ||
             (parameter == "FilterEnvD" && manifest_id == "filter_env_decay") ||
             (parameter == "FilterEnvS" && manifest_id == "filter_env_sustain") ||
             (parameter == "FilterEnvR" && manifest_id == "filter_env_release") ||
             (parameter == "AmpEnvA" && manifest_id == "amp_env_attack") ||
             (parameter == "AmpEnvD" && manifest_id == "amp_env_decay") ||
             (parameter == "AmpEnvS" && manifest_id == "amp_env_sustain") ||
             (parameter == "AmpEnvR" && manifest_id == "amp_env_release") ||
             (parameter == "ModEnvA" && manifest_id == "mod_env_attack") ||
             (parameter == "ModEnvD" && manifest_id == "mod_env_decay") ||
             (parameter == "ModEnvLevel" && manifest_id == "mod_env_level") ||
             (parameter == "Gain" && manifest_id == "output") ||
             (parameter == "PW" && manifest_id == "pulse_width") ||
             (parameter == "O2PitchSens" && manifest_id == "o2_pitch_sens") ||
             (parameter == "O2PitchFineSens" && manifest_id == "o2_pitch_fine_sens") ||
             (parameter == "Portamento" && manifest_id == "portamento") ||
             (parameter == "VoiceMode" && manifest_id == "voice_mode") ||
             (parameter == "Unison" && manifest_id == "unison") ||
             (parameter == "ModWheelDest" && manifest_id == "modwheel_dest") ||
             (parameter == "mix_secondary" && manifest_id == "mix");
    };
    for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i)
      if (source_alias(kNodalUiManifest[i]))
        return static_cast<pulp::state::ParamID>(100 + i);
    for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i)
      if (std::string_view(kNodalUiManifest[i].id) == id)
        return static_cast<pulp::state::ParamID>(100 + i);
    for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i)
      if (std::string_view(kNodalPerformanceManifest[i].id) == id)
        return static_cast<pulp::state::ParamID>(100 + kNodalUiManifest.size() + i);
    return std::nullopt;
  }
  bool write_named_parameter(std::string_view parameter, int value, bool /*visual_mapping*/) {
    if (!bridge_) return false;
    const auto sens_id = nodal_sens_manifest_id(parameter);
    if (!sens_id.empty()) parameter = sens_id;
    // Source MasterVolume is a global hardware-knob SysEx, independent of
    // selected patch admission. The existing audio boundary emits that SysEx.
    if (parameter == "MasterVolume") {
      if (value < 0 || value > 255) return false;
      const auto id = static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 1);
      state().set_value(id, static_cast<float>(value));
      return state().get_value(id) == static_cast<float>(value);
    }
    // RingMod is authored by the source RML but is packed beside Sync in the
    // CC35 byte, so it intentionally lives in the appended host parameter
    // range rather than the imported UI manifest. Keep the source spelling as
    // a first-class alias so the production RmlUi document can toggle it.
    if (parameter == "RingMod" || parameter == "ring_mod") {
      if (value < 0 || value > 1) return false;
      const auto id = static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2);
      const auto ring_before = state().get_value(id);
      state().set_value(id, static_cast<float>(value));
      if (state().get_value(id) != static_cast<float>(value)) return false;
      const auto part = store_context_->selection.part.load(std::memory_order_acquire);
      mirror_editor_write_to_host(id, static_cast<float>(value), part);
      propagate_links(part, host_index_for_editor_parameter(id, part), ring_before,
                      static_cast<float>(value), false);
      focus_bindings_->publish_host(*focus_transport_, id, value, part,
                                    NodalFocusOrigin::Ui);
      return true;
    }
    const auto part = store_context_->selection.part.load(std::memory_order_acquire);
    auto selection = store_context_->selection.capture(part);
    // CurrentBuffer (the built-in/current-edit row) has selection metadata;
    // an explicit deselect closes the edit admission window.
    // A host can automate a parameter immediately after instantiation, before
    // the Browser has supplied a row identity. Admit the selected part's live
    // edit buffer on that first write so direct automation and a first knob
    // gesture have the same behavior as the authored UI.
    if (!selection.value) {
      if (!bridge_ || !rml_select_part(part)) return false;
      selection = store_context_->selection.capture(part);
      if (!selection.value) return false;
    }
    // VM MAP never remaps a parameter here: the document overlays each base
    // knob with its sensitivity knob and NodalRmlVmKnob swaps which one takes
    // input and paints base+offset. Names always address the parameter they say.
    const auto it = std::find_if(
        kNodalUiManifest.begin(), kNodalUiManifest.end(),
        [parameter](const auto& spec) {
          return (parameter == "Lfo2Dest" && std::string_view(spec.id) == "lfo2_dest") ||
                 (parameter == "Cutoff" && std::string_view(spec.id) == "cutoff") ||
                 (parameter == "Osc2Pitch" && std::string_view(spec.id) == "osc2_pitch") ||
                 (parameter == "O2Pitch" && std::string_view(spec.id) == "osc2_pitch") ||
                 (parameter == "Osc1Waveform" && std::string_view(spec.id) == "osc1_waveform") ||
                 (parameter == "O1Waveform" && std::string_view(spec.id) == "osc1_waveform") ||
                 (parameter == "OctaveShift" && std::string_view(spec.id) == "octave_shift") ||
                 (parameter == "ArpRange" && std::string_view(spec.id) == "arp_range") ||
                 (parameter == "FilterEnvA" && std::string_view(spec.id) == "filter_env_attack") ||
                 (parameter == "Lfo1Rate" && std::string_view(spec.id) == "lfo1_rate") ||
                 (parameter == "Lfo1Waveform" && std::string_view(spec.id) == "lfo1_waveform") ||
                 (parameter == "Lfo1Dest" && std::string_view(spec.id) == "lfo1_dest") ||
                 (parameter == "Resonance" && std::string_view(spec.id) == "resonance") ||
                 (parameter == "FilterType" && std::string_view(spec.id) == "filter_type") ||
                 (parameter == "FilterEnvAmount" && std::string_view(spec.id) == "filter_env_amount") ||
                 (parameter == "Sync" && std::string_view(spec.id) == "sync") ||
                 (parameter == "AmpEnvA" && std::string_view(spec.id) == "amp_env_attack") ||
                 (parameter == "AmpEnvD" && std::string_view(spec.id) == "amp_env_decay") ||
                 (parameter == "AmpEnvS" && std::string_view(spec.id) == "amp_env_sustain") ||
                 (parameter == "AmpEnvR" && std::string_view(spec.id) == "amp_env_release") ||
                 (parameter == "FilterEnvD" && std::string_view(spec.id) == "filter_env_decay") ||
                 (parameter == "FilterEnvS" && std::string_view(spec.id) == "filter_env_sustain") ||
                 (parameter == "FilterEnvR" && std::string_view(spec.id) == "filter_env_release") ||
                 (parameter == "ModEnvA" && std::string_view(spec.id) == "mod_env_attack") ||
                 (parameter == "ModEnvD" && std::string_view(spec.id) == "mod_env_decay") ||
                 (parameter == "ModEnvLevel" && std::string_view(spec.id) == "mod_env_level") ||
                 (parameter == "Lfo2Rate" && std::string_view(spec.id) == "lfo2_rate") ||
                 (parameter == "Lfo1Level" && std::string_view(spec.id) == "lfo1_level") ||
                 (parameter == "Osc2Waveform" && std::string_view(spec.id) == "osc2_waveform") ||
                 (parameter == "O2Waveform" && std::string_view(spec.id) == "osc2_waveform") ||
                 (parameter == "Osc2PitchFine" && std::string_view(spec.id) == "osc2_pitch_fine") ||
                 (parameter == "O2PitchFine" && std::string_view(spec.id) == "osc2_pitch_fine") ||
                 (parameter == "FmDepth" && std::string_view(spec.id) == "fm_depth") ||
                 (parameter == "PulseWidth" && std::string_view(spec.id) == "pulse_width") ||
                 (parameter == "Mix" && std::string_view(spec.id) == "mix") ||
                 (parameter == "Gain" && std::string_view(spec.id) == "output") ||
                 (parameter == "FilterKeytrack" && std::string_view(spec.id) == "filter_keytrack") ||
                 (parameter == "FilterVelocity" && std::string_view(spec.id) == "filter_velocity") ||
                 (parameter == "Distortion" && std::string_view(spec.id) == "distortion") ||
                 (parameter == "Auto" && std::string_view(spec.id) == "auto") ||
                 (parameter == "ModEnvDest" && std::string_view(spec.id) == "mod_env_dest") ||
                 (parameter == "Osc2Keytrack" && std::string_view(spec.id) == "osc2_keytrack") ||
                 (parameter == "O2Keytrack" && std::string_view(spec.id) == "osc2_keytrack") ||
                 (parameter == "O2PitchSens" && std::string_view(spec.id) == "o2_pitch_sens") ||
                 (parameter == "O2PitchFineSens" && std::string_view(spec.id) == "o2_pitch_fine_sens") ||
                 (parameter == "PW" && std::string_view(spec.id) == "pulse_width") ||
                 (parameter == "Portamento" && std::string_view(spec.id) == "portamento") ||
                 (parameter == "VoiceMode" && std::string_view(spec.id) == "voice_mode") ||
                 (parameter == "Unison" && std::string_view(spec.id) == "unison") ||
                 (parameter == "ModWheelDest" && std::string_view(spec.id) == "modwheel_dest") ||
                 (std::string_view(spec.id) == parameter && spec.single_param >= 25) ||
                 (parameter == "mix_secondary" && std::string_view(spec.id) == "mix");
        });
    if (it == kNodalUiManifest.end()) {
      const auto perf_id = nodal_performance_parameter_id(parameter);
      const auto perf = std::find_if(
          kNodalPerformanceManifest.begin(), kNodalPerformanceManifest.end(),
          [&parameter, &perf_id](const auto& spec) {
            const auto id = std::string_view(spec.id);
            return id == parameter ||
                   (!perf_id.empty() && id == perf_id) ||
                   (parameter == "PerfUnisonDetune" && id == "perf_unison_detune") ||
                   (parameter == "PerfMasterTune" && id == "perf_master_tune") ||
                   (parameter == "PerfBendRange" && id == "perf_bend_range");
          });
      if (perf == kNodalPerformanceManifest.end()) return false;
      const auto value_min = static_cast<int>(std::lround(perf->min_value));
      const auto value_max = static_cast<int>(std::lround(perf->max_value));
      if (value < value_min || value > value_max) return false;
      const auto id = static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() +
          std::distance(kNodalPerformanceManifest.begin(), perf));
      state().set_value(id, static_cast<float>(value));
      if (state().get_value(id) != static_cast<float>(value)) return false;
      const auto part = store_context_->selection.part.load(std::memory_order_acquire);
      if (static_cast<int>(id - 100 - kNodalUiManifest.size()) == out_mode_ab_index_ ||
          static_cast<int>(id - 100 - kNodalUiManifest.size()) == out_mode_cd_index_) {
        const auto base = 100 + kNodalUiManifest.size();
        const auto ab = static_cast<int>(std::lround(state().get_value(
            static_cast<pulp::state::ParamID>(base + out_mode_ab_index_))));
        const auto cd = static_cast<int>(std::lround(state().get_value(
            static_cast<pulp::state::ParamID>(base + out_mode_cd_index_))));
        mirror_editor_write_to_host(id, static_cast<float>((ab & 0x0f) | ((cd & 0x0f) << 4)), part);
      } else {
        mirror_editor_write_to_host(id, static_cast<float>(value), part);
      }
      focus_bindings_->publish_host(*focus_transport_, id, value, part, NodalFocusOrigin::Ui);
      return true;
    }
    if ((it->single_param >= 25 && (value < -128 || value > 127)) ||
        (parameter == "mix_secondary" && (value < 0 || value > 127)) ||
        (parameter == "Lfo2Dest" && (value < 0 || value > 8)) ||
        (parameter == "Cutoff" && (value < 0 || value > 127)) ||
        (parameter == "Osc2Pitch" && (value < 0 || value > 127)) ||
        (parameter == "Osc1Waveform" && (value < 0 || value > 3)) ||
        (parameter == "O1Waveform" && (value < 0 || value > 3)) ||
        (parameter == "OctaveShift" && (value < 0 || value > 4)) ||
        (parameter == "ArpRange" && (value < 0 || value > 127)) ||
        (parameter == "FilterEnvA" && (value < 0 || value > 127)) ||
        (parameter == "Lfo1Rate" && (value < 0 || value > 127)) ||
        (parameter == "Lfo1Waveform" && (value < 0 || value > 4)) ||
        (parameter == "Lfo1Dest" && (value < 0 || value > 4)) ||
        (parameter == "Resonance" && (value < 0 || value > 127)) ||
        (parameter == "FilterType" && (value < 0 || value > 5)) ||
        (parameter == "FilterEnvAmount" && (value < 0 || value > 127)) ||
        (parameter == "Sync" && (value < 0 || value > 1)) ||
        (parameter == "AmpEnvA" && (value < 0 || value > 127)) ||
        (parameter == "AmpEnvD" && (value < 0 || value > 127)) ||
        (parameter == "AmpEnvS" && (value < 0 || value > 127)) ||
        (parameter == "AmpEnvR" && (value < 0 || value > 127)) ||
        (parameter == "FilterEnvD" && (value < 0 || value > 127)) ||
        (parameter == "FilterEnvS" && (value < 0 || value > 127)) ||
        (parameter == "FilterEnvR" && (value < 0 || value > 127)) ||
        (parameter == "ModEnvA" && (value < 0 || value > 127)) ||
        (parameter == "ModEnvD" && (value < 0 || value > 127)) ||
        (parameter == "ModEnvLevel" && (value < 0 || value > 127)) ||
        (parameter == "Lfo2Rate" && (value < 0 || value > 127)) ||
        (parameter == "Lfo1Level" && (value < 0 || value > 127)) ||
        (parameter == "Osc2Waveform" && (value < 0 || value > 3)) ||
        (parameter == "O2Waveform" && (value < 0 || value > 3)) ||
        (parameter == "Osc2PitchFine" && (value < 0 || value > 127)) ||
        (parameter == "FmDepth" && (value < 0 || value > 127)) ||
        (parameter == "PulseWidth" && (value < 0 || value > 127)) ||
        (parameter == "Mix" && (value < 0 || value > 127)) ||
        (parameter == "Gain" && (value < 0 || value > 127)) ||
        (parameter == "FilterKeytrack" && (value < 0 || value > 3)) ||
        (parameter == "FilterVelocity" && (value < 0 || value > 1)) ||
        (parameter == "Distortion" && (value < 0 || value > 1)) ||
        (parameter == "Auto" && (value < 0 || value > 4)) ||
        (parameter == "ModEnvDest" && (value < 0 || value > 4)) ||
        (parameter == "Osc2Keytrack" && (value < 0 || value > 1)) ||
        (parameter == "O2Keytrack" && (value < 0 || value > 1)) ||
        (parameter == "Portamento" && (value < 0 || value > 127)) ||
        (parameter == "VoiceMode" && (value < 0 || value > 2)) ||
        (parameter == "Unison" && (value < 0 || value > 1)) ||
        (parameter == "ModWheelDest" && (value < 0 || value > 4))) return false;
    const auto id = static_cast<pulp::state::ParamID>(
        100 + std::distance(kNodalUiManifest.begin(), it));
    const auto value_before = state().get_value(id);
    state().set_value(id, static_cast<float>(value));
    // StateStore is the synchronous host-facing authority. The worker/device
    // dump is published on the next audio block and is checked by the caller
    // after that boundary; never claim a device readback before it exists.
    if (state().get_value(id) != static_cast<float>(value)) return false;
    mirror_editor_write_to_host(id, static_cast<float>(value), part);
    propagate_links(part, host_index_for_editor_parameter(id, part), value_before,
                    static_cast<float>(value), false);
    focus_bindings_->publish_host(*focus_transport_, id, value, part, NodalFocusOrigin::Ui);
    store_context_->selection.part.store(part, std::memory_order_release);
    return true;
  }

  std::optional<int> rml_read_parameter(std::string_view parameter) const override {
    return read_named_parameter(parameter, true);
  }
  std::optional<int> rml_read_visual_parameter(std::string_view parameter) const override {
    return read_named_parameter(parameter, true, false);
  }
  std::optional<int> rml_lua_read_parameter(std::string_view parameter) const override {
    return read_named_parameter(parameter, false);
  }
  std::optional<int> read_named_parameter(std::string_view parameter, bool /*visual_mapping*/,
                                          bool require_selection = true) const {
    if (!bridge_) return std::nullopt;
    const auto sens_id = nodal_sens_manifest_id(parameter);
    if (!sens_id.empty()) parameter = sens_id;
    if (parameter == "MasterVolume") {
      const auto id = static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 1);
      return static_cast<int>(std::lround(state().get_value(id)));
    }
    if (parameter == "RingMod" || parameter == "ring_mod") {
      const auto id = static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2);
      const auto value = state().get_value(id);
      return std::isfinite(value)
                 ? std::optional<int>(static_cast<int>(std::lround(value)))
                 : std::nullopt;
    }
    const auto it = std::find_if(
        kNodalUiManifest.begin(), kNodalUiManifest.end(),
        [parameter](const auto& spec) {
          const auto id = std::string_view(spec.id);
          return id == parameter ||
                 (parameter == "Lfo2Dest" && id == "lfo2_dest") ||
                 (parameter == "Cutoff" && id == "cutoff") ||
                 (parameter == "Osc2Pitch" && id == "osc2_pitch") ||
                 (parameter == "O2Pitch" && id == "osc2_pitch") ||
                 (parameter == "Osc1Waveform" && id == "osc1_waveform") ||
                 (parameter == "O1Waveform" && id == "osc1_waveform") ||
                 (parameter == "OctaveShift" && id == "octave_shift") ||
                 (parameter == "ArpRange" && id == "arp_range") ||
                 (parameter == "FilterEnvA" && id == "filter_env_attack") ||
                 (parameter == "Lfo1Rate" && id == "lfo1_rate") ||
                 (parameter == "Lfo1Waveform" && id == "lfo1_waveform") ||
                 (parameter == "Lfo1Dest" && id == "lfo1_dest") ||
                 (parameter == "Resonance" && id == "resonance") ||
                 (parameter == "FilterType" && id == "filter_type") ||
                 (parameter == "FilterEnvAmount" && id == "filter_env_amount") ||
                 (parameter == "Sync" && id == "sync") ||
                 (parameter == "AmpEnvA" && id == "amp_env_attack") ||
                 (parameter == "AmpEnvD" && id == "amp_env_decay") ||
                 (parameter == "AmpEnvS" && id == "amp_env_sustain") ||
                 (parameter == "AmpEnvR" && id == "amp_env_release") ||
                 (parameter == "FilterEnvD" && id == "filter_env_decay") ||
                 (parameter == "FilterEnvS" && id == "filter_env_sustain") ||
                 (parameter == "FilterEnvR" && id == "filter_env_release") ||
                 (parameter == "ModEnvA" && id == "mod_env_attack") ||
                 (parameter == "ModEnvD" && id == "mod_env_decay") ||
                 (parameter == "ModEnvLevel" && id == "mod_env_level") ||
                 (parameter == "Lfo2Rate" && id == "lfo2_rate") ||
                 (parameter == "Lfo1Level" && id == "lfo1_level") ||
                 (parameter == "Osc2Waveform" && id == "osc2_waveform") ||
                 (parameter == "O2Waveform" && id == "osc2_waveform") ||
                 (parameter == "Osc2PitchFine" && id == "osc2_pitch_fine") ||
                 (parameter == "O2PitchFine" && id == "osc2_pitch_fine") ||
                 (parameter == "FmDepth" && id == "fm_depth") ||
                 (parameter == "PulseWidth" && id == "pulse_width") ||
                 (parameter == "Mix" && id == "mix") ||
                 (parameter == "Gain" && id == "output") ||
                 (parameter == "FilterKeytrack" && id == "filter_keytrack") ||
                 (parameter == "FilterVelocity" && id == "filter_velocity") ||
                 (parameter == "Distortion" && id == "distortion") ||
                 (parameter == "Auto" && id == "auto") ||
                 (parameter == "ModEnvDest" && id == "mod_env_dest") ||
                 (parameter == "Osc2Keytrack" && id == "osc2_keytrack") ||
                 (parameter == "O2Keytrack" && id == "osc2_keytrack") ||
                 (parameter == "O2PitchSens" && id == "o2_pitch_sens") ||
                 (parameter == "O2PitchFineSens" && id == "o2_pitch_fine_sens") ||
                 (parameter == "PW" && id == "pulse_width") ||
                 (parameter == "Portamento" && id == "portamento") ||
                 (parameter == "VoiceMode" && id == "voice_mode") ||
                 (parameter == "Unison" && id == "unison") ||
                 (parameter == "ModWheelDest" && id == "modwheel_dest") ||
                 (parameter == "mix_secondary" && id == "mix");
        });
    if (it == kNodalUiManifest.end()) {
      const auto perf_id = nodal_performance_parameter_id(parameter);
      const auto perf = std::find_if(
          kNodalPerformanceManifest.begin(), kNodalPerformanceManifest.end(),
          [&parameter, &perf_id](const auto& spec) {
            const auto id = std::string_view(spec.id);
            return id == parameter ||
                   (!perf_id.empty() && id == perf_id) ||
                   (parameter == "PerfUnisonDetune" && id == "perf_unison_detune") ||
                   (parameter == "PerfMasterTune" && id == "perf_master_tune") ||
                   (parameter == "PerfBendRange" && id == "perf_bend_range");
          });
      if (perf == kNodalPerformanceManifest.end()) return std::nullopt;
      const auto id = static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() +
          std::distance(kNodalPerformanceManifest.begin(), perf));
      const auto value = state().get_value(id);
      return std::isfinite(value)
                 ? std::optional<int>(static_cast<int>(std::lround(value)))
                 : std::nullopt;
    }
    const auto part = store_context_->selection.part.load(std::memory_order_acquire);
    // A deselected browser row closes the edit/readback admission window. Do
    // not expose the last serialized device value to RmlUi controls after
    // deselection; that would leave source-authored selector LEDs stale.
    if (require_selection && !store_context_->selection.capture(part).value)
      return std::nullopt;
    // StateStore is the UI-facing authority during a gesture. The worker
    // publishes the emulated dump asynchronously, so reading only
    // bridge_->get_state() here makes two fast clicks observe the old value
    // and turns an intended on/off pair into two identical writes. Feedback
    // reconciliation updates this value from the device at the next audio
    // boundary, preserving device truth while keeping source controls
    // responsive within the current gesture.
    const auto id = static_cast<pulp::state::ParamID>(
        100 + std::distance(kNodalUiManifest.begin(), it));
    const auto value = state().get_value(id);
    return std::isfinite(value) ? std::optional<int>(static_cast<int>(std::lround(value)))
                                : std::nullopt;
  }

  NodalMenuModel rml_context_menu(std::string_view parameter, double scale_percent) override {
    NodalMenuContext context;
    context.state = &store_context_->regions;
    context.part = rml_selected_part();
    context.scale_percent = scale_percent;
    const auto clipboard_text = pulp::platform::Clipboard::get_text();
    if (clipboard_text) context.clipboard = nodal_clipboard_parse(*clipboard_text);
#if defined(NODAL_PATCH_MANAGER)
    context.has_settings = !settings_window_.expired();
    // The patch entries are offered where the editor has a patch manager.
    if (patch_manager_) {
      context.can_copy_patch = true;
      context.clipboard_has_patch =
          clipboard_text && !patch_manager_->patches_from_text(*clipboard_text).empty();
    }
#endif
    // A control the source binds by element id rather than as a parameter (the
    // master volume) gets the general menu, as there.
    if (parameter.empty() || !nodal_parameter_description(parameter))
      return nodal_general_menu(context);
    // Find similar Patches needs the patch database and the parameter's current value.
#if defined(NODAL_PATCH_MANAGER)
    if (patch_manager_) context.current_value = region_read_part_parameter(context.part, parameter);
#endif
    context.midi_learn_mode = learn_.mode();
    context.has_midi_mapping = !learn_.snapshot()->preset.find_by_param(parameter).empty();
    context.per_part = std::any_of(kNodalHostSurface.begin(), kNodalHostSurface.end(),
                                   [parameter](const auto& spec) {
                                     return spec.part < 4 && spec.source == parameter;
                                   });
    return nodal_parameter_menu(context, parameter);
  }

  // ---- MIDI Learn, editor side (UI thread) ----

  bool rml_midi_learn_mode() const override { return learn_.mode(); }
  void rml_set_midi_learn_mode(bool on) override { learn_.set_mode(on); }

  NodalMidiLearnOverlay rml_midi_learn_overlay(std::string_view parameter) const override {
    using Look = NodalMidiLearnOverlay::Look;
    NodalMidiLearnOverlay overlay;
    if (!learn_.mode() || !learn_ui_.snapshot) return overlay;
    if (learn_ui_.learning && learn_ui_.learning_param == parameter) {
      overlay.look = Look::Listening;
      return overlay;
    }
    overlay.label = nodal_learn_label_for(
        learn_ui_.snapshot->preset, parameter, rml_selected_part(),
        [this](uint8_t part) { return part_midi_channels_[part & 3].load(std::memory_order_acquire); });
    overlay.look = overlay.label.empty() ? Look::Unbound : Look::Bound;
    return overlay;
  }

  void rml_midi_learn_tick() override {
    // a finished gesture joins the mappings, and they are kept for the next session
    if (auto learned = learn_.take_learned()) {
      auto preset = learn_.preset();
      nodal_learn_merge(preset, std::move(*learned), learn_ui_.clicked_part);
      learn_.set_preset(std::move(preset));
      save_default_midi_learn();
    }
    const auto generation = learn_.generation();
    if (generation == learn_ui_.generation && learn_ui_.snapshot) return;
    learn_ui_.generation = generation;
    learn_ui_.snapshot = learn_.snapshot();
    learn_ui_.learning = learn_.learning();
    learn_ui_.learning_param = learn_ui_.learning ? learn_.learning_param() : std::string{};
  }

  bool rml_midi_learn_click(std::string_view parameter) override {
    if (!learn_.mode() || !nodal_parameter_description(parameter)) return false;
    learn_ui_.clicked_part = rml_selected_part();
    learn_.start_learning(std::string(parameter));
    return true;
  }

  bool rml_midi_learn_context_click(std::string_view parameter) override {
    if (!learn_.mode() || !nodal_parameter_description(parameter)) return false;
    if (learn_.learning() && learn_.learning_param() == parameter) {
      learn_.cancel_learning();
      return true;
    }
    clear_midi_mapping(parameter, rml_selected_part());
    return true;
  }

  void clear_midi_mapping(std::string_view parameter, uint8_t part) {
    auto preset = learn_.preset();
    preset.clear_param(parameter, part);
    learn_.set_preset(std::move(preset));
    save_default_midi_learn();
  }

  // What the editor remembers of the learn state between frames.
  struct LearnUi {
    std::shared_ptr<const NodalMidiLearnRuntime::Snapshot> snapshot;
    uint32_t generation = 0;
    bool learning = false;
    std::string learning_param;
    uint8_t clicked_part = 0;
  } learn_ui_;

  NodalParameterOverlayState rml_parameter_overlay(std::string_view parameter) const override {
    NodalParameterOverlayState state;
    const auto part = rml_selected_part();
    state.locked = store_context_->regions.is_parameter_locked(part, parameter);
    state.link = store_context_->regions.parameter_link_state(part, parameter);
    return state;
  }

  // One part's current value of a source parameter: the host surface holds
  // what the editor and hosts last set, which the device's dump only reaches
  // a few blocks later. The dump answers for a parameter the surface lacks.
  std::optional<int> region_read_part_parameter(uint8_t part, std::string_view name) const {
    if (part >= 4) return std::nullopt;
    for (const auto& spec : kNodalHostSurface) {
      if (spec.part != part || spec.source != name) continue;
      const auto value = state().get_value(static_cast<pulp::state::ParamID>(spec.id));
      if (std::isfinite(value)) return static_cast<int>(std::lround(value));
      break;
    }
    if (!bridge_) return std::nullopt;
    const auto bytes = bridge_->get_state();
    if (bytes.size() < n2x::g_multiDumpSize) return std::nullopt;
    n2x::State::MultiDump multi{};
    std::copy_n(bytes.begin(), std::min(bytes.size(), multi.size()), multi.begin());
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, multi, part);
    return nodal_read_param(single, name);
  }

  // Write a source parameter of any part the way an edit of it arrives: the
  // selected part through the editor, another through the host surface.
  bool region_write_part_parameter(uint8_t part, std::string_view name, int value) {
    if (part == rml_selected_part()) return write_named_parameter(name, value, true);
    for (const auto& spec : kNodalHostSurface) {
      if (spec.part != part || spec.source != name) continue;
      const auto id = static_cast<pulp::state::ParamID>(spec.id);
      const auto before = state().get_value(id);
      const auto after = static_cast<float>(std::clamp<int>(value, spec.minimum, spec.maximum));
      state().set_value(id, after);
      // The part's own links follow at once, as for an editor edit.
      propagate_links(part, static_cast<int16_t>(&spec - kNodalHostSurface.data()), before, after,
                      false);
      return true;
    }
    return false;
  }

  bool rml_run_menu_action(const NodalMenuAction& action) override {
    using Kind = NodalMenuAction::Kind;
    auto& regions = store_context_->regions;
    switch (action.kind) {
      case Kind::LockRegion: return regions.lock_region(action.part, action.region);
      case Kind::UnlockRegion: return regions.unlock_region(action.part, action.region);
      case Kind::LockAllRegions:
        for (std::size_t r = 0; r < kNodalRegions.size(); ++r) regions.lock_region(action.part, r);
        return true;
      case Kind::UnlockAllRegions:
        for (std::size_t r = 0; r < kNodalRegions.size(); ++r) regions.unlock_region(action.part, r);
        return true;
      case Kind::CopyRegion: {
        if (!bridge_ || action.part >= 4) return false;
        const auto bytes = bridge_->get_state();
        if (bytes.size() < n2x::g_multiDumpSize) return false;
        n2x::State::MultiDump multi{};
        std::copy_n(bytes.begin(), std::min(bytes.size(), multi.size()), multi.begin());
        n2x::State::SingleDump single{};
        n2x::State::extractSingleFromMulti(single, multi, action.part);
        return pulp::platform::Clipboard::set_text(nodal_clipboard_text(single, action.region));
      }
      case Kind::PasteValues: {
        bool all = !action.values.empty();
        for (const auto& [name, value] : action.values)
          all = region_write_part_parameter(action.part, name, value) && all;
        return all;
      }
      case Kind::LinkRegion: {
        std::vector<std::string_view> linked;
        if (!regions.link_region(action.region, action.part, action.other_part, &linked)) return false;
        // The destination takes the source's values from the moment of linking.
        for (const auto name : linked)
          if (const auto value = region_read_part_parameter(action.part, name))
            region_write_part_parameter(action.other_part, name, *value);
        return true;
      }
      case Kind::UnlinkRegion:
        return regions.unlink_region(action.region, action.part, action.other_part);
      case Kind::LinkParameter: {
        if (!regions.link_parameter(action.parameter, action.part, action.other_part)) return false;
        if (const auto value = region_read_part_parameter(action.part, action.parameter))
          region_write_part_parameter(action.other_part, action.parameter, *value);
        return true;
      }
      case Kind::UnlinkParameter:
        return regions.unlink_parameter(action.parameter, action.part, action.other_part);
      case Kind::ToggleMidiLearn:
        learn_.set_mode(!learn_.mode());
        return true;
      case Kind::ClearMidiMapping:
        clear_midi_mapping(action.parameter, action.part);
        return true;
      case Kind::FindSimilar: {
#if defined(NODAL_PATCH_MANAGER)
        if (!patch_manager_ ||
            !patch_manager_->find_similar(action.parameter, action.value, action.offset_min, action.offset_max))
          return false;
        // The results are in the browser page.
        (void)rml_select_page(1);
        return true;
#else
        return false;
#endif
      }
      case Kind::CopyPatch: {
#if defined(NODAL_PATCH_MANAGER)
        if (!patch_manager_) return false;
        const auto text = patch_manager_->current_patch_clipboard_text();
        return !text.empty() && pulp::platform::Clipboard::set_text(text);
#else
        return false;
#endif
      }
      case Kind::ReplacePatch: {
#if defined(NODAL_PATCH_MANAGER)
        const auto text = pulp::platform::Clipboard::get_text();
        return patch_manager_ && text && patch_manager_->activate_patch_from_text(*text);
#else
        return false;
#endif
      }
      case Kind::ShowSettings: {
#if defined(NODAL_PATCH_MANAGER)
        // The window opens with the next tick, outside the menu's event (the original's callAsync).
        if (const auto window = settings_window_.lock()) {
          window->request_open();
          return true;
        }
#endif
        return false;
      }
      case Kind::OppositeLinkWarning:
#if defined(NODAL_PATCH_MANAGER)
        dialogs::show_message(dialogs::Type::Ok, "Parameter Link",
                              "Cannot create link: a link in the opposite direction already exists.\n"
                              "Remove the existing link first.",
                              [](bool) {});
#endif
        return false;
      default:
        return false;
    }
  }

  bool rml_select_row(uint32_t row, bool program_mode) override {
    // RmlUi's patch-manager rows can be opened after a bank is added while
    // the editor is already alive. Refresh the bounded catalog before mapping
    // the row so the imported skin sees the same files as the native browser.
    nodal_load_presets_once();
    nodal_request_preset(row, &patch_request_, store_context_, program_mode);
    return patch_request_.load(std::memory_order_acquire) != 0;
  }

#if defined(NODAL_PATCH_MANAGER)
  std::unique_ptr<NodalRmlPatchManagerPage> rml_patch_manager_page(Rml::Element* root) override {
    return patch_manager_ ? patch_manager_->create_page(root) : nullptr;
  }

  // The Settings window over the skin document. The view owns it (through the
  // proxy); the processor keeps a weak handle for "Settings..." in its menu.
  class SettingsHostProxy final : public NodalRmlSettingsHost {
   public:
    explicit SettingsHostProxy(std::shared_ptr<NodalSettingsWindow> w) : window_(std::move(w)) {}
    bool is_open() const override { return window_->is_open(); }
    void request_open() override { window_->request_open(); }
    void request_close() override { window_->request_close(); }
    bool tick() override { return window_->tick(); }
   private:
    std::shared_ptr<NodalSettingsWindow> window_;
  };
  // The MIDI Learn page's view of the processor's learn support.
  class SettingsLearnHost final : public NodalMidiLearnSettingsHost {
   public:
    explicit SettingsLearnHost(NativeNodalProcessor& p) : p_(p) {}
    NodalMidiLearnRuntime& runtime() override { return p_.learn_; }
    void save_default() override { p_.save_default_midi_learn(); }
    uint8_t part_count() const override { return 4; }
   private:
    NativeNodalProcessor& p_;
  };
  SettingsLearnHost settings_learn_{*this};

  std::unique_ptr<NodalRmlSettingsHost> rml_settings_host(Rml::ElementDocument* document) override {
    NodalSettingsWindow::Services services;
    services.engine = this;
    services.midi_learn = &settings_learn_;
    services.scale_percent = [] { return nodal_stored_editor_scale(); };
    services.set_scale_percent = [this](double percent) { choose_editor_scale(percent); };
    // The original reloads its skin and shows Settings again (PluginEditorState::loadSkin).
    services.reload_document = [this] {
      reopen_settings_after_reload_ = true;
      document_generation_.fetch_add(1, std::memory_order_relaxed);
    };
    auto window = std::make_shared<NodalSettingsWindow>(document, std::move(services));
    if (std::exchange(reopen_settings_after_reload_, false)) window->request_open();
    settings_window_ = window;
    return std::make_unique<SettingsHostProxy>(std::move(window));
  }
  uint64_t rml_document_generation() const override {
    return document_generation_.load(std::memory_order_relaxed);
  }
  std::weak_ptr<NodalSettingsWindow> settings_window_;
  std::atomic<uint64_t> document_generation_{0};
  bool reopen_settings_after_reload_ = false;  // UI thread
#endif

  bool rml_step_preset(bool next) override {
#if defined(NODAL_PATCH_MANAGER)
    // PresetPrev/PresetNext browse the search the current part's patch was activated from (spec 4)
    if (patch_manager_) {
      const auto part = rml_selected_part();
      return next ? patch_manager_->selectNextPreset(part) : patch_manager_->selectPrevPreset(part);
    }
#endif
    const auto previous_request = patch_request_.load(std::memory_order_acquire);
    nodal_step_preset(next, &patch_request_, store_context_,
                      program_mode_.load(std::memory_order_acquire));
    // A nonzero request may be historical; acceptance is this call's
    // publication transition, including the empty-list/rejected case.
    return patch_request_.load(std::memory_order_acquire) != previous_request;
  }

  std::vector<NodalRmlStoreMenuItem> rml_store_menu() const override {
    if (!store_context_ || !store_context_->service ||
        !store_context_->service->available())
      return {};
    // The native Store button polls its completion queue from the ContextMenu
    // view.  RmlUi owns a different button/menu path, so poll at every menu
    // open as well; otherwise a completed save never upgrades the browser
    // identity to LocalStorage and the next Store menu is stale.
    reconcile_rml_store_completions();
    nodal_load_presets_once();
    std::vector<NodalStoreBank> banks;
    {
      std::scoped_lock lock(g_nodal_preset_mutex);
      std::map<std::filesystem::path, NodalStoreBank> grouped;
      for (const auto& preset : g_nodal_presets) {
        if (preset.source_kind != NodalPreset::SourceKind::LocalStorage ||
            preset.local_bank_path.empty())
          continue;
        auto& bank = grouped[preset.local_bank_path];
        bank.path = preset.local_bank_path;
        bank.name = preset.local_bank_path.stem().string();
        bank.patches.push_back(NodalStorePatch{
            preset.sysex[n2x::IdxMsgSpec], preset.performance, preset.name,
            preset.sysex});
      }
      for (auto& [_, bank] : grouped) banks.push_back(std::move(bank));
    }
    const auto part = store_context_->selection.part.load(std::memory_order_acquire);
    const auto selected = store_context_->selection.capture(part);
    auto entries = nodal_store_menu(banks, selected.value, part);
    const auto generation = store_context_->generation.load(std::memory_order_acquire);
    std::vector<NodalRmlStoreMenuItem> result;
    result.reserve(entries.size());
    {
      std::scoped_lock lock(store_context_->rml_store_menu_mutex);
      store_context_->rml_store_menu_entries.clear();
      for (std::size_t i = 0; i < entries.size(); ++i) {
        entries[i].session_generation = generation;
        entries[i].selection_generation = selected.generation;
        auto& entry = entries[i];
        result.push_back({static_cast<uint32_t>(i), entry.label,
                          entry.operation == NodalStoreOperation::separator,
                          entry.operation != NodalStoreOperation::separator});
      }
      store_context_->rml_store_menu_entries = std::move(entries);
    }
    return result;
  }

  bool rml_store_menu_select(uint32_t id) override {
    if (!store_context_ || !store_context_->service) return false;
    reconcile_rml_store_completions();
    NodalStoreMenuEntry command;
    {
      std::scoped_lock lock(store_context_->rml_store_menu_mutex);
      if (id >= store_context_->rml_store_menu_entries.size()) return false;
      command = store_context_->rml_store_menu_entries[id];
    }
    if (command.operation == NodalStoreOperation::separator ||
        command.session_generation !=
            store_context_->generation.load(std::memory_order_acquire))
      return false;
    {
      std::scoped_lock lock(store_context_->capture_mutex);
      if (store_context_->capture_command) store_context_->capture_command(command);
    }
    if (!command.capture_valid) return false;
    return store_context_->service->enqueue(std::move(command)).accepted;
  }

  void reconcile_rml_store_completions() const {
    if (!store_context_ || !store_context_->service) return;
    for (const auto& completion : store_context_->service->drain_completions(8)) {
      if (completion.command.session_generation !=
          store_context_->generation.load(std::memory_order_acquire))
        continue;
      if (completion.state != NodalStoreCompletionState::completed ||
          !completion.stored_entry)
        continue;
      NodalStorePatch patch;
      patch.program = completion.stored_entry->program;
      patch.performance = completion.stored_entry->performance;
      patch.identity = completion.stored_entry->sysex;
      patch.name = nodal_make_preset(
          patch.identity, completion.result.bank.path,
          completion.result.bank.path.stem().string()).name;
      const bool selected = store_context_->selection.set_if_generation(
          completion.command.part, completion.command.selection_generation,
          NodalStoreSelection{
              completion.result.bank.path, patch,
              NodalStoreSelectionKind::LocalStorage,
              completion.result.bank.path.stem().string(),
              {patch.performance ? "Performance" : "Program"},
              {patch.performance ? "Performance" : "Program"}, true});
      {
        std::scoped_lock lock(g_nodal_preset_mutex);
        for (const auto& entry : completion.result.bank.entries) {
          auto preset = nodal_make_preset(
              entry.sysex, completion.result.bank.path,
              completion.result.bank.path.stem().string());
          preset.source_kind = NodalPreset::SourceKind::LocalStorage;
          preset.local_bank_path = completion.result.bank.path;
          preset.source_path = "User Bank";
          const auto existing = std::find_if(
              g_nodal_presets.begin(), g_nodal_presets.end(),
              [&](const auto& old) {
                return nodal_preset_matches_local_entry(
                    old, preset.local_bank_path, entry.program,
                    entry.performance);
              });
          if (existing != g_nodal_presets.end())
            *existing = preset;
          else if (g_nodal_presets.size() < kNodalMaxImportedPresets)
            g_nodal_presets.push_back(preset);
          if (entry.program == patch.program &&
              entry.performance == patch.performance && selected) {
            std::scoped_lock name_lock(store_context_->patch_name_mutex);
            store_context_->active_patch_name = preset.name;
          }
        }
      }
      g_nodal_catalog_generation.fetch_add(1, std::memory_order_release);
      request_nodal_patch_name_repaint(store_context_);
    }
  }

  bool rml_select_page(uint8_t page) override {
    if (page >= 3) return false;
    g_nodal_page.store(static_cast<int>(page), std::memory_order_release);
    if (g_nodal_page_surface) g_nodal_page_surface->request_repaint();
    return true;
  }

  uint8_t rml_page() const override {
    return static_cast<uint8_t>(std::clamp(
        g_nodal_page.load(std::memory_order_acquire), 0, 2));
  }

  bool rml_select_part(uint8_t part) override {
    if (part >= 4) return false;
    // Every part has a live edit buffer even when the Browser has only been
    // opened for part A. Keep the product action/readback gate open when a
    // user switches directly to B/C/D; otherwise the first control click on
    // that part is rejected as a stale or deselected Browser row.
    if (!store_context_->selection.capture(part).value && bridge_) {
      const auto state_bytes = bridge_->get_state();
      if (state_bytes.size() < n2x::g_multiDumpSize) return false;
      n2x::State::MultiDump multi{};
      multi = *nodal_copy_multi_state(state_bytes);
      n2x::State::SingleDump source{};
      n2x::State::extractSingleFromMulti(source, multi, part);
      n2x::State::SingleDump edit{};
      n2x::State::createDefaultSingle(edit, 0, n2x::SingleDumpBankEditBuffer);
      std::copy_n(source.begin() + n2x::g_sysexHeaderSize,
                  n2x::g_singleDataSize,
                  edit.begin() + n2x::g_sysexHeaderSize);
      const auto identity = std::vector<uint8_t>(edit.begin(), edit.end());
      store_context_->selection.set(
          part, NodalStoreSelection{
                   {},
                   NodalStorePatch{edit[n2x::IdxMsgSpec], false,
                                   nodal_current_entry_name(part), identity},
                   NodalStoreSelectionKind::CurrentBuffer,
                   "Current edit buffer", {"Program"}, {"Program"}, false});
    }
    // Keep the host-facing selector and the serialized StateStore selector in
    // one path.  Updating only the adapter atomic made the Rml projection look
    // selected while the audio worker continued addressing the previous part.
    constexpr auto part_id = static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size());
    state().set_value(part_id, static_cast<float>(part));
    store_context_->selection.part.store(part, std::memory_order_release);
    g_nodal_selected_part.store(part, std::memory_order_release);
    return true;
  }

  bool rml_button_action(std::string_view id) override {
    if (id == "PresetNext") return rml_step_preset(true);
    if (id == "PresetPrev") return rml_step_preset(false);
    if (id == "Panic") {
      actions_.fetch_or(kActionPanic, std::memory_order_release);
      return true;
    }
    if (id == "ArpHold") {
      actions_.fetch_or(kActionArpHold, std::memory_order_release);
      return true;
    }
    if (id == "ArpEnabled") {
      const auto current = rml_read_parameter("Lfo2Dest");
      if (!current) return false;
      const bool enabled = *current != 3 && *current != 4 && *current != 7;
      const int next = enabled ? 3 : 0;
      rml_begin_parameter_gesture("Lfo2Dest");
      const bool wrote = rml_write_parameter("Lfo2Dest", next);
      rml_end_parameter_gesture("Lfo2Dest");
      // Keep the conditional panel projection synchronous with the action.
      // The original button switches the visible LFO2/ARP artwork
      // immediately; waiting for an audio-worker publication left the RmlUi
      // page visually stuck on the previous mode.
      if (wrote)
        g_nodal_lfo2_panel_visible.store(next == 3 || next == 4 || next == 7,
                                         std::memory_order_release);
      return wrote;
    }
    if (id == "VMMAP") {
      vm_map_mode_.store(!vm_map_mode_.load(std::memory_order_acquire),
                         std::memory_order_release);
      return true;
    }
    if (id == "Program") {
      program_mode_.store(true, std::memory_order_release);
      return true;
    }
    if (id == "Performance") {
      program_mode_.store(false, std::memory_order_release);
      return true;
    }
    if (id == "button_1_main") return rml_select_page(0);
    if (id == "button_2_browser") return rml_select_page(1);
    if (id == "button_3_perf") return rml_select_page(2);
    if (id == "PerfSlotActiveA" || id == "PerfSlotActiveB" ||
        id == "PerfSlotActiveC" || id == "PerfSlotActiveD")
      return rml_select_part(static_cast<uint8_t>(id.back() - 'A'));
    return false;
  }

  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override {
    return rml_midi_queue_.pop();
  }

  void rml_deselect() override {
    store_context_->selection.clear();
    store_context_->patch_selection.store(-1, std::memory_order_release);
    {
      std::scoped_lock lock(store_context_->patch_name_mutex);
      store_context_->active_patch_name.clear();
    }
    request_nodal_patch_name_repaint(store_context_);
  }

  void process(pulp::audio::BufferView<float>& output,
               const pulp::audio::BufferView<const float>&,
               pulp::midi::MidiBuffer& midi_in, pulp::midi::MidiBuffer& midi_out,
               const pulp::format::ProcessContext& context) override {
    midi_out_ = &midi_out;
    process_outputs(output, nullptr, midi_in, context);
    midi_out_ = nullptr;
  }

  void process(pulp::format::ProcessBuffers& audio,
               pulp::midi::MidiBuffer& midi_in, pulp::midi::MidiBuffer& midi_out,
               const pulp::format::ProcessContext& context) override {
    auto* main = audio.main_output();
    if (!main) return;
    midi_out_ = &midi_out;
    auto* cd_bus = audio.outputs.find_by_index(1);
    auto* cd = cd_bus && cd_bus->active() ? &cd_bus->buffer : nullptr;
    process_outputs(*main, cd, midi_in, context);
    midi_out_ = nullptr;
  }

private:
  static void capture_feedback(void* opaque, NodalFeedbackMetadata& metadata,
                               uint8_t part, uint8_t domains, uint64_t sequence,
                               uint64_t generation) noexcept {
    auto* self = static_cast<NativeNodalProcessor*>(opaque);
    if (self) self->capture_feedback_baselines(metadata, part, domains, sequence, generation);
  }

  void capture_feedback_baselines(NodalFeedbackMetadata& metadata, uint8_t part,
                                  uint8_t domains,
                                  uint64_t sequence,
                                  uint64_t generation) noexcept {
    metadata = {};
    metadata.admission_sequence = sequence;
    metadata.generation = generation;
    metadata.part = std::min(part, uint8_t{3});
    metadata.valid = true;
    metadata.domains = domains;
    const auto capture = [&](pulp::state::ParamID id) {
      return state().capture_feedback_baseline(id);
    };
    for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i) {
      metadata.ui_baselines[i] = capture(static_cast<pulp::state::ParamID>(100 + i));
    }
    for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i) {
      metadata.performance_baselines[i] = capture(static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() + i));
    }
    const auto active_base = static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 3);
    for (std::size_t slot = 0; slot < metadata.slot_active_baselines.size(); ++slot) {
      metadata.slot_active_baselines[slot] = capture(active_base + static_cast<pulp::state::ParamID>(slot));
    }
    const auto ring_id = static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2);
    metadata.ring_mod_baseline = capture(ring_id);
    const auto master_id = static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 1);
    metadata.master_volume_baseline = capture(master_id);
    for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k)
      metadata.host_baselines[k] = capture(static_cast<pulp::state::ParamID>(kNodalHostSurface[k].id));
    if (domains & 64) feedback_watermarks_.admit_all_parts(sequence, domains);
    else feedback_watermarks_.admit(sequence, metadata.part, domains);
  }

  // Hosts restore the listener-silent StateStore before plugin state. Called
  // while processing is suspended, after bridge generation invalidation.
  void reconcile_store_capture(bool pending) {
    constexpr uint16_t end = static_cast<uint16_t>(100 + kNodalUiManifest.size() +
        kNodalPerformanceManifest.size() + 7);
    for (uint16_t id = 100; id < end; ++id) {
      const auto revision = store_context_->revisions.revision(id) + 1;
      store_context_->revisions.seed(id, state().get_value(id), revision);
      if (pending) store_context_->revisions.mark(id);
    }
    constexpr auto part_id = 100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size();
    store_context_->selection.part.store(static_cast<uint8_t>(std::clamp(
        std::lround(state().get_value(part_id)), 0l, 3l)), std::memory_order_release);
  }

  void process_outputs(pulp::audio::BufferView<float>& output,
                       pulp::audio::BufferView<float>* output_cd,
                       pulp::midi::MidiBuffer& midi_in,
                       const pulp::format::ProcessContext& context) {
    // Timestamp the call before any work so the pull rate reflects the
    // host's cadence, not this callback's own cost.
    const bool fast_pull = pull_rate_.observe(output.num_samples(), context.sample_rate,
                                              NodalPullRate::Clock::now());
    // Merge selected physical MIDI input with host-delivered MIDI at block
    // start. The physical callback is off-thread; NodalPhysicalMidi bounds
    // and transfers the queue under its mutex before the worker submission.
    const auto host_midi_count = midi_in.size();
    host_midi_count_ = host_midi_count;
    physical_midi_.drain_into(midi_in);
    std::size_t display_index = 0;
    for (const auto& event : midi_in) {
      const auto source = display_index++ < host_midi_count ? synthLib::MidiEventSource::Host
                                                            : synthLib::MidiEventSource::Physical;
      if (!event.is_note_on() && !event.is_note_off()) continue;
      // The editor shows played notes only when the matrix sends them there.
      if (!routing_.enabled(source, synthLib::MidiEventSource::Editor, NodalRoutingMatrix::EventType::Note))
        continue;
      rml_midi_queue_.push({
          event.is_note_on(), event.note(), event.velocity(),
          static_cast<uint8_t>(event.channel() + 1)});
    }
    apply_midi_learn(midi_in, host_midi_count);
    const auto focus_part = store_context_->selection.part.load(std::memory_order_acquire);
    if (focus_part < 4) {
      const auto channel = static_cast<int>(state().get_value(static_cast<pulp::state::ParamID>(
          100 + kNodalUiManifest.size() + focus_part)));
      std::size_t focus_index = 0;
      for (const auto& event : midi_in) {
        const auto source = focus_index++ < host_midi_count ? synthLib::MidiEventSource::Host
                                                            : synthLib::MidiEventSource::Physical;
        if (event.is_cc() && channel == event.channel() &&
            routing_.enabled(source, synthLib::MidiEventSource::Editor, NodalRoutingMatrix::EventType::Controller))
          focus_bindings_->publish_midi(*focus_transport_, event.cc_number(), event.cc_value(), focus_part);
      }
      if (const auto* events = param_events())
        for (const auto& event : events->events())
          focus_bindings_->publish_host(*focus_transport_, event.param_id, event.value, focus_part);
    }

    control_events_.clear();
    performance_events_.clear();
    part_control_events_.clear();
    host_direct_writes_.clear();
    patch_events_.clear();
    store_revisions_.clear();
    if (momentary_cooldown_frames_ > output.num_samples())
      momentary_cooldown_frames_ -= output.num_samples();
    else
      momentary_cooldown_frames_ = 0;
    std::array<uint64_t, NodalStoreRevisionLedger::kSlots> read_revisions{};
    std::array<NodalIdentifiedValue, NodalStoreRevisionLedger::kSlots> read_identities{};
    const auto read_parameter = [&](pulp::state::ParamID id) {
      read_revisions[id] = store_context_->revisions.revision(static_cast<uint16_t>(id));
      read_identities[id] = nodal_read_identified_value(state(), id);
      return read_identities[id].value;
    };
    const auto applied_baseline = [&](uint16_t id, float value) {
      const auto& identified = read_identities[id];
      return identified.value == value ? identified.baseline
                                      : std::optional<pulp::state::ParameterFeedbackBaseline>{};
    };
    const auto selected_part = static_cast<uint8_t>(std::clamp(
        static_cast<int>(std::lround(read_parameter(static_cast<pulp::state::ParamID>(
            100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size())))), 0, 3));
    store_context_->selection.part.store(selected_part, std::memory_order_release);
    const auto parameter_domain = [&](uint16_t id) -> uint8_t {
      const bool part_local = (id >= 100 && id < 100 + kNodalUiManifest.size()) ||
          id == 100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2;
      return part_local ? selected_part : NodalAppliedState::global;
    };
    const auto record_parameter = [&](uint16_t id, float value) {
      store_revisions_.push_back({id, value, read_revisions[id],
          std::numeric_limits<std::size_t>::max(), applied_baseline(id,value), parameter_domain(id)});
    };
    const auto record_midi_control = [&](uint16_t id, float value, std::size_t index) {
      store_revisions_.push_back({id, value, read_revisions[id], index,
          applied_baseline(id,value), parameter_domain(id)});
    };
    if (bridge_) {
      NodalParameterSnapshot snapshot;
      const auto publish_parameter = [&](pulp::state::ParamID id, float value,
                                        const std::optional<pulp::state::ParameterFeedbackBaseline>& baseline,
                                        uint64_t watermark) {
        if (!baseline || watermark == 0) return false;
        const auto revision = store_context_->revisions.revision(static_cast<uint16_t>(id));
        NodalStoreRevisionLedger::InternalUpdate internal_update(store_context_->revisions);
        const auto result = state().set_value_rt_if_baseline(*baseline, value);
        if (result.status != pulp::state::ConditionalParameterApplyStatus::Applied)
          return false;
        publication_state_.record_publication(state(), id, result, parameter_domain(id),
                                              bridge_->current_generation());
        store_context_->revisions.observe(static_cast<uint16_t>(id), state().get_value(id));
        store_context_->revisions.acknowledge(static_cast<uint16_t>(id), revision);
        return true;
      };
      while (bridge_->consume_parameter_snapshot(snapshot)) {
        if (snapshot.generation != bridge_->current_generation()) continue;
        // A recall targets the part selected when the Browser action was
        // queued. If the user selected another part before the worker caught
        // up, defer the visible single until the route-71 selector snapshot
        // arrives; never display A's values under B's controls.
        if (!snapshot.feedback_valid) continue;
        if (snapshot.part == selected_part) {
          for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i) {
            if (!feedback_watermarks_.ui_current(selected_part, i, snapshot.admission_sequence))
              continue;
            const auto id = static_cast<pulp::state::ParamID>(100 + i);
            if (publish_parameter(id, snapshot.ui[i], snapshot.ui_baselines[i],
                                  snapshot.admission_sequence))
              last_values_[i] = state().get_value(id);
          }
        }
        for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i) {
          const auto id = static_cast<pulp::state::ParamID>(
              100 + kNodalUiManifest.size() + i);
          if (!feedback_watermarks_.performance_current(i, snapshot.admission_sequence)) continue;
          // Cache what the store holds, not the dump byte: a byte outside the
          // parameter's range (Slot MIDI channel 0xFF) is shown clamped, as in
          // the original, and must not be written back to the emulator.
          if (publish_parameter(id, snapshot.performance[i], snapshot.performance_baselines[i],
                                snapshot.admission_sequence))
            last_performance_values_[i] = state().get_value(id);
        }
        if (std::isfinite(snapshot.master_volume)) {
          const auto id = static_cast<pulp::state::ParamID>(
              100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 1);
          if (feedback_watermarks_.master_current(snapshot.admission_sequence) &&
              publish_parameter(id, snapshot.master_volume, snapshot.master_volume_baseline,
                                snapshot.admission_sequence))
            last_master_volume_ = state().get_value(id);
        }
        const auto active_base = static_cast<pulp::state::ParamID>(
            100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 3);
        for (std::size_t slot = 0; slot < snapshot.slot_active.size(); ++slot) {
          const auto active = snapshot.slot_active[slot] >= 0.5f ? 1.0f : 0.0f;
          if (!feedback_watermarks_.slot_current(slot, snapshot.admission_sequence)) continue;
          if (publish_parameter(active_base + static_cast<pulp::state::ParamID>(slot), active,
                                snapshot.slot_active_baselines[slot],
                                snapshot.admission_sequence))
            last_slot_active_[slot] = active;
        }
        const auto ring_id = static_cast<pulp::state::ParamID>(
            100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2);
        if (snapshot.part == selected_part &&
            feedback_watermarks_.ring_current(snapshot.admission_sequence) &&
            publish_parameter(ring_id, snapshot.ring_mod, snapshot.ring_mod_baseline,
                              snapshot.admission_sequence))
          last_ring_mod_ = snapshot.ring_mod;
        // Host-visible values for every part. Snapshots arrive in worker
        // order; each value's admission baseline refuses it when the host or
        // editor wrote that parameter after the snapshot was admitted.
        for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k) {
          const auto& baseline = snapshot.host_baselines[k];
          if (!baseline) continue;
          const auto result = state().set_value_rt_if_baseline(*baseline, snapshot.host[k]);
          if (result.status == pulp::state::ConditionalParameterApplyStatus::Applied)
            last_host_values_[k] = snapshot.host[k];
        }
      }
    }
    const auto patch_request = patch_request_.load(std::memory_order_acquire);
    admission_.begin(actions_, patch_request, selected_part,
                     program_mode_.load(std::memory_order_acquire),
                     nodal_decode_patch_program_mode(patch_request));
    const auto actions = admission_.actions.pending;
    const bool force_momentary_only =
        (actions & (kActionPanic | kActionArpHold)) != 0 &&
        momentary_cooldown_frames_ == 0;
    g_nodal_selected_part.store(selected_part, std::memory_order_release);
    if (!force_momentary_only) {
    scan_host_surface(selected_part);
    if (selected_part != last_selected_part_) {
      last_selected_part_ = selected_part;
      mirror_to_host(nodal_host_routing().of_selected_part, selected_part);
      performance_events_.push_back({71, selected_part});
      record_parameter(static_cast<uint16_t>(100 + kNodalUiManifest.size() +
          kNodalPerformanceManifest.size()), selected_part);
    }
    const auto master_volume = read_parameter(static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 1));
    if (!std::isfinite(last_master_volume_) ||
        std::abs(master_volume - last_master_volume_) >= 0.5f) {
      last_master_volume_ = master_volume;
      auto knob = synthLib::SMidiEvent(synthLib::MidiEventSource::Host);
      knob.sysex = n2x::State::createKnobSysex(
          n2x::KnobType::MasterVol,
          static_cast<uint8_t>(std::clamp(std::lround(master_volume), 0l, 255l)));
      record_midi_control(static_cast<uint16_t>(100 + kNodalUiManifest.size() +
          kNodalPerformanceManifest.size() + 1), master_volume, control_events_.size());
      control_events_.push_back(std::move(knob));
    }
    for (std::size_t i = 0; i < kNodalUiManifest.size(); ++i) {
      const auto value = read_parameter(static_cast<pulp::state::ParamID>(100 + i));
      if (!std::isfinite(last_values_[i]) || std::abs(value - last_values_[i]) >= 0.5f) {
        const auto before = last_values_[i];
        last_values_[i] = value;
        mirror_to_host(nodal_host_routing().of_ui[i][selected_part], value);
        mirror_linked_step(selected_part, nodal_host_routing().of_ui[i][selected_part], before, value);
        // Part controls are admitted as a complete vector, independently of
        // the bounded short-MIDI controls. Giving this a MIDI index makes its
        // cache appear rejected and replays old CCs every block.
        record_parameter(static_cast<uint16_t>(100 + i), value);
        push_ui_control(selected_part, i, value,
                        store_context_->revisions.marked_at(static_cast<uint16_t>(100 + i)));
      }
    }
    // Scan each manifest once per callback; these loops must remain siblings.
    for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i) {
      const auto& spec = kNodalPerformanceManifest[i];
      const auto value = read_parameter(static_cast<pulp::state::ParamID>(100 + kNodalUiManifest.size() + i));
      if (i < 4) {
        const auto channel = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(value)), 0, 16));
        g_nodal_midi_channels[i].store(channel, std::memory_order_release);
        part_midi_channels_[i].store(channel, std::memory_order_release);
      }
      if (last_performance_values_[i] < -1.0e20f ||
          std::abs(value - last_performance_values_[i]) >= 0.5f) {
        last_performance_values_[i] = value;
        mirror_to_host(nodal_host_routing().of_performance[i], value);
        mirror_out_mode();
        const auto route_name = std::string_view(spec.route);
        uint8_t route = route_name == "master_tune" ? 1
                        : route_name == "bend_range" ? 2
                        : route_name == "keyboard_split" ? 3
                        : route_name == "keyboard_split_point" ? 4
                        : 0;
        if (route == 0) {
          if (route_name.rfind("midi_channel_", 0) == 0) {
            const char slot = route_name.back();
            route = static_cast<uint8_t>(13 + (slot - 'a'));
          }
        }
        if (route == 0) {
          const auto slot = static_cast<uint8_t>(route_name.back() - 'a');
          if (route_name.rfind("filter_trigger_midi_channel_", 0) == 0)
            route = static_cast<uint8_t>(17 + slot);
          else if (route_name.rfind("filter_trigger_note_", 0) == 0)
            route = static_cast<uint8_t>(21 + slot);
          else if (route_name.rfind("amp_trigger_midi_channel_", 0) == 0)
            route = static_cast<uint8_t>(25 + slot);
          else if (route_name.rfind("amp_trigger_note_", 0) == 0)
            route = static_cast<uint8_t>(29 + slot);
          else if (route_name.rfind("lfo1_sync_", 0) == 0)
            route = static_cast<uint8_t>(33 + slot);
          else if (route_name.rfind("lfo2_sync_", 0) == 0)
            route = static_cast<uint8_t>(37 + slot);
          else if (route_name.rfind("morph_trigger_midi_channel_", 0) == 0)
            route = static_cast<uint8_t>(45 + slot);
          else if (route_name.rfind("morph_trigger_note_", 0) == 0)
            route = static_cast<uint8_t>(49 + slot);
          else if (route_name == "output_mode_ab")
            route = 53;
          else if (route_name == "output_mode_cd")
            route = 54;
          else if (route_name.rfind("channel_pressure_amount_", 0) == 0)
            route = static_cast<uint8_t>(55 + slot);
          else if (route_name.rfind("channel_pressure_dest_", 0) == 0)
            route = static_cast<uint8_t>(59 + slot);
          else if (route_name.rfind("expression_pedal_amount_", 0) == 0)
            route = static_cast<uint8_t>(63 + slot);
          else if (route_name.rfind("expression_pedal_dest_", 0) == 0)
            route = static_cast<uint8_t>(67 + slot);
          else if (route_name == "unison_detune")
            route = 72;
        }
        if (route == 0) {
          const bool filter = route_name.rfind("filter_trigger_", 0) == 0;
          const bool amp = route_name.rfind("amp_trigger_", 0) == 0;
          if (filter || amp) {
            const char slot = route_name.back();
            route = static_cast<uint8_t>((filter ? 5 : 9) + (slot - 'a'));
          } else if (route_name.rfind("morph_trigger_", 0) == 0) {
            const char slot = route_name.back();
            route = static_cast<uint8_t>(41 + (slot - 'a'));
          }
        }
        if (route == 0)
          continue;
        const bool note = (route >= 21 && route <= 24) ||
                          (route >= 29 && route <= 32);
        const bool channel = (route >= 13 && route <= 20) ||
                             (route >= 25 && route <= 28);
        const bool sync = route >= 33 && route <= 40;
        const bool morph_toggle = route >= 41 && route <= 44;
        const bool morph_note = route >= 49 && route <= 52;
        const bool morph_channel = route >= 45 && route <= 48;
        const bool output_ab = route == 53;
        const bool output_cd = route == 54;
        const bool pressure_amount = (route >= 55 && route <= 58) || (route >= 63 && route <= 66);
        const bool pressure_dest = (route >= 59 && route <= 62) || (route >= 67 && route <= 70);
        const int minimum = route == 1 ? -128 : ((note || morph_note) ? 23 : 0);
        int maximum = 127;
        if (route == 1) maximum = 127;
        else if (morph_toggle) maximum = 1;
        else if (sync || pressure_amount) maximum = 7;
        else if (output_ab) maximum = 3;
        else if (output_cd || pressure_dest) maximum = 4;
        else if (morph_channel) maximum = 15;
        else if (channel) maximum = route <= 16 ? 16 : 15;
        const auto raw = static_cast<uint8_t>(std::clamp(
            static_cast<int>(std::lround(value)), minimum, maximum));
        record_parameter(static_cast<uint16_t>(100 + kNodalUiManifest.size() + i), value);
        performance_events_.push_back({route, raw});
      }
    }
    const auto ring_mod = read_parameter(static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2));
    if (!std::isfinite(last_ring_mod_) || std::abs(ring_mod - last_ring_mod_) >= 0.5f) {
      const auto ring_before = last_ring_mod_;
      last_ring_mod_ = ring_mod;
      mirror_linked_step(selected_part, nodal_host_routing().of_ring[selected_part], ring_before,
                         ring_mod >= 0.5f ? 1.0f : 0.0f);
      mirror_to_host(nodal_host_routing().of_ring[selected_part], ring_mod >= 0.5f ? 1.0f : 0.0f);
      // CC81 is an internal marker handled by the worker bridge. It is tagged
      // Editor so a real host CC81 remains ordinary MIDI input.
      record_parameter(static_cast<uint16_t>(100 + kNodalUiManifest.size() +
          kNodalPerformanceManifest.size() + 2), ring_mod);
      part_control_events_.push_back({selected_part, 35,
                                    static_cast<uint8_t>(ring_mod >= 0.5f ? 1 : 0),
                                    synthLib::MidiEventSource::Editor,
                                    NodalPartControlKind::PackedRing, 0,
                                    store_context_->revisions.marked_at(static_cast<uint16_t>(
                                        100 + kNodalUiManifest.size() +
                                        kNodalPerformanceManifest.size() + 2))});
    }
    const auto active_base = static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 3);
    for (std::size_t part = 0; part < last_slot_active_.size(); ++part) {
      const auto value = read_parameter(active_base + static_cast<pulp::state::ParamID>(part));
      if (!std::isfinite(last_slot_active_[part]) ||
          std::abs(value - last_slot_active_[part]) >= 0.5f) {
        last_slot_active_[part] = value;
        const auto active = static_cast<uint8_t>(value >= 0.5f ? 1 : 0);
        mirror_to_host(nodal_host_routing().of_slot_active[part], active);
        record_parameter(static_cast<uint16_t>(active_base + part), value);
        performance_events_.push_back({static_cast<uint8_t>(73 + part), active});
      }
    }
    }
    // Emit momentary front-panel gestures only after the ordinary manifest
    // sweep. Gearmulator consumes its asynchronous MIDI queue in order; an
    // Arp Hold/Panic packet behind a control burst can otherwise remain
    // unacknowledged indefinitely. The admission transaction keeps a deferred
    // action pending until the next callback, and the worker slot barrier
    // below keeps it behind all already-published device traffic.
    const bool defer_momentary = !force_momentary_only &&
                                 (!part_control_events_.empty() ||
                                  !performance_events_.empty() ||
                                  !patch_events_.empty() ||
                                  !midi_in.empty() ||
                                  !midi_in.sysex().empty());
    const bool momentary_barrier_ready =
        bridge_ == nullptr || bridge_->momentary_action_ready();
    bool emitted_momentary_action = false;
    if (!defer_momentary && momentary_barrier_ready &&
        momentary_cooldown_frames_ == 0 &&
        (actions & kActionPanic)) {
      admission_.control_index(8, control_events_.size());
      synthLib::SMidiEvent event;
      event.source = synthLib::MidiEventSource::Host;
      const auto bytes = nodal_emulator_button_sysex(n2x::EmuPanic);
      event.sysex.assign(bytes.begin(), bytes.end());
      control_events_.push_back(std::move(event));
      emitted_momentary_action = true;
    } else if (!defer_momentary && momentary_barrier_ready &&
               momentary_cooldown_frames_ == 0 &&
               (actions & kActionArpHold)) {
      admission_.control_index(0, control_events_.size());
      synthLib::SMidiEvent event;
      event.source = synthLib::MidiEventSource::Host;
      const auto bytes = nodal_emulator_button_sysex(n2x::EmuArpHold);
      event.sysex.assign(bytes.begin(), bytes.end());
      control_events_.push_back(std::move(event));
      emitted_momentary_action = true;
    }
    if (actions & kActionPresetPrevious)
      patch_events_.push_back({admission_.actions.destination_part[3],
                               kNodalPatchActionPrevious,
                               admission_.actions.destination_program_mode[3]});
    if (actions & kActionPresetNext)
      patch_events_.push_back({admission_.actions.destination_part[4],
                               kNodalPatchActionNext,
                               admission_.actions.destination_program_mode[4]});
    // Part is retained from first audio staging; mode comes from the UI's
    // packed click token. Neither is retagged by a rejected submission.
    if (admission_.patch.staged != 0) {
      patch_events_.push_back({admission_.patch.staged_part,
                               nodal_decode_patch_row(admission_.patch.staged),
                               admission_.patch.staged_program_mode});
    }
    if (!bridge_) {
      for (std::size_t c = 0; c < output.num_channels(); ++c)
        std::fill(output.channel(c).begin(), output.channel(c).end(), 0.0f);
      if (output_cd)
        for (std::size_t c = 0; c < output_cd->num_channels(); ++c)
          std::fill(output_cd->channel(c).begin(), output_cd->channel(c).end(), 0.0f);
      return;
    }
    drop_edits_superseded_by_recall();
    // Always consume once, including when submit is back-pressured. This
    // reclaims completed slots so a transiently full queue cannot deadlock
    // into permanent silence.
    std::size_t admitted_controls = 0;
#if NODAL_TEST_HOOKS
    run_test_engine_actions();
#endif
    // Panic buttons: editor MIDI with exact in-block offsets, after this
    // block's other controls (the original queues them as editor events).
    panic_.drain(static_cast<uint32_t>(output.num_samples()), [this](const NodalPanicEvent& event) {
      if (control_events_.size() < control_events_.capacity())
        control_events_.emplace_back(synthLib::MidiEventSource::Editor, event.status, event.data1,
                                     event.data2, event.offset);
    });
    // Editor MIDI to the physical output (off by default, as in the
    // original) and to the host's MIDI output (on by default: "the editor
    // informs the host about parameter changes"), where the matrix sends it.
    for (const auto& event : control_events_) {
      const auto type = synthLib::MidiRoutingMatrix::getEventType(event);
      if (event.sysex.empty() && event.a != 0 &&
          routing_.enabled(synthLib::MidiEventSource::Editor, synthLib::MidiEventSource::Physical, type))
        physical_midi_.send_output(
            pulp::midi::MidiEvent{choc::midi::ShortMessage(event.a, event.b, event.c), 0, 0.0});
      if (midi_out_ && routing_.enabled(synthLib::MidiEventSource::Editor, synthLib::MidiEventSource::Host, type)) {
        if (!event.sysex.empty())
          (void)midi_out_->add_sysex_copy(event.sysex.data(), event.sysex.size(),
                                                   static_cast<int32_t>(event.offset));
        else if (event.a != 0)
          (void)midi_out_->add(pulp::midi::MidiEvent{choc::midi::ShortMessage(event.a, event.b, event.c),
                                                     static_cast<int32_t>(event.offset), 0.0});
      }
    }
    bridge_->set_host_event_count(host_midi_count_);
    bridge_->set_wait_for_slot(context.is_offline() || fast_pull);
    const bool submitted = bridge_->submit(output.num_samples(), midi_in, control_events_,
                                           performance_events_, part_control_events_, patch_events_,
                                           store_revisions_, &admitted_controls,
                                           &capture_feedback, this,
                                           selected_part);
    admission_.settle(submitted, admitted_controls);
    if (submitted && emitted_momentary_action) {
      momentary_cooldown_frames_ = momentary_cooldown_host_frames_;
      // Ordinary edits skipped by the isolated action transaction must be
      // rebuilt on the next callback after the firmware barrier expires.
      last_values_.fill(-std::numeric_limits<float>::infinity());
      last_performance_values_.fill(-std::numeric_limits<float>::infinity());
      last_ring_mod_ = -std::numeric_limits<float>::infinity();
      last_slot_active_.fill(-std::numeric_limits<float>::infinity());
      last_selected_part_ = 0xff;
      last_master_volume_ = -std::numeric_limits<float>::infinity();
    }
    for (const auto& sent : store_revisions_) {
      if (sent.admitted(admitted_controls)) continue;
      if (sent.id >= 100 && sent.id < 100 + kNodalUiManifest.size())
        last_values_[sent.id - 100] = -std::numeric_limits<float>::infinity();
      else if (sent.id == 100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 1)
        last_master_volume_ = -std::numeric_limits<float>::infinity();
      else if (sent.id == 100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 2)
        last_ring_mod_ = -std::numeric_limits<float>::infinity();
    }
    if (!submitted) {
      // Host-surface writes lowered directly to the device are retried too;
      // the others re-emit through the editor parameters reset below.
      for (const auto k : host_direct_writes_)
        last_host_values_[k] = -std::numeric_limits<float>::infinity();
      // The callback must retry edits when the bounded audio handoff is full.
      last_values_.fill(-std::numeric_limits<float>::infinity());
      last_performance_values_.fill(-std::numeric_limits<float>::infinity());
      last_ring_mod_ = -std::numeric_limits<float>::infinity();
      last_slot_active_.fill(-std::numeric_limits<float>::infinity());
      last_selected_part_ = 0xff;
      last_master_volume_ = -std::numeric_limits<float>::infinity();
    }
    // An offline render, or a host pulling faster than real time without
    // saying so, waits for the worker like the original's inline emulator.
    // A live host keeps the never-blocking path.
    // With zero latency blocks the block just submitted is the one played,
    // so the callback waits for it, as the original's inline emulator does.
    const bool wait = submitted && (context.is_offline() || fast_pull ||
                                    latency_blocks_.load(std::memory_order_relaxed) == 0);
    bridge_->consume(output, output_cd, wait, midi_out_);
    // A resampler mode or latency-blocks change moves the reported latency;
    // the adapter republishes it by each format's sanctioned route.
    if (const auto latency = latency_samples(); latency != last_reported_latency_) {
      last_reported_latency_ = latency;
      flag_latency_changed();
    }
    // Output gain after the emulator, on both buses with one ramp.
    {
      std::array<float*, 4> channels{};
      std::size_t count = 0;
      for (std::size_t c = 0; c < output.num_channels() && count < channels.size(); ++c)
        channels[count++] = output.channel(c).data();
      std::size_t frames = output.num_samples();
      if (output_cd)
        for (std::size_t c = 0; c < output_cd->num_channels() && count < channels.size(); ++c)
          channels[count++] = output_cd->channel(c).data();
      if (output_cd && output_cd->num_samples() < frames) frames = output_cd->num_samples();
      output_gain_.process(channels.data(), count, frames);
    }
  }

private:
  // Lower one editor part control to an explicit-part event for the worker.
  // Audio thread. The device takes a part control as MIDI after the block's
  // patch recalls, so an edit that has not rendered yet would override a
  // recall made after it (a stopped DAW renders nothing between the two).
  // The original applies them in the user's order: the recall replaces the
  // part's values. Drop editor edits to a part this block's recall replaces
  // when they were made before the recall was requested; later edits stay
  // and apply on top of the recalled patch. Bounded, allocation-free.
  void drop_edits_superseded_by_recall() {
    bool parts[4] = {};
    bool any = false;
    for (const auto& event : patch_events_) {
      if (event.row == kNodalPatchActionStoreProgram ||
          event.row == kNodalPatchActionStorePerformance)
        continue;
      if (event.program_mode) {
        parts[std::min<uint8_t>(event.part, 3)] = true;
      } else {
        for (auto& part : parts) part = true;  // a performance sets every part
      }
      any = true;
    }
    if (!any || part_control_events_.empty()) return;
    const auto recall_clock = store_context_->recall_edit_clock.load(std::memory_order_acquire);
    std::erase_if(part_control_events_, [&](const NodalPartControlEvent& control) {
      return control.edit_clock != 0 && control.part < 4 && parts[control.part] &&
             control.edit_clock <= recall_clock;
    });
  }

  void push_ui_control(uint8_t part, std::size_t i, float value,
                       uint64_t edit_clock = 0) {
    const auto& spec = kNodalUiManifest[i];
    if (spec.single_param >= 0) {
      const auto clamped = std::clamp(static_cast<int>(std::lround(value)),
                                      static_cast<int>(spec.value_min),
                                      static_cast<int>(spec.value_max));
      part_control_events_.push_back({part, spec.cc, static_cast<uint8_t>(clamped),
                                      synthLib::MidiEventSource::Editor,
                                      spec.single_param >= 25
                                          ? NodalPartControlKind::Sensitivity
                                          : NodalPartControlKind::Parameter,
                                      static_cast<uint8_t>(std::max<int>(0, spec.single_param)),
                                      edit_clock});
      return;
    }
    part_control_events_.push_back({part, spec.cc,
                                    static_cast<uint8_t>(std::clamp(value, 0.0f, 127.0f)),
                                    synthLib::MidiEventSource::Editor,
                                    spec.id == std::string_view("filter_type")
                                        ? NodalPartControlKind::FilterType
                                        : (spec.cc == 35 ? NodalPartControlKind::PackedSync
                                        : (spec.cc == 80 ? NodalPartControlKind::PackedDistortion
                                                         : NodalPartControlKind::Parameter)),
                                    0, edit_clock});
  }

  // Audio thread. Reflect an editor-parameter change into its host-visible
  // parameter so hosts read, display and record the same value.
  void mirror_to_host(int16_t k, float value) {
    if (k < 0) return;
    const auto& spec = kNodalHostSurface[static_cast<std::size_t>(k)];
    const auto bounded = std::clamp(std::round(value), static_cast<float>(spec.minimum),
                                    static_cast<float>(spec.maximum));
    const auto id = static_cast<pulp::state::ParamID>(spec.id);
    if (state().get_value(id) != bounded) {
      state().set_value_rt(id, bounded);
      learn_feedback(static_cast<std::size_t>(k), bounded);
    }
    last_host_values_[static_cast<std::size_t>(k)] = bounded;
  }

  // Values a link propagation wrote, per host-surface parameter, waiting for
  // the audio thread's next scan of that parameter. The scan treats a change
  // that matches as already propagated, so a step travels along its links
  // once. Two slots hold the newest value and the one before it, which is all
  // a ring's echo of the source adds.
  struct LinkAppliedTag {
    std::array<std::atomic<float>, 2> value{std::numeric_limits<float>::quiet_NaN(),
                                            std::numeric_limits<float>::quiet_NaN()};
  };
  static void note_tag(LinkAppliedTag& tag, float value) {
    auto& slots = tag.value;
    if (slots[0].load(std::memory_order_relaxed) == value) return;
    slots[1].store(slots[0].load(std::memory_order_relaxed), std::memory_order_relaxed);
    slots[0].store(value, std::memory_order_release);
  }
  // True when `value` is one that was tagged; it and anything older are spent.
  static bool consume_tag(LinkAppliedTag& tag, float value) {
    auto& slots = tag.value;
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    if (slots[0].load(std::memory_order_acquire) == value) {
      slots[0].store(nan, std::memory_order_relaxed);
      slots[1].store(nan, std::memory_order_relaxed);
      return true;
    }
    if (slots[1].load(std::memory_order_acquire) == value) {
      slots[1].store(nan, std::memory_order_relaxed);
      return true;
    }
    return false;
  }
  void note_link_applied(std::size_t k, float value) { note_tag(link_applied_[k], value); }
  bool consume_link_applied(std::size_t k, float value) { return consume_tag(link_applied_[k], value); }

  // MIDI Learn. Values a learned mapping wrote, per host-surface parameter,
  // waiting for the scan of that parameter: such a change came from MIDI, so it
  // gives no feedback (a controller that moved a knob is not told so again).
  // `learn_applying_` marks the writes of a link propagation that a learned
  // mapping started, which are of the same origin.
  std::array<LinkAppliedTag, kNodalHostSurface.size()> learn_applied_{};
  bool learn_applying_ = false;
  pulp::midi::MidiBuffer* midi_out_ = nullptr;
  std::vector<pulp::midi::MidiEvent> learn_scratch_;
  NodalMidiLearnRuntime learn_;
  // The MIDI channel each part listens on (16: none), as of the last block.
  std::array<std::atomic<uint8_t>, 4> part_midi_channels_{16, 16, 16, 16};

  // Audio thread. The events of the block that MIDI Learn takes are removed;
  // the rest go on. The first `host_count` events came from the host, the others
  // from a physical port.
  void apply_midi_learn(pulp::midi::MidiBuffer& midi_in, std::size_t host_count) {
    learn_.begin_block();
    if (midi_in.empty()) return;
    learn_scratch_.clear();
    bool consumed_any = false;
    std::size_t index = 0;
    const auto apply = [this](const NodalLearnMapping& mapping, const NodalMidiMessage& message) {
      apply_learn_mapping(mapping, message);
    };
    for (const auto& event : midi_in) {
      const bool host = index++ < host_count;
      const auto* bytes = event.data();
      const auto length = event.size();
      if (length == 0) { learn_scratch_.push_back(event); continue; }
      const NodalMidiMessage message{bytes[0], length > 1 ? bytes[1] : uint8_t{0},
                                     length > 2 ? bytes[2] : uint8_t{0}};
      if (learn_.handle(message, host, apply) == NodalLearnVerdict::Consumed) consumed_any = true;
      else learn_scratch_.push_back(event);
    }
    if (!consumed_any) return;
    midi_in.clear();
    for (const auto& event : learn_scratch_) midi_in.add(event);
  }

  // The parts a mapping reaches for an event on `channel`: the one it names, or
  // those listening on the channel.
  std::size_t learn_target_parts(const NodalLearnMapping& mapping, uint8_t channel,
                                 std::array<uint8_t, 4>& parts) const {
    std::size_t count = 0;
    if (mapping.part != kNodalLearnAutoPart) {
      if (mapping.part < 4) parts[count++] = mapping.part;
      return count;
    }
    for (uint8_t part = 0; part < 4; ++part)
      if (part_midi_channels_[part].load(std::memory_order_acquire) == channel) parts[count++] = part;
    return count;
  }

  // Audio thread. Gives the mapped parameter the value the event carries, on
  // every part the mapping reaches, through the host surface: the device, the
  // editor and the host see it as they see an automated change.
  void apply_learn_mapping(const NodalLearnMapping& mapping, const NodalMidiMessage& message) {
    std::array<uint8_t, 4> parts{};
    const auto count = learn_target_parts(mapping, nodal_learn_channel(message), parts);
    std::array<std::size_t, 4> done{};
    std::size_t done_count = 0;
    for (std::size_t i = 0; i < count; ++i) {
      auto target = host_surface_index(parts[i], mapping.param);
      // a parameter that is not per part is one parameter whichever part is meant
      if (!target) target = host_surface_index(kNodalHostGlobalPart, mapping.param);
      if (!target) continue;
      if (std::find(done.begin(), done.begin() + done_count, *target) != done.begin() + done_count) continue;
      done[done_count++] = *target;
      const auto& spec = kNodalHostSurface[*target];
      const auto id = static_cast<pulp::state::ParamID>(spec.id);
      const auto current = state().get_value(id);
      if (!std::isfinite(current)) continue;
      const auto before = static_cast<int>(std::lround(current));
      const auto value = static_cast<float>(std::clamp(
          nodal_learn_apply(mapping, before, spec.minimum, spec.maximum, message),
          static_cast<int>(spec.minimum), static_cast<int>(spec.maximum)));
      if (value == current) continue;
      note_tag(learn_applied_[*target], value);
      state().set_value_rt(id, value);
      // The step travels along the parameter's links now, tagged as MIDI's, and
      // the scan of this parameter finds it already propagated.
      note_link_applied(*target, value);
      learn_applying_ = true;
      propagate_links(spec.part, static_cast<int16_t>(*target), current, value, true);
      learn_applying_ = false;
    }
  }

  // Audio thread. A change that did not come from MIDI Learn is told to the
  // controllers whose mappings ask for it, as absolute values. Like the source,
  // this follows the parameter of the first part and the global ones.
  void learn_feedback(std::size_t k, float value) {
    const auto& spec = kNodalHostSurface[k];
    if (spec.part != 0 && spec.part != kNodalHostGlobalPart) return;
    const auto& snapshot = learn_.audio_snapshot();
    const float range = static_cast<float>(spec.maximum - spec.minimum);
    const float normalized = range > 0.0f ? (value - static_cast<float>(spec.minimum)) / range : 0.0f;
    for (const auto& mapping : snapshot.preset.mappings) {
      if (mapping.feedback_targets == 0 || mapping.param != spec.source) continue;
      const auto message = nodal_learn_feedback(mapping, std::clamp(normalized, 0.0f, 1.0f));
      if (!message) continue;
      const pulp::midi::MidiEvent event{choc::midi::ShortMessage(message->a, message->b, message->c), 0, 0.0};
      if ((mapping.feedback_targets & kNodalLearnFeedbackHost) && midi_out_) midi_out_->add(event);
      if (mapping.feedback_targets & kNodalLearnFeedbackPhysical) physical_midi_.send_output(event);
    }
  }

  // The default mappings the original keeps between sessions.
  void load_default_midi_learn() {
    NodalLearnPreset preset;
    if (nodal_learn_load_preset(nodal_learn_default_file(), preset)) learn_.set_preset(std::move(preset));
  }
  void save_default_midi_learn() const {
    auto preset = learn_.preset();
    if (preset.name.empty()) preset.name = "__default";
    (void)nodal_learn_save_preset(nodal_learn_default_file(), preset);
  }

  std::optional<std::size_t> host_surface_index(uint8_t part, std::string_view source) const {
    for (std::size_t t = 0; t < kNodalHostSurface.size(); ++t)
      if (kNodalHostSurface[t].part == part && kNodalHostSurface[t].source == source) return t;
    return std::nullopt;
  }

  // A step of a linked parameter on `part` moves the same parameter of every
  // part it reaches by the same amount, inside their range, all in this call.
  // The targets are written to the host surface, which the audio thread then
  // sends to the device and the host the way a host edit of that part goes.
  // `audio_thread` selects the real-time write.
  void propagate_links(uint8_t part, int16_t k, float before, float after, bool audio_thread) {
    if (k < 0 || part >= 4 || !std::isfinite(before) || !std::isfinite(after) ||
        before == after)
      return;
    const auto source = kNodalHostSurface[static_cast<std::size_t>(k)].source;
    auto& regions = store_context_->regions;
    // The step was reported here, so the audio thread's scan of it must not
    // report it again, whether or not the parameter has links by then.
    if (!audio_thread) note_link_applied(static_cast<std::size_t>(k), after);
    if (!regions.link_target_mask(part, source)) return;
    const auto read = [&](uint8_t p) -> std::optional<int> {
      const auto t = host_surface_index(p, source);
      if (!t) return std::nullopt;
      const auto value = state().get_value(static_cast<pulp::state::ParamID>(kNodalHostSurface[*t].id));
      return std::isfinite(value) ? std::optional<int>(static_cast<int>(std::lround(value)))
                                  : std::nullopt;
    };
    const auto plan = regions.plan_link_propagation(source, part, static_cast<int>(std::lround(before)),
                                                    static_cast<int>(std::lround(after)), read);
    for (std::size_t i = 0; i < plan.count; ++i) {
      const auto t = host_surface_index(plan.writes[i].part, source);
      if (!t) continue;
      const auto& target = kNodalHostSurface[*t];
      const auto id = static_cast<pulp::state::ParamID>(target.id);
      const auto bounded = std::clamp(static_cast<float>(plan.writes[i].value),
                                      static_cast<float>(target.minimum),
                                      static_cast<float>(target.maximum));
      note_link_applied(*t, bounded);
      if (learn_applying_) note_tag(learn_applied_[*t], bounded);
      if (audio_thread) state().set_value_rt(id, bounded);
      else state().set_value(id, bounded);
    }
  }

  // Audio thread. A change the audio thread notices on a parameter that has
  // links propagates unless it already did, on the UI thread or earlier.
  void mirror_linked_step(uint8_t part, int16_t k, float before, float after) {
    if (k < 0 || !std::isfinite(before) || !std::isfinite(after) || before == after) return;
    if (consume_link_applied(static_cast<std::size_t>(k), after)) return;
    propagate_links(part, k, before, after, true);
  }

  void mirror_out_mode() {
    const auto& routing = nodal_host_routing();
    if (routing.of_out_mode < 0 || out_mode_ab_index_ < 0 || out_mode_cd_index_ < 0) return;
    const auto base = 100 + kNodalUiManifest.size();
    const auto ab = static_cast<int>(std::lround(state().get_value(
        static_cast<pulp::state::ParamID>(base + static_cast<std::size_t>(out_mode_ab_index_)))));
    const auto cd = static_cast<int>(std::lround(state().get_value(
        static_cast<pulp::state::ParamID>(base + static_cast<std::size_t>(out_mode_cd_index_)))));
    mirror_to_host(routing.of_out_mode, static_cast<float>((ab & 0x0f) | ((cd & 0x0f) << 4)));
  }

  // Audio thread. Apply host writes to the host-visible surface. A value seen
  // for the first time after construction or a restore is adopted rather
  // than applied: the emulator blob, not a default or a pre-restore value,
  // is the authority until the next snapshot refreshes the surface.
  void scan_host_surface(uint8_t selected_part) {
    const auto& routing = nodal_host_routing();
    const auto base = 100 + kNodalUiManifest.size();
    // The host-surface value is copied into the editor parameter here, a
    // block after the host wrote it. Keep the host's write time on the editor
    // slot so a recall requested between the write and this block replaces it.
    std::size_t host_index = 0;
    const auto write_editor = [&](std::size_t id, float value) {
      const auto pid = static_cast<pulp::state::ParamID>(id);
      if (state().get_value(pid) != value) {
        state().set_value_rt(pid, value);
        store_context_->revisions.date(static_cast<uint16_t>(id),
            store_context_->host_written_at[host_index].load(std::memory_order_acquire));
      }
    };
    for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k) {
      host_index = k;
      const auto& spec = kNodalHostSurface[k];
      const auto value = state().get_value(static_cast<pulp::state::ParamID>(spec.id));
      auto& last = last_host_values_[k];
      if (std::isnan(last)) { last = value; continue; }
      if (std::isfinite(last) && std::abs(value - last) < 0.5f) continue;
      const auto previous = last;
      last = value;
      if (!consume_tag(learn_applied_[k], value)) learn_feedback(k, value);
      const auto& route = routing.routes[k];
      const auto raw = static_cast<int>(std::lround(value));
      switch (route.kind) {
        case NodalHostRoute::Kind::Ui:
          if (spec.part == selected_part) {
            write_editor(100 + route.index, value);
          } else {
            push_ui_control(spec.part, route.index, value,
                            store_context_->host_written_at[k].load(std::memory_order_acquire));
            host_direct_writes_.push_back(k);
            mirror_linked_step(spec.part, static_cast<int16_t>(k), previous, value);
          }
          break;
        case NodalHostRoute::Kind::Ring:
          if (spec.part == selected_part) {
            write_editor(base + kNodalPerformanceManifest.size() + 2, raw ? 1.0f : 0.0f);
          } else {
            part_control_events_.push_back({spec.part, 35, static_cast<uint8_t>(raw ? 1 : 0),
                                            synthLib::MidiEventSource::Editor,
                                            NodalPartControlKind::PackedRing, 0,
                                            store_context_->host_written_at[k].load(std::memory_order_acquire)});
            host_direct_writes_.push_back(k);
            mirror_linked_step(spec.part, static_cast<int16_t>(k), previous, raw ? 1.0f : 0.0f);
          }
          break;
        case NodalHostRoute::Kind::Performance:
          write_editor(base + route.index, value);
          break;
        case NodalHostRoute::Kind::SelectedPart:
          write_editor(base + kNodalPerformanceManifest.size(), value);
          break;
        case NodalHostRoute::Kind::SlotActive:
          write_editor(base + kNodalPerformanceManifest.size() + 3 + route.index, raw ? 1.0f : 0.0f);
          break;
        case NodalHostRoute::Kind::OutMode:
          if (out_mode_ab_index_ >= 0 && out_mode_cd_index_ >= 0) {
            write_editor(base + static_cast<std::size_t>(out_mode_ab_index_),
                         static_cast<float>(std::min(raw & 0x0f, 3)));
            write_editor(base + static_cast<std::size_t>(out_mode_cd_index_),
                         static_cast<float>(std::min((raw >> 4) & 0x0f, 4)));
          }
          break;
        case NodalHostRoute::Kind::Multi:
          performance_events_.push_back({static_cast<uint8_t>(kNodalMultiRouteBase + route.index),
                                         static_cast<uint8_t>(std::clamp(raw, 0, 255))});
          host_direct_writes_.push_back(k);
          break;
        case NodalHostRoute::Kind::None:
          break;
      }
    }
  }

  // Main thread. The editor wrote an editor parameter; update the matching
  // host-visible parameter at once so a host recording the editor's gesture
  // sees begin, value and end on the parameter it lists.
  void mirror_editor_write_to_host(pulp::state::ParamID internal_id, float value, uint8_t part) {
    const auto k = host_index_for_editor_parameter(internal_id, part);
    if (k < 0) return;
    const auto& spec = kNodalHostSurface[static_cast<std::size_t>(k)];
    const auto bounded = std::clamp(std::round(value), static_cast<float>(spec.minimum),
                                    static_cast<float>(spec.maximum));
    state().set_value(static_cast<pulp::state::ParamID>(spec.id), bounded);
  }

  int16_t host_index_for_editor_parameter(pulp::state::ParamID id, uint8_t part) const {
    const auto& routing = nodal_host_routing();
    const auto base = 100 + kNodalUiManifest.size();
    part = std::min<uint8_t>(part, 3);
    if (id >= 100 && id < base) return routing.of_ui[id - 100][part];
    if (id >= base && id < base + kNodalPerformanceManifest.size()) {
      const auto i = id - base;
      if (static_cast<int>(i) == out_mode_ab_index_ || static_cast<int>(i) == out_mode_cd_index_)
        return routing.of_out_mode;
      return routing.of_performance[i];
    }
    const auto tail = base + kNodalPerformanceManifest.size();
    if (id == tail) return routing.of_selected_part;
    if (id == tail + 2) return routing.of_ring[part];
    if (id >= tail + 3 && id < tail + 7) return routing.of_slot_active[id - tail - 3];
    return -1;
  }

  // True when the emulator holds a byte outside the parameter's range and the
  // store already shows it clamped. The original keeps such a byte (a Slot
  // MIDI channel of 0xFF stays 0xFF); re-sending the clamped value would
  // overwrite it, so the comparison cache adopts the stored value instead.
  // In-range values keep the ordinary re-emit-after-restore behaviour.
  bool holds_clamped(pulp::state::ParamID id, float device_value) {
    const auto* info = state().info(id);
    if (!info || !std::isfinite(device_value)) return false;
    const auto clamped = std::clamp(device_value, info->range.min, info->range.max);
    return clamped != device_value && state().get_value(id) == clamped;
  }

  // After a host restore the next block re-emits every editor control. Skip
  // the ones whose emulator byte is out of range but shown clamped.
  void adopt_clamped_restore_caches(std::span<const uint8_t> dsp) {
    const auto copied = nodal_copy_multi_state(dsp);
    if (!copied) return;
    const auto& multi = *copied;
    constexpr auto part_id = static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size());
    const auto selected = static_cast<uint8_t>(std::clamp(
        std::lround(state().get_value(part_id)), 0l, 3l));
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, multi, selected);
    for (std::size_t i = 0; i < last_values_.size(); ++i) {
      const auto id = static_cast<pulp::state::ParamID>(100 + i);
      if (holds_clamped(id, nodal_snapshot_single_value(single, kNodalUiManifest[i])))
        last_values_[i] = state().get_value(id);
    }
    for (std::size_t i = 0; i < last_performance_values_.size(); ++i) {
      const auto id = static_cast<pulp::state::ParamID>(100 + last_values_.size() + i);
      if (holds_clamped(id, nodal_snapshot_performance_value(multi, kNodalPerformanceManifest[i])))
        last_performance_values_[i] = state().get_value(id);
    }
  }

  void hydrate_initial_device_state(n2x::Device& device) {
    std::vector<uint8_t> bytes;
    if (!device.getState(bytes, synthLib::StateTypeGlobal) ||
        bytes.size() < n2x::g_multiDumpSize) return;
    n2x::State::MultiDump multi{};
    std::copy_n(bytes.begin(), std::min(bytes.size(), multi.size()), multi.begin());
    constexpr auto part_id = static_cast<pulp::state::ParamID>(
        100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size());
    const auto selected = static_cast<uint8_t>(std::clamp(
        std::lround(state().get_value(part_id)), 0l, 3l));
    n2x::State::SingleDump single{};
    n2x::State::extractSingleFromMulti(single, multi, selected);
    NodalStoreRevisionLedger::InternalUpdate internal(store_context_->revisions);
    const auto hydrate = [&](pulp::state::ParamID id, float value, float& cache) {
      // Only an exact untouched definition identity may adopt the emulator's
      // real initial value. A host edit wins; invalid cache retains its send
      // intent even when its explicit value equals the emulator's value.
      const auto result = bootstrap_state_.apply(state(), id, value);
      if (result.status == pulp::state::ConditionalParameterApplyStatus::Applied) {
        // The stored (range-clamped) value, so an out-of-range emulator byte
        // is never re-sent clamped on the first block.
        cache = state().get_value(id);
      } else if (holds_clamped(id, value)) {
        cache = state().get_value(id);
        const auto domain = id >= 100 && id < 100+kNodalUiManifest.size() || id == part_id+2
            ? selected : NodalAppliedState::global;
        publication_state_.record_publication(state(), id, result, domain, lifecycle_generation_);
      }
    };
    for (std::size_t i=0; i<last_values_.size(); ++i)
      hydrate(static_cast<pulp::state::ParamID>(100+i),
              nodal_snapshot_single_value(single, kNodalUiManifest[i]), last_values_[i]);
    for (std::size_t i=0; i<last_performance_values_.size(); ++i)
      hydrate(static_cast<pulp::state::ParamID>(100+last_values_.size()+i),
              nodal_snapshot_performance_value(multi,kNodalPerformanceManifest[i]),
              last_performance_values_[i]);
    const auto packed=n2x::State::getSingleParam(single,n2x::Sync,0);
    hydrate(part_id+2, static_cast<float>((packed>>1)&1), last_ring_mod_);
    for (std::size_t i=0;i<last_slot_active_.size();++i)
      hydrate(static_cast<pulp::state::ParamID>(part_id+3+i),
          static_cast<float>(n2x::State::getMultiParam(multi,
              static_cast<n2x::MultiParam>(n2x::SlotAChannelActive+i),0)),last_slot_active_[i]);
    // Selection itself is host intent and must not be overwritten by the
    // newly-created device. Send only if it differs from its actual part.
    last_selected_part_=static_cast<uint8_t>(n2x::State::getMultiParam(multi,n2x::SelectedChannel,0));
    // Host surface: a parameter nothing has written since definition adopts
    // the emulator's value for every part. One a host (or a restored
    // session) set is sent on the first block only when it differs from the
    // emulator, so a consistent restore re-sends nothing.
    std::array<n2x::State::SingleDump, 4> singles{};
    for (uint8_t part = 0; part < singles.size(); ++part)
      n2x::State::extractSingleFromMulti(singles[part], multi, part);
    for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k) {
      const auto& spec = kNodalHostSurface[k];
      const auto actual = nodal_host_source_value(multi, singles, spec);
      const auto& definition = host_definition_baselines_[k];
      if (definition) {
        const auto result = state().set_value_rt_if_baseline(*definition, actual);
        if (result.status == pulp::state::ConditionalParameterApplyStatus::Applied) {
          last_host_values_[k] = actual;
          continue;
        }
      }
      const auto current = state().get_value(static_cast<pulp::state::ParamID>(spec.id));
      last_host_values_[k] = std::abs(current - actual) < 0.5f
                                 ? current : -std::numeric_limits<float>::infinity();
    }
  }

  void reset_rml_midi_queue() noexcept {
    // prepare/release are called with the audio callback quiesced. The
    // production FrameDispatch adapter must also be destroyed before this
    // function runs: reset discards pending notes, but cannot retract a UI
    // pop that already linearized before reset. This ordering prevents an
    // event from the previous lifecycle reaching a reopened editor.
    rml_midi_queue_.reset();
  }

  void reset_admission_state() noexcept {
    admission_.reset(actions_, patch_request_.load(std::memory_order_acquire));
    momentary_cooldown_frames_ = 0;
  }

  NodalBootstrapState bootstrap_state_;
  std::vector<uint8_t> retained_dsp_;
  uint64_t lifecycle_generation_ = 0;
  bool lifecycle_capture_failed_ = false;
  NodalAppliedState publication_state_;
  NodalPhysicalMidi physical_midi_;
  std::shared_ptr<NodalStoreInstanceContext> store_context_;
  std::shared_ptr<NodalFocusTransport> focus_transport_ = std::make_shared<NodalFocusTransport>();
  std::shared_ptr<const NodalFocusBindings> focus_bindings_ = std::make_shared<NodalFocusBindings>();
  pulp::state::ListenerToken focus_host_listener_;
  pulp::state::ListenerToken host_forward_listener_;
  bool (*focus_host_predicate_)() noexcept = nullptr;
  bool focus_host_registered_ = false;
  std::vector<pulp::state::ListenerToken> store_listener_tokens_;
#if defined(NODAL_PATCH_MANAGER)
  // before bridge_: its worker routes through this until the bridge is gone
  std::unique_ptr<NodalProgramChangeRouting> program_change_routing_ =
      std::make_unique<NodalProgramChangeRouting>();
#endif
  // Declared before bridge_ so it outlives every worker that reads it.
  NodalWorkgroupPublication workgroup_publication_;
  std::unique_ptr<NodalWorkerBridge> bridge_;
  NodalPullRate pull_rate_;
  NodalOutputGain output_gain_;
  NodalPanicScheduler panic_;
  // The original's MIDI routing matrix (per instance, MiRM in the state).
  NodalRoutingMatrix routing_;
  std::size_t host_midi_count_ = 0;
  std::optional<synthLib::DeviceCreateParams> device_params_;
  std::atomic<bool> reboot_busy_{false};
  std::atomic<uint32_t> reboot_count_{0};
  std::thread reboot_thread_;
#if NODAL_TEST_HOOKS
  std::array<std::pair<std::string, uint64_t>, 8> test_actions_{};
  std::size_t test_action_count_ = 0;
  bool test_actions_parsed_ = false;
  uint64_t test_block_ = 0;
#endif
  // Latency blocks: the user's configured default (the original keeps
  // "latencyBlocks" in its config), not part of a state.
  std::atomic<uint32_t> latency_blocks_{nodal_configured_latency_blocks()};
  uint32_t max_block_frames_ = 0;
  int last_reported_latency_ = -1;
  // Initialised from the user's configured default, as the original reads
  // "resamplerMode" from its config before any state is loaded.
  std::atomic<uint8_t> resampler_mode_{static_cast<uint8_t>(nodal_configured_resampler_mode())};
#if defined(NODAL_PATCH_MANAGER)
  std::unique_ptr<NodalPatchManager> patch_manager_;

  void create_patch_manager() {
    NodalPatchManager::Hooks hooks;
    hooks.current_part = [this] { return static_cast<uint32_t>(rml_selected_part()); };
    // With a locked region a program change loads through the editor's own
    // activation, which keeps the locked values.
    hooks.can_load_directly = [this](uint32_t part) {
      return !store_context_->regions.has_locked_regions(static_cast<uint8_t>(part));
    };
    hooks.activate = [this](const std::vector<uint8_t>& sysex, uint32_t part,
                            const pluginLib::patchDB::PatchPtr& patch) {
      return request_database_activation(sysex, part, patch);
    };
    hooks.current_dump = [this](std::vector<uint8_t>& out, uint32_t part, bool multi) {
      if (!bridge_ || part >= 4) return false;
      const auto state = bridge_->get_state();
      if (state.size() < n2x::g_multiDumpSize) return false;
      n2x::State::MultiDump dump{};
      std::copy_n(state.begin(), std::min(state.size(), dump.size()), dump.begin());
      // n2x's patch manager asks its controller, whose values already hold a host's newest edit. The device
      // takes an edit only when audio renders, so a DAW that is stopped would store the patch without it:
      // fold the edits the device has not acknowledged yet into the copy, as the editor's own Store does
      // (capture_store_state). The editor's parameters are those of the selected part. An edit made before
      // the latest recall is not one: the recall replaces it (recall_edit_clock).
      if (store_context_) {
        const auto selected = store_context_->selection.part.load(std::memory_order_acquire);
        const auto recall_clock = store_context_->recall_edit_clock.load(std::memory_order_acquire);
        constexpr auto end = static_cast<uint16_t>(100 + kNodalUiManifest.size() + kNodalPerformanceManifest.size() + 7);
        for (uint16_t id = 100; id < end; ++id) {
          if (store_context_->revisions.revision(id) <= store_context_->revisions.acknowledged(id)) continue;
          if (store_context_->revisions.marked_at(id) <= recall_clock) continue;
          (void)nodal_patch_parameter(dump, id, this->state().get_value(static_cast<pulp::state::ParamID>(id)), selected);
        }
      }
      if (multi) {
        out.assign(dump.begin(), dump.begin() + n2x::g_multiDumpSize);
        return true;
      }
      // a whole single dump (header and F7, as n2x's Controller::createSingleDump builds it) holding the
      // part's data: extractSingleFromMulti copies the data only
      n2x::State::SingleDump single{};
      n2x::State::createDefaultSingle(single, 0, n2x::SingleDumpBankA);
      n2x::State::extractSingleFromMulti(single, dump, static_cast<uint8_t>(part));
      out.assign(single.begin(), single.begin() + n2x::g_singleDumpSize);
      return true;
    };
    hooks.get_config = [](const std::string& key, int fallback) { return nodal_patch_manager_config_get(key, fallback); };
    hooks.set_config = [](const std::string& key, int value) { nodal_patch_manager_config_set(key, value); };
    hooks.program_change_loaded = [this](const pluginLib::patchDB::PatchPtr& patch, uint32_t part) {
      // n2x's onPatchActivated: the part now holds `patch` (the worker already sent it)
      if (!patch || part >= 4) return;
      store_context_->selection.set(static_cast<uint8_t>(part), database_identity(patch->sysex, patch));
      if (part == static_cast<uint32_t>(rml_selected_part())) {
        std::scoped_lock lock(store_context_->patch_name_mutex);
        store_context_->active_patch_name = patch->getName();
      }
      request_nodal_patch_name_repaint(store_context_);
      // n2x's Editor::onPatchActivated in Program mode, after a program change loaded a single: the part
      // gets a channel (1 when it is Off) and the other parts on that channel are turned off, so MIDI on it
      // reaches this part only. The original's editor does this, so only while one shows the patch manager.
      if (program_mode_.load(std::memory_order_acquire) && patch->sysex.size() != n2x::g_multiDumpSize &&
          patch_manager_ && patch_manager_->getUi())
        apply_program_channel_policy_to_parameters(static_cast<uint8_t>(part));
    };
    patch_manager_ = std::make_unique<NodalPatchManager>(NodalPatchManager::data_folder(), std::move(hooks),
                                                         program_change_routing_.get());
  }

  // The part channels as nodal_apply_program_channel_policy sets them in a multi dump, through the
  // parameters, as an edit in the editor would.
  void apply_program_channel_policy_to_parameters(uint8_t part) {
    static constexpr std::array<std::string_view, 4> channels{"PerfMidiChannelA", "PerfMidiChannelB",
                                                             "PerfMidiChannelC", "PerfMidiChannelD"};
    if (part >= channels.size()) return;
    auto current = rml_read_parameter(channels[part]).value_or(0);
    if (current == 16) {
      (void)rml_write_parameter(channels[part], 0);
      current = 0;
    }
    for (uint8_t other = 0; other < channels.size(); ++other)
      if (other != part && rml_read_parameter(channels[other]).value_or(-1) == current)
        (void)rml_write_parameter(channels[other], 16);
  }

  // The Store identity of a patch from the database: an imported file (user
  // banks move to the database's LocalStorage sources with the menus).
  static NodalStoreSelection database_identity(const std::vector<uint8_t>& sysex,
                                               const pluginLib::patchDB::PatchPtr& patch) {
    const auto performance = n2x::State::isMultiDump(sysex);
    const auto source = patch->source.lock();
    std::vector<std::string> categories, tags;
    for (const auto& t : patch->getTags(pluginLib::patchDB::TagType::Category).getAdded()) categories.push_back(t);
    for (const auto& t : patch->getTags(pluginLib::patchDB::TagType::Tag).getAdded()) tags.push_back(t);
    const std::filesystem::path path = source ? std::filesystem::path(source->name) : std::filesystem::path{};
    return NodalStoreSelection{
        path, NodalStorePatch{sysex[n2x::IdxMsgSpec], performance, patch->getName(), sysex},
        NodalStoreSelectionKind::ImportedFile, path.filename().string(), categories, tags, false};
  }

  // Hands the dump to the worker through the instance mailbox and the same
  // patch-request publication the browser rows use.
  bool request_database_activation(const std::vector<uint8_t>& sysex, uint32_t part,
                                   const pluginLib::patchDB::PatchPtr& patch) {
    if (!nodal_valid_preset_dump(sysex) || part >= 4) return false;
    NodalStoreInstanceContext::DatabaseActivation activation;
    activation.sysex = sysex;
    activation.part = static_cast<uint8_t>(part);
    const auto name = patch->getName();
    activation.identity = database_identity(sysex, patch);
    {
      std::scoped_lock lock(store_context_->db_activation_mutex);
      store_context_->db_activation = std::move(activation);
    }
    {
      std::scoped_lock lock(store_context_->patch_name_mutex);
      store_context_->active_patch_name = name;
    }
    request_nodal_patch_name_repaint(store_context_);
    const auto previous = patch_request_.load(std::memory_order_relaxed);
    store_context_->recall_edit_clock.store(store_context_->revisions.clock(),
                                            std::memory_order_release);
    patch_request_.store(nodal_encode_patch_request((previous >> 32) + 1, kNodalPatchActionDatabase,
                                                    program_mode_.load(std::memory_order_acquire)),
                         std::memory_order_release);
    return true;
  }
#endif
  std::array<LinkAppliedTag, kNodalHostSurface.size()> link_applied_{};
  std::array<float, kNodalUiManifest.size()> last_values_{};
  std::array<float, kNodalPerformanceManifest.size()> last_performance_values_{};
  float last_ring_mod_ = -std::numeric_limits<float>::infinity();
  std::array<float, 4> last_slot_active_{};
  std::vector<synthLib::SMidiEvent> control_events_;
  std::vector<NodalPerformanceEvent> performance_events_;
  std::vector<NodalPartControlEvent> part_control_events_;
  std::vector<NodalPatchEvent> patch_events_;
  std::vector<NodalStoreEventRevision> store_revisions_;
  std::size_t momentary_cooldown_frames_ = 0;
  std::size_t momentary_cooldown_host_frames_ = 0;
  nodal::admission::Transaction admission_;
  std::atomic<uint64_t> patch_request_{0};
  NodalRmlMidiNoteQueue<> rml_midi_queue_;
  std::atomic<uint32_t> actions_{0};
  std::atomic<bool> vm_map_mode_{false};
  std::atomic<bool> program_mode_{true};
  uint8_t last_selected_part_ = 0xff;
  float last_master_volume_ = -std::numeric_limits<float>::infinity();
  // Last applied host-surface values. NaN adopts the next observed value
  // without applying it; -infinity forces the next value to be applied.
  std::array<float, kNodalHostSurface.size()> last_host_values_ = [] {
    std::array<float, kNodalHostSurface.size()> values{};
    values.fill(std::numeric_limits<float>::quiet_NaN());
    return values;
  }();
  std::array<std::optional<pulp::state::ParameterFeedbackBaseline>, kNodalHostSurface.size()>
      host_definition_baselines_{};
  std::vector<std::size_t> host_direct_writes_ = [] {
    std::vector<std::size_t> writes;
    writes.reserve(kNodalHostSurface.size());
    return writes;
  }();
  static constexpr int out_mode_ab_index_ = kNodalOutModeAbIndex;
  static constexpr int out_mode_cd_index_ = kNodalOutModeCdIndex;
  NodalFeedbackWatermarks<kNodalUiManifest.size(), kNodalPerformanceManifest.size()>
      feedback_watermarks_;
};

void configure_native_nodal_focus_origin(pulp::format::Processor& processor,
                                         bool (*predicate)() noexcept) {
  static_cast<NativeNodalProcessor&>(processor).set_focus_host_predicate(predicate);
}

std::unique_ptr<pulp::format::Processor> create_native_nodal_proof() {
  return std::make_unique<NativeNodalProcessor>();
}
}  // namespace pulp_importer_native_nodal
