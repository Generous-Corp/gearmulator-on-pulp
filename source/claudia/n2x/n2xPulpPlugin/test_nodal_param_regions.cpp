#include "nodal_midi_state.hpp"
#include "nodal_region_menu.hpp"
#include "nodal_test_require.hpp"

#include <set>
#include <string>
#include <vector>

using namespace pulp_importer_native_nodal;

namespace {
n2x::State::MultiDump default_multi() {
  n2x::State::MultiDump multi{};
  n2x::State::createDefaultMulti(multi, n2x::MultiDumpBankA);
  return multi;
}

n2x::State::SingleDump single_of(const n2x::State::MultiDump& multi, uint8_t part) {
  n2x::State::SingleDump single{};
  n2x::State::extractSingleFromMulti(single, multi, part);
  return single;
}

int value_of(const n2x::State::MultiDump& multi, uint8_t part, std::string_view name) {
  const auto value = nodal_read_param(single_of(multi, part), name);
  NODAL_REQUIRE(value.has_value());
  return *value;
}

void set_value(n2x::State::MultiDump& multi, uint8_t part, std::string_view name, int value) {
  auto single = single_of(multi, part);
  NODAL_REQUIRE(nodal_write_param(single, name, value));
  n2x::State::copySingleToMulti(multi, single, part);
}

std::size_t region(std::string_view id) {
  const auto index = nodal_region_index(id);
  NODAL_REQUIRE(index.has_value());
  return *index;
}

std::vector<std::string> labels(const NodalMenuModel& menu) {
  std::vector<std::string> result;
  for (const auto& item : menu) result.push_back(item.separator ? "---" : item.label);
  return result;
}

const NodalMenuItem& find(const NodalMenuModel& menu, std::string_view label) {
  for (const auto& item : menu)
    if (item.label == label) return item;
  std::fprintf(stderr, "no menu entry '%.*s'\n", static_cast<int>(label.size()), label.data());
  std::abort();
}

void test_regions() {
  NODAL_REQUIRE(kNodalRegions.size() == 12);
  std::vector<std::string_view> ids;
  for (const auto i : nodal_regions_by_id()) ids.push_back(kNodalRegions[i].id);
  NODAL_REQUIRE((ids == std::vector<std::string_view>{"amp", "ampEnv", "filter", "filterEnv", "lfoA",
                                                      "lfoB", "mod", "modEnv", "oscA", "oscB",
                                                      "oscCommon", "patch"}));
  NODAL_REQUIRE(nodal_regions_of_parameter("Mix").size() == 1);
  NODAL_REQUIRE(kNodalRegions[nodal_regions_of_parameter("Mix")[0]].id == "amp");
  NODAL_REQUIRE(nodal_regions_of_parameter("MasterVolume").empty());
  // Every region parameter is a real parameter this build can read and write.
  auto single = single_of(default_multi(), 0);
  for (const auto& spec : kNodalRegions)
    for (const auto name : spec.params) {
      NODAL_REQUIRE(nodal_read_param(single, name).has_value());
      const auto before = *nodal_read_param(single, name);
      NODAL_REQUIRE(nodal_write_param(single, name, before));
      NODAL_REQUIRE(nodal_read_param(single, name) == before);
    }
}

void test_packed_bits() {
  auto single = single_of(default_multi(), 0);
  NODAL_REQUIRE(nodal_write_param(single, "Sync", 1));
  NODAL_REQUIRE(nodal_write_param(single, "Distortion", 1));
  NODAL_REQUIRE(nodal_read_param(single, "Sync") == 1);
  NODAL_REQUIRE(nodal_read_param(single, "RingMod") == 0);
  NODAL_REQUIRE(nodal_read_param(single, "Distortion") == 1);
  NODAL_REQUIRE(nodal_write_param(single, "RingMod", 1));
  NODAL_REQUIRE(nodal_write_param(single, "Sync", 0));
  NODAL_REQUIRE(nodal_read_param(single, "Sync") == 0);
  NODAL_REQUIRE(nodal_read_param(single, "RingMod") == 1);
  NODAL_REQUIRE(nodal_read_param(single, "Distortion") == 1);
}

void test_locks_keep_values_on_load() {
  NodalRegionState state;
  auto before = default_multi();
  auto loaded = default_multi();
  set_value(before, 1, "O2Pitch", 90);
  set_value(before, 1, "Cutoff", 33);
  set_value(before, 1, "Sync", 1);
  set_value(before, 1, "Distortion", 1);
  set_value(loaded, 1, "O2Pitch", 10);
  set_value(loaded, 1, "Cutoff", 100);
  set_value(loaded, 1, "Sync", 0);
  set_value(loaded, 1, "Distortion", 0);
  set_value(loaded, 2, "O2Pitch", 11);

  NODAL_REQUIRE(!state.has_locked_regions(1));
  NODAL_REQUIRE(state.lock_region(1, region("oscB")));
  NODAL_REQUIRE(state.lock_region(1, region("oscCommon")));
  NODAL_REQUIRE(state.has_locked_regions(1) && !state.has_locked_regions(0));
  NODAL_REQUIRE(state.is_parameter_locked(1, "Sync") && !state.is_parameter_locked(1, "Cutoff"));
  NODAL_REQUIRE(!state.is_parameter_locked(2, "O2Pitch"));

  auto result = loaded;
  nodal_keep_locked_values(result, before, state, uint8_t{1});
  NODAL_REQUIRE(value_of(result, 1, "O2Pitch") == 90);          // locked: kept
  NODAL_REQUIRE(value_of(result, 1, "Sync") == 1);              // locked, packed: kept
  NODAL_REQUIRE(value_of(result, 1, "Cutoff") == 100);          // not locked: the patch's
  NODAL_REQUIRE(value_of(result, 1, "Distortion") == 0);        // in the filter region: the patch's
  NODAL_REQUIRE(value_of(result, 2, "O2Pitch") == 11);          // another part: the patch's

  // A performance changes every part, so every part's locks apply.
  NODAL_REQUIRE(state.lock_region(2, region("oscB")));
  auto performance = loaded;
  nodal_keep_locked_values(performance, before, state, std::nullopt);
  NODAL_REQUIRE(value_of(performance, 1, "O2Pitch") == 90);
  NODAL_REQUIRE(value_of(performance, 2, "O2Pitch") == value_of(before, 2, "O2Pitch"));

  // A single loaded onto part 0 leaves part 1's locks out of it.
  auto single_load = loaded;
  nodal_keep_locked_values(single_load, before, state, uint8_t{0});
  NODAL_REQUIRE(value_of(single_load, 1, "O2Pitch") == 10);

  // Unlocking a region releases its values; another region still holding a
  // parameter keeps it locked.
  NODAL_REQUIRE(state.unlock_region(1, region("oscB")));
  NODAL_REQUIRE(!state.is_parameter_locked(1, "O2Pitch"));
  NODAL_REQUIRE(state.is_parameter_locked(1, "Sync"));
  NODAL_REQUIRE(!state.unlock_region(1, region("oscB")));
  NODAL_REQUIRE(!state.lock_region(4, region("oscB")));
}

void test_links() {
  NodalRegionState state;
  NODAL_REQUIRE(!state.has_links());
  std::vector<std::string_view> linked;
  NODAL_REQUIRE(state.link_region(region("filter"), 0, 1, &linked));
  NODAL_REQUIRE(linked.size() == 7);
  NODAL_REQUIRE(state.has_links());
  NODAL_REQUIRE(state.is_region_linked(region("filter"), 0, 1));
  NODAL_REQUIRE(!state.is_region_linked(region("filter"), 1, 0));
  NODAL_REQUIRE(!state.link_region(region("filter"), 0, 1));       // already linked
  NODAL_REQUIRE(!state.link_region(region("filter"), 1, 0));       // the opposite direction
  NODAL_REQUIRE(!state.link_region(region("filter"), 2, 2));
  NODAL_REQUIRE(state.link_targets(0, "Cutoff") == std::vector<uint8_t>{1});
  NODAL_REQUIRE(state.link_targets(1, "Cutoff").empty());
  NODAL_REQUIRE(state.link_targets(0, "Mix").empty());
  NODAL_REQUIRE(state.parameter_link_state(0, "Cutoff") == NodalRegionState::kLinkSource);
  NODAL_REQUIRE(state.parameter_link_state(1, "Cutoff") == NodalRegionState::kLinkTarget);
  NODAL_REQUIRE(state.region_link_state(region("filter"), 0) == NodalRegionState::kLinkSource);
  NODAL_REQUIRE(state.region_link_state(region("filter"), 2) == NodalRegionState::kLinkNone);
  NODAL_REQUIRE(state.region_links().size() == 1);

  // A second destination, and a single parameter on its own.
  NODAL_REQUIRE(state.link_region(region("filter"), 0, 2));
  NODAL_REQUIRE((state.link_targets(0, "Cutoff") == std::vector<uint8_t>{1, 2}));
  NODAL_REQUIRE(state.link_parameter("Mix", 0, 3));
  NODAL_REQUIRE(state.link_targets(0, "Mix") == std::vector<uint8_t>{3});
  NODAL_REQUIRE(!state.link_parameter("Mix", 3, 0));
  NODAL_REQUIRE(!state.link_parameter("NoSuchParameter", 0, 3));
  NODAL_REQUIRE(state.unlink_parameter("Mix", 0, 3));
  NODAL_REQUIRE(!state.unlink_parameter("Mix", 0, 3));

  // A chain is fine, and so is a longer ring; only the direct reverse of a
  // link is refused.
  NODAL_REQUIRE(state.link_parameter("Mix", 0, 1));
  NODAL_REQUIRE(state.link_parameter("Mix", 1, 2));
  NODAL_REQUIRE(!state.link_parameter("Mix", 1, 0));
  NODAL_REQUIRE(!state.link_parameter("Mix", 2, 1));
  NODAL_REQUIRE(state.link_parameter("Mix", 2, 0));
  NODAL_REQUIRE(state.link_target_mask(1, "Mix") == 0b100);
  NODAL_REQUIRE(state.link_target_mask(2, "Mix") == 0b1);
  NODAL_REQUIRE(state.unlink_parameter("Mix", 2, 0));
  NODAL_REQUIRE(state.unlink_parameter("Mix", 0, 1));
  NODAL_REQUIRE(state.unlink_parameter("Mix", 1, 2));

  NODAL_REQUIRE(state.unlink_region(region("filter"), 0, 1));
  NODAL_REQUIRE(state.link_targets(0, "Cutoff") == std::vector<uint8_t>{2});
  NODAL_REQUIRE(state.unlink_region(region("filter"), 0, 2));
  NODAL_REQUIRE(!state.has_links());
  NODAL_REQUIRE(!state.unlink_region(region("filter"), 0, 2));
}

void test_propagation() {
  // Values of the parts, as the plan reads them.
  std::array<int, 4> values{10, 20, 30, 40};
  const auto read = [&](uint8_t p) -> std::optional<int> { return values[p]; };
  const auto apply = [&](const NodalRegionState::LinkPlan& plan) {
    for (std::size_t i = 0; i < plan.count; ++i) values[plan.writes[i].part] = plan.writes[i].value;
  };

  NodalRegionState state;
  NODAL_REQUIRE(state.plan_link_propagation("Cutoff", 0, 10, 15, read).count == 0);  // no links
  // A chain moves every part it reaches, by the same step, in one plan.
  NODAL_REQUIRE(state.link_parameter("Cutoff", 0, 1));
  NODAL_REQUIRE(state.link_parameter("Cutoff", 1, 2));
  values[0] = 15;
  auto plan = state.plan_link_propagation("Cutoff", 0, 10, 15, read);
  NODAL_REQUIRE(plan.count == 2);
  apply(plan);
  NODAL_REQUIRE((values == std::array<int, 4>{15, 25, 35, 40}));
  // A step that would leave the range is clamped, and a clamped part that does
  // not move passes nothing on.
  values = {0, 126, 127, 40};
  values[0] = 5;
  plan = state.plan_link_propagation("Cutoff", 0, 0, 5, read);
  apply(plan);
  NODAL_REQUIRE((values == std::array<int, 4>{5, 127, 127, 40}));
  values = {0, 127, 20, 40};
  values[0] = 5;
  plan = state.plan_link_propagation("Cutoff", 0, 0, 5, read);
  NODAL_REQUIRE(plan.count == 0);

  // A ring 0 -> 1 -> 2 -> 0: the step comes back round to the source once and
  // stops there, because the source's own propagation is still running. The
  // source takes the echo; nothing runs for ever.
  NODAL_REQUIRE(state.link_parameter("Cutoff", 2, 0));
  values = {10, 20, 30, 40};
  values[0] = 15;
  plan = state.plan_link_propagation("Cutoff", 0, 10, 15, read);
  NODAL_REQUIRE(plan.count == 3);
  apply(plan);
  NODAL_REQUIRE((values == std::array<int, 4>{20, 25, 35, 40}));
  // The ring is re-entrant per source: a second edit does the same again.
  values[0] = 22;
  plan = state.plan_link_propagation("Cutoff", 0, 20, 22, read);
  apply(plan);
  NODAL_REQUIRE((values == std::array<int, 4>{24, 27, 37, 40}));
  // A part the reader cannot read is skipped.
  const auto no_part_one = [&](uint8_t p) -> std::optional<int> {
    return p == 1 ? std::nullopt : std::optional<int>(values[p]);
  };
  plan = state.plan_link_propagation("Cutoff", 0, 24, 30, no_part_one);
  NODAL_REQUIRE(plan.count == 0);
  // Another parameter is not linked.
  NODAL_REQUIRE(state.plan_link_propagation("Mix", 0, 1, 9, read).count == 0);
}

void test_persistence() {
  NodalRegionState saved;
  NODAL_REQUIRE(nodal_encode_region_links(saved).empty());
  saved.link_region(region("filter"), 0, 1);
  saved.link_region(region("amp"), 2, 3);
  saved.link_parameter("Portamento", 0, 2);   // parameter links are not saved
  saved.lock_region(0, region("oscA"));        // neither are locks
  const auto blob = nodal_encode_region_links(saved);
  NODAL_REQUIRE(!blob.empty());
  NodalRegionState restored;
  nodal_restore_region_links(restored, blob);
  NODAL_REQUIRE(restored.is_region_linked(region("filter"), 0, 1));
  NODAL_REQUIRE(restored.is_region_linked(region("amp"), 2, 3));
  NODAL_REQUIRE(restored.link_targets(0, "Cutoff") == std::vector<uint8_t>{1});
  NODAL_REQUIRE(restored.link_targets(0, "Portamento").empty());
  NODAL_REQUIRE(!restored.has_locked_regions(0));
  // The state envelope carries them, and an old state without them still loads.
  const std::vector<uint8_t> dsp(8, 1);
  const auto with = nodal_encode_midi_state(dsp, "", "", {}, {}, blob);
  NODAL_REQUIRE(with.has_value());
  const auto decoded = nodal_decode_midi_state(*with);
  NODAL_REQUIRE(decoded.error == NodalMidiStateError::None && decoded.links.size() == blob.size());
  const auto without = nodal_encode_midi_state(dsp, "", "");
  NODAL_REQUIRE(nodal_decode_midi_state(*without).links.empty());
  // A link to an unknown region or to a missing part is skipped; damage stops the restore.
  std::vector<uint8_t> odd{1,0,0,0, 3,0,0,0,'n','o','p', 0, 1};
  NodalRegionState skipped;
  nodal_restore_region_links(skipped, odd);
  NODAL_REQUIRE(!skipped.has_links());
  auto cut = blob;
  cut.resize(cut.size() - 3);
  NodalRegionState partial;
  nodal_restore_region_links(partial, cut);
  NODAL_REQUIRE(partial.is_region_linked(region("filter"), 0, 1) && !partial.is_region_linked(region("amp"), 2, 3));
}

void test_linked_value() {
  // The destination moves by the source's step, inside its own range.
  NODAL_REQUIRE(nodal_linked_value("Cutoff", 50, 10, 25) == 65);
  NODAL_REQUIRE(nodal_linked_value("Cutoff", 120, 10, 25) == 127);
  NODAL_REQUIRE(nodal_linked_value("Cutoff", 5, 25, 10) == 0);
  NODAL_REQUIRE(nodal_linked_value("O2Pitch", 118, 0, 10) == 120);
}

void test_clipboard() {
  auto multi = default_multi();
  set_value(multi, 0, "Cutoff", 77);
  set_value(multi, 0, "Resonance", 12);
  const auto filter = region("filter");
  const auto text = nodal_clipboard_text(single_of(multi, 0), filter);
  const auto data = nodal_clipboard_parse(text);
  NODAL_REQUIRE(data.plugin == "NodalRed2x" && data.region == "filter");
  NODAL_REQUIRE(data.values.size() == kNodalRegions[filter].params.size());
  NODAL_REQUIRE(data.values.at("Cutoff") == 77 && data.values.at("Resonance") == 12);
  NODAL_REQUIRE(data.values_by_region.at("filter").size() == 7);
  NODAL_REQUIRE(!data.empty());

  // A payload from the source plugin (its own field order and extra fields).
  const auto source = nodal_clipboard_parse(R"({
    "plugin": "NodalRed2x", "pluginVersion": "2.2.26", "pluginVersionNumber": 20226,
    "formatVersion": 1, "region": "ampEnv",
    "parameters": {"AmpEnvA": 1, "AmpEnvD": 2, "AmpEnvS": 3, "AmpEnvR": 4, "Unknown": 5}})");
  NODAL_REQUIRE(source.values.size() == 4);   // the unknown parameter is skipped
  NODAL_REQUIRE(source.values_by_region.at("ampEnv").size() == 4);

  // Other plugin, old version, wrong format, out-of-range value: not ours.
  const auto not_ours = [](const char* json) { return nodal_clipboard_parse(json).values.empty(); };
  NODAL_REQUIRE(not_ours(R"({"plugin":"Other","pluginVersionNumber":20226,"formatVersion":1,"parameters":{"Cutoff":1}})"));
  NODAL_REQUIRE(not_ours(R"({"plugin":"NodalRed2x","pluginVersionNumber":10000,"formatVersion":1,"parameters":{"Cutoff":1}})"));
  NODAL_REQUIRE(not_ours(R"({"plugin":"NodalRed2x","pluginVersionNumber":20226,"formatVersion":2,"parameters":{"Cutoff":1}})"));
  NODAL_REQUIRE(not_ours(R"({"plugin":"NodalRed2x","pluginVersionNumber":20226,"formatVersion":1,"parameters":{"Cutoff":128}})"));
  NODAL_REQUIRE(nodal_clipboard_parse("").empty());
  NODAL_REQUIRE(nodal_clipboard_parse("not json").empty());

  // The source writes its version number as a string; both spellings are read.
  const auto string_version = nodal_clipboard_parse(
      R"({"plugin":"NodalRed2x","pluginVersion":"2.2.26","pluginVersionNumber":"20226","formatVersion":1,
          "region":"ampEnv","parameters":{"AmpEnvA":1.0,"AmpEnvD":2.0}})");
  NODAL_REQUIRE(string_version.values.size() == 2 && string_version.values.at("AmpEnvD") == 2);
  NODAL_REQUIRE(nodal_clipboard_parse(R"({"plugin":"NodalRed2x","pluginVersionNumber":"10000","formatVersion":1,"parameters":{"Cutoff":1}})").values.empty());
  // What we write has the source's member order and its types: text version number, integer values.
  NODAL_REQUIRE(text.find("\"pluginVersionNumber\": \"20226\"") != std::string::npos);
  NODAL_REQUIRE(text.find("\"Cutoff\": 77") != std::string::npos && text.find("77.0") == std::string::npos);
  // Byte for byte what the installed original put on the clipboard for "Copy region 'LFO 1'" with these values
  // (captured from its pasteboard): CRLF line ends, the region's parameters in its order, integers.
  {
    auto lfo = default_multi();
    set_value(lfo, 0, "Lfo1Waveform", 0);
    set_value(lfo, 0, "Lfo1Dest", 0);
    set_value(lfo, 0, "Lfo1Level", 0);
    set_value(lfo, 0, "Lfo1Rate", 10);
    const std::string original =
        "{\r\n  \"plugin\": \"NodalRed2x\",\r\n  \"pluginVersion\": \"2.2.26\",\r\n  \"pluginVersionNumber\": \"20226\",\r\n"
        "  \"formatVersion\": 1,\r\n  \"region\": \"lfoA\",\r\n  \"parameters\": {\r\n    \"Lfo1Waveform\": 0,\r\n"
        "    \"Lfo1Dest\": 0,\r\n    \"Lfo1Level\": 0,\r\n    \"Lfo1Rate\": 10\r\n  }\r\n}";
    NODAL_REQUIRE(nodal_clipboard_text(single_of(lfo, 0), region("lfoA")) == original);
  }
  // The order of every region's parameters in the original's "Copy region" text (captured from its
  // pasteboard; "mod" has no control to right-click on the page): ours lists them the same way.
  {
    const std::vector<std::pair<std::string, std::vector<std::string>>> golden{
      {"oscA", {"FmDepth", "O1Waveform"}},
      {"oscB", {"O2Keytrack", "O2Waveform", "O2PitchFine", "O2Pitch"}},
      {"oscCommon", {"RingMod", "Sync", "PW"}},
      {"filter", {"Distortion", "FilterType", "FilterEnvAmount", "FilterVelocity", "Cutoff", "Resonance", "FilterKeytrack"}},
      {"filterEnv", {"FilterEnvS", "FilterEnvD", "FilterEnvR", "FilterEnvA"}},
      {"ampEnv", {"AmpEnvR", "AmpEnvS", "AmpEnvD", "AmpEnvA"}},
      {"modEnv", {"ModEnvLevel", "ModEnvD", "ModEnvA"}},
      {"lfoA", {"Lfo1Waveform", "Lfo1Dest", "Lfo1Level", "Lfo1Rate"}},
      {"lfoB", {"ArpRange", "Lfo2Dest", "Lfo2Rate"}},
      {"amp", {"Mix", "Gain"}},
      {"patch", {"OctaveShift", "Auto", "Unison", "VoiceMode", "Portamento"}},
    };
    const auto single = single_of(default_multi(), 0);
    for (const auto& [id, order] : golden) {
      const auto text = nodal_clipboard_text(single, region(id));
      size_t at = 0;
      for (const auto& name : order) {
        const auto found = text.find("\"" + name + "\":", at);
        NODAL_REQUIRE(found != std::string::npos);
        at = found + 1;
      }
    }
  }
  NODAL_REQUIRE(text.find("\"plugin\"") < text.find("\"pluginVersion\"") &&
                text.find("\"formatVersion\"") < text.find("\"region\"") &&
                text.find("\"region\"") < text.find("\"parameters\""));

  // A patch payload: the dump as hex pairs on one line, no parameters, and it reads back to the same bytes.
  const std::vector<uint8_t> dump{0xf0, 0x3e, 0x03, 0x00, 0x7f, 0xf7};
  NODAL_REQUIRE(nodal_sysex_to_text(dump) == "f0 3e 03 00 7f f7");
  const auto patch_text = nodal_patch_clipboard_text(dump);
  NODAL_REQUIRE(patch_text.find("\"sysex\": \"f0 3e 03 00 7f f7\"") != std::string::npos);
  NODAL_REQUIRE(patch_text.find("parameters") == std::string::npos && patch_text.find("region") == std::string::npos);
  const auto patch_data = nodal_clipboard_parse(patch_text);
  NODAL_REQUIRE(patch_data.plugin == "NodalRed2x" && patch_data.sysex == dump && patch_data.values.empty());
  NODAL_REQUIRE(nodal_patch_clipboard_text({}).empty());

  // Raw MIDI text, which the source also accepts.
  const auto raw = nodal_clipboard_parse("junk F0 01 02 7f f7 junk");
  NODAL_REQUIRE((raw.sysex == std::vector<uint8_t>{0xf0, 0x01, 0x02, 0x7f, 0xf7}));
  NODAL_REQUIRE(nodal_sysex_from_text("f0 01 2").empty());
  NODAL_REQUIRE(nodal_sysex_from_text("f7 01 f0").empty());
}

void test_parameter_menu() {
  NodalRegionState state;
  NodalMenuContext context;
  context.state = &state;
  context.part = 1;

  // Cutoff is in the filter region only; nothing is on the clipboard.
  auto menu = nodal_parameter_menu(context, "Cutoff");
  NODAL_REQUIRE((labels(menu) == std::vector<std::string>{
      "Lock region 'Filter'", "---", "Copy region 'Filter'", "---", "Parameter Links", "---",
      "MIDI Learn Mode"}));
  const auto& links = find(menu, "Parameter Links");
  NODAL_REQUIRE((labels(links.children) ==
                 std::vector<std::string>{"Region 'Filter'", "Parameter 'Cutoff'"}));
  NODAL_REQUIRE((labels(links.children[0].children) ==
                 std::vector<std::string>{"Link Part 1", "Link Part 3", "Link Part 4"}));

  // MIDI Learn follows the links: the mode toggles by its state, and a mapping can be cleared.
  NODAL_REQUIRE(find(menu, "MIDI Learn Mode").action.kind == NodalMenuAction::Kind::ToggleMidiLearn);
  context.midi_learn_mode = true;
  context.has_midi_mapping = true;
  menu = nodal_parameter_menu(context, "Cutoff");
  NODAL_REQUIRE((labels(menu) == std::vector<std::string>{
      "Lock region 'Filter'", "---", "Copy region 'Filter'", "---", "Parameter Links", "---",
      "Exit MIDI Learn Mode", "Clear MIDI Mapping"}));
  const auto& clear = find(menu, "Clear MIDI Mapping").action;
  NODAL_REQUIRE(clear.kind == NodalMenuAction::Kind::ClearMidiMapping && clear.parameter == "Cutoff" &&
                clear.part == 1);
  // one part: no links, but the mode and the mapping are still the parameter's
  auto single_part = context;
  single_part.part_count = 1;
  const auto single_labels = labels(nodal_parameter_menu(single_part, "Cutoff"));
  NODAL_REQUIRE(single_labels.size() >= 2 && single_labels[single_labels.size() - 2] == "Exit MIDI Learn Mode");
  context.midi_learn_mode = false;
  context.has_midi_mapping = false;

  // With a current value the menu also offers the similar-patch search, last.
  context.current_value = 77;
  menu = nodal_parameter_menu(context, "Cutoff");
  NODAL_REQUIRE(menu.back().label.rfind("Find similar Patches for parameter ", 0) == 0);
  NODAL_REQUIRE(menu.back().children.size() == 4 && menu.back().children[0].label.rfind("Exact Match (Value ", 0) == 0);
  NODAL_REQUIRE(menu.back().children[2].label == "-/+ 12");
  const auto& similar = menu.back().children[2].action;
  NODAL_REQUIRE(similar.kind == NodalMenuAction::Kind::FindSimilar && similar.value == 77 &&
                similar.offset_min == -12 && similar.offset_max == 12 && similar.parameter == "Cutoff");
  context.current_value.reset();
  NODAL_REQUIRE(menu.size() > nodal_parameter_menu(context, "Cutoff").size());

  // Mix belongs to the amp region.
  NODAL_REQUIRE(labels(nodal_parameter_menu(context, "Mix"))[0] == "Lock region 'Amplifier'");

  // Locked: the entry reverses.
  state.lock_region(1, region("filter"));
  menu = nodal_parameter_menu(context, "Cutoff");
  NODAL_REQUIRE(menu[0].label == "Unlock region 'Filter'");
  NODAL_REQUIRE(menu[0].action.kind == NodalMenuAction::Kind::UnlockRegion);

  // The clipboard holds the filter region: region paste and value paste.
  auto multi = default_multi();
  set_value(multi, 0, "Cutoff", 64);
  context.clipboard = nodal_clipboard_parse(nodal_clipboard_text(single_of(multi, 0), region("filter")));
  menu = nodal_parameter_menu(context, "Cutoff");
  const auto text = labels(menu);
  NODAL_REQUIRE(text.size() >= 8);
  NODAL_REQUIRE(find(menu, "Paste region 'Filter'").action.values.size() == 7);
  const auto value_text = nodal_parameter_text("Cutoff", 64);
  NODAL_REQUIRE(value_text.has_value());
  const auto paste_value = "Paste value '" + std::string(value_text->second) +
                           "' for parameter 'Cutoff'";
  NODAL_REQUIRE(find(menu, paste_value).action.values.at("Cutoff") == 64);
  // A region the clipboard only partly covers is not offered.
  auto partial = context;
  partial.clipboard.values_by_region["filter"].erase("Resonance");
  NODAL_REQUIRE(!labels(nodal_parameter_menu(partial, "Cutoff")).empty());
  for (const auto& item : nodal_parameter_menu(partial, "Cutoff"))
    NODAL_REQUIRE(item.label != "Paste region 'Filter'");
  // Mix is not in the filter region the clipboard holds: nothing to paste.
  for (const auto& item : nodal_parameter_menu(context, "Mix"))
    NODAL_REQUIRE(item.label.rfind("Paste", 0) != 0);

  // Linked parts are checked and unlink; the opposite direction warns.
  state.link_region(region("filter"), 1, 2);
  menu = nodal_parameter_menu(context, "Cutoff");
  const auto& region_parts = find(find(menu, "Parameter Links").children, "Region 'Filter'").children;
  NODAL_REQUIRE(!region_parts[0].checked && region_parts[1].checked);
  NODAL_REQUIRE(region_parts[1].action.kind == NodalMenuAction::Kind::UnlinkRegion);
  NODAL_REQUIRE(region_parts[1].action.other_part == 2);
  NodalMenuContext other = context;
  other.part = 2;
  menu = nodal_parameter_menu(other, "Cutoff");
  const auto& reverse = find(find(menu, "Parameter Links").children, "Region 'Filter'").children;
  NODAL_REQUIRE(reverse[1].action.kind == NodalMenuAction::Kind::OppositeLinkWarning);

  // One part: no links menu.
  context.part_count = 1;
  for (const auto& item : nodal_parameter_menu(context, "Cutoff"))
    NODAL_REQUIRE(item.label != "Parameter Links");
  NODAL_REQUIRE(nodal_parameter_menu(context, "NoSuchParameter").empty());
}

void test_general_menu() {
  NodalRegionState state;
  NodalMenuContext context;
  context.state = &state;
  context.part = 0;
  context.scale_percent = 150;
  state.lock_region(0, region("oscA"));

  auto menu = nodal_general_menu(context);
  NODAL_REQUIRE((labels(menu) == std::vector<std::string>{"GUI Scale", "---", "Lock Regions"}));
  context.can_copy_patch = true;
  menu = nodal_general_menu(context);
  NODAL_REQUIRE((labels(menu) == std::vector<std::string>{
      "GUI Scale", "---", "Lock Regions", "---", "Copy current Patch to Clipboard (Cmd+C)"}));
  const auto& scales = menu[0].children;
  NODAL_REQUIRE(scales.size() == 11);  // 400 % is a valid stored scale but not a menu entry
  const std::vector<std::string> source_scales{"50%", "65%", "75%", "85%", "100%", "125%",
                                               "150%", "175%", "200%", "250%", "300%"};
  for (std::size_t i = 0; i < source_scales.size(); ++i) {
    NODAL_REQUIRE(scales[i].label == source_scales[i]);
    NODAL_REQUIRE(scales[i].checked == (source_scales[i] == "150%"));
  }
  const auto& locks = find(menu, "Lock Regions").children;
  NODAL_REQUIRE(locks[0].label == "Unlock All" && locks[1].label == "Lock All" && locks[2].separator);
  NODAL_REQUIRE(locks.size() == 3 + kNodalRegions.size());
  NODAL_REQUIRE(locks[3].label == "Amplifier" && !locks[3].checked);
  NODAL_REQUIRE(find(locks, "Oscillator 1").checked);
  context.clipboard_has_patch = true;
  menu = nodal_general_menu(context);
  NODAL_REQUIRE(menu.back().label == "Replace current Patch from Clipboard (Cmd+V)");
}
}  // namespace

int main() {
  test_regions();
  test_packed_bits();
  test_locks_keep_values_on_load();
  test_links();
  test_linked_value();
  test_propagation();
  test_persistence();
  test_clipboard();
  test_parameter_menu();
  test_general_menu();
  std::puts("native_nodal_param_regions: PASS");
  return 0;
}
