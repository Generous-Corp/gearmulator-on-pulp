#include "nodal_preset_catalog.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

using namespace pulp_importer_native_nodal;

static int check(bool ok, const char* message) {
  if (!ok) std::cerr << message << '\n';
  return ok ? 0 : 1;
}

int main(int argc, char** argv) {
  const auto content_home = std::filesystem::temp_directory_path() /
      ("nodal-content-path-test-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  const auto canonical = content_home / "Documents/The Usual Suspects/NodalRed2x/presets";
  const auto legacy = content_home / "Library/Application Support/Pulp/Native Nodal Proof/Presets";
  std::filesystem::create_directories(legacy);
  if (check(nodal_resolve_preset_directory("", content_home) == legacy,
            "legacy-only library is not discoverable")) return 1;
  std::filesystem::create_directories(canonical);
  if (check(nodal_resolve_preset_directory("", content_home) == canonical,
            "installed source-product library must supersede stale proof fixtures")) return 1;
  if (check(nodal_resolve_preset_directory("/explicit-test-library", content_home) ==
                "/explicit-test-library", "explicit preset root lost priority")) return 1;
  const auto tus_root = content_home / "CustomData";
  const auto tus_presets = tus_root / "The Usual Suspects/NodalRed2x/presets";
  std::filesystem::create_directories(tus_presets);
  if (check(nodal_resolve_preset_directory("", content_home, tus_root) == tus_presets,
            "source-product data-root override ignored")) return 1;
  std::filesystem::remove_all(content_home);
  n2x::State::SingleDump single{};
  n2x::State::createDefaultSingle(single, 0, n2x::SingleDumpBankA);
  n2x::State::changeSingleParameter(single, n2x::Sync, 3);
  // Make the fixture audibly and visually distinct from the live default so
  // browser selection proves a real patch application rather than only a
  // changed row label.
  n2x::State::changeSingleParameter(single, n2x::O1Waveform, 2);
  std::vector<uint8_t> bytes(single.begin(), single.begin() + n2x::g_singleDumpSize);
  if (check(nodal_valid_preset_dump(bytes), "default single rejected")) return 1;
  auto invalid = bytes;
  invalid[n2x::IdxClavia] = 0;
  if (check(!nodal_valid_preset_dump(invalid), "invalid vendor accepted")) return 1;
  invalid = bytes;
  invalid[n2x::IdxMsgType] = n2x::MultiDumpBankA;
  if (check(!nodal_valid_preset_dump(invalid), "invalid single bank accepted")) return 1;

  // Mode travels in the same atomic token as the row. A later request cannot
  // retag an earlier row between its publication and the audio enqueue.
  const auto program_request = nodal_encode_patch_request(11, 37, true);
  const auto performance_request = nodal_encode_patch_request(12, 37, false);
  if (check(nodal_decode_patch_row(program_request) == 37 &&
                nodal_decode_patch_program_mode(program_request),
            "program request token lost its mode")) return 1;
  if (check(nodal_decode_patch_row(performance_request) == 37 &&
                !nodal_decode_patch_program_mode(performance_request),
            "performance request token lost its mode")) return 1;

  n2x::State::MultiDump multi{};
  n2x::State::createDefaultMulti(multi, n2x::MultiDumpBankA);
  n2x::State::setMultiParam(multi, n2x::MultiParam::UnisonDetune, 0, 37);
  std::vector<uint8_t> performance(multi.begin(), multi.begin() + n2x::g_multiDumpSize);
  if (check(nodal_valid_preset_dump(performance), "default performance rejected")) return 1;

  n2x::State::MultiDump destination{};
  n2x::State::createDefaultMulti(destination, n2x::MultiDumpBankEditBuffer);
  const auto original_header = destination[n2x::IdxMsgType];
  if (check(nodal_apply_preset_to_multi(destination, bytes, 2),
            "single preset did not apply")) return 1;
  n2x::State::SingleDump applied{};
  n2x::State::extractSingleFromMulti(applied, destination, 2);
  if (check(n2x::State::getSingleParam(applied, n2x::Sync, 0) == 3,
            "single preset did not change the selected part")) return 1;
  n2x::State::SingleDump untouched{};
  n2x::State::extractSingleFromMulti(untouched, destination, 1);
  if (check(n2x::State::getSingleParam(untouched, n2x::Sync, 0) != 3,
            "single preset changed another part")) return 1;
  const auto before_invalid = destination;
  if (check(!nodal_apply_preset_to_multi(destination, invalid, 2) &&
                destination == before_invalid,
            "invalid preset changed the multi")) return 1;
  if (check(!nodal_apply_preset_to_multi(destination, bytes, 4) &&
                destination == before_invalid,
            "invalid part changed the multi")) return 1;
  if (check(nodal_apply_preset_to_multi(destination, performance, 2),
            "performance preset did not apply")) return 1;
  if (check(n2x::State::getMultiParam(destination, n2x::MultiParam::UnisonDetune, 0) == 37,
            "performance preset did not change the multi parameter")) return 1;
  if (check(destination[n2x::IdxMsgType] == original_header,
            "preset replaced the active edit-buffer header")) return 1;

  // Program-mode activation enables an Off current part on channel 1 and
  // mutes only other parts that share that channel. Performance activation
  // (and complete multi dumps) deliberately leaves routing untouched.
  n2x::State::MultiDump program_channels = multi;
  n2x::State::setPartMidiChannel(program_channels, 0, 0);
  n2x::State::setPartMidiChannel(program_channels, 1, 0);
  n2x::State::setPartMidiChannel(program_channels, 2, 2);
  n2x::State::setPartMidiChannel(program_channels, 3, 16);
  nodal_apply_program_channel_policy(program_channels, 3);
  if (check(n2x::State::getPartMidiChannel(program_channels, 3) == 0,
            "Program activation did not enable an Off current part")) return 1;
  if (check(n2x::State::getPartMidiChannel(program_channels, 0) == 16 &&
                n2x::State::getPartMidiChannel(program_channels, 1) == 16 &&
                n2x::State::getPartMidiChannel(program_channels, 2) == 2,
            "Program activation changed the wrong MIDI channels")) return 1;
  auto performance_with_channels = multi;
  n2x::State::setPartMidiChannel(performance_with_channels, 0, 3);
  n2x::State::setPartMidiChannel(performance_with_channels, 1, 4);
  n2x::State::setPartMidiChannel(performance_with_channels, 2, 16);
  n2x::State::setPartMidiChannel(performance_with_channels, 3, 7);
  const auto performance_bytes = std::vector<uint8_t>(
      performance_with_channels.begin(),
      performance_with_channels.begin() + n2x::g_multiDumpSize);
  n2x::State::MultiDump recalled_performance{};
  n2x::State::createDefaultMulti(recalled_performance, n2x::MultiDumpBankEditBuffer);
  if (check(nodal_apply_preset_to_multi(recalled_performance, performance_bytes, 2),
            "Performance dump did not apply")) return 1;
  if (check(n2x::State::getPartMidiChannel(recalled_performance, 0) == 3 &&
                n2x::State::getPartMidiChannel(recalled_performance, 1) == 4 &&
                n2x::State::getPartMidiChannel(recalled_performance, 2) == 16 &&
                n2x::State::getPartMidiChannel(recalled_performance, 3) == 7,
            "Performance activation changed MIDI routing")) return 1;

  if (argc == 3 && std::string_view(argv[1]) == "--write-fixture") {
    std::filesystem::create_directories(argv[2]);
    std::ofstream output(std::filesystem::path(argv[2]) / "Poly.syx", std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return output ? 0 : 1;
  }

  const auto directory = std::filesystem::temp_directory_path() /
                         "nodal-catalog-focused-test";
  std::filesystem::create_directories(directory / "Imported");
  std::filesystem::create_directories(directory / "Imported" / "Deep");
  const auto write = [](const std::filesystem::path& path, const std::vector<uint8_t>& data) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(data.data()),
               static_cast<std::streamsize>(data.size()));
  };
  write(directory / "Poly.syx", bytes);
  auto bank = bytes;
  bank.insert(bank.end(), bytes.begin(), bytes.end());
  write(directory / "Imported" / "Bank.syx", bank);
  auto large_bank = std::vector<uint8_t>{};
  large_bank.reserve(bytes.size() * 400);
  for (int i = 0; i < 400; ++i)
    large_bank.insert(large_bank.end(), bytes.begin(), bytes.end());
  write(directory / "Imported" / "LargeBank.syx", large_bank);
  // MIDI SysEx event framing: MThd marker, F0, variable-length payload,
  // followed by the dump bytes without their outer framing.
  std::vector<uint8_t> midi{'M', 'T', 'h', 'd', 0xf0, 0x81, 0x05};
  midi.insert(midi.end(), bytes.begin() + 1, bytes.end() - 1);
  midi.push_back(0xf7);
  // Keep bytes after the event so the source heuristic recognizes this as a
  // MIDI container (real files carry an End-of-Track event after SysEx).
  midi.insert(midi.end(), {0x00, 0xff, 0x2f, 0x00});
  write(directory / "Imported" / "MidiBank.mid", midi);
  auto zero_length_midi = std::vector<uint8_t>{'M', 'T', 'h', 'd', 0xf0, 0x00};
  zero_length_midi.insert(zero_length_midi.end(), bytes.begin() + 1, bytes.end());
  zero_length_midi.insert(zero_length_midi.end(), {0x00, 0xff, 0x2f, 0x00});
  write(directory / "Imported" / "ZeroLength.mid", zero_length_midi);
  write(directory / "Imported" / "Malformed.syx", {0xf0, 0x01, 0xf1, 0xf7});
  if (check(nodal_extract_sysex_messages(zero_length_midi).size() == 1,
            "zero-length MIDI SysEx fallback was not parsed")) return 1;
  if (check(nodal_extract_sysex_messages({0xf0, 0x01, 0xf1, 0xf7}).size() == 0,
            "status byte before F7 was accepted as raw SysEx")) return 1;
  write(directory / "Imported" / "Performance.nl2", performance);
  write(directory / "Imported" / "Deep" / "Nested.syx", bytes);
  write(directory / "Wrong.syx", invalid);
  const auto presets = nodal_scan_presets(directory);
  if (check(presets.size() == 406, "catalog did not retain the full large bank")) return 1;
  if (check(std::count_if(presets.begin(), presets.end(), [](const auto& preset) {
                return preset.path.filename() == "LargeBank.syx";
              }) == 400,
            "large bank did not produce all 400 Browser entries")) return 1;
  if (check(nodal_browser_preset_id(244) == 249 &&
                nodal_browser_preset_id(395) == 400 &&
                nodal_browser_id_is_preset(400) &&
                !nodal_browser_id_is_preset(kNodalPatchActionPrevious),
            "large-bank IDs collided with Browser action sentinels")) return 1;
  if (check(std::count_if(presets.begin(), presets.end(), [](const auto& preset) {
                return preset.path.filename() == "Bank.syx";
              }) == 2,
            "concatenated SysEx bank did not produce one Browser entry per dump")) return 1;
  if (check(std::count_if(presets.begin(), presets.end(), [](const auto& preset) {
                return preset.path.filename() == "MidiBank.mid";
              }) == 1,
            "MIDI-file SysEx event did not produce a Browser entry")) return 1;
  const auto nested = std::find_if(presets.begin(), presets.end(), [](const auto& preset) {
    return preset.name == "Nested";
  });
  if (check(nested != presets.end() && nested->source_path == "Imported/Deep" &&
                nested->source == "Deep", "nested datasource path was not preserved")) return 1;
  if (check(nodal_filter_presets(presets, "poly", "Program", "User Bank").size() == 1,
            "name/tag/source intersection failed")) return 1;
  if (check(nodal_filter_presets(presets, {}, {}, "Imported").size() == 405,
            "parent datasource did not include nested presets")) return 1;
  if (check(nodal_filter_presets(presets, {}, "program", "Imported/Deep").size() == 1,
            "nested datasource selection failed")) return 1;
  if (check(nodal_filter_presets(presets, {}, "RingMod", "User Bank").size() == 1,
            "derived synthesis tag was not indexed")) return 1;
  if (check(nodal_filter_presets(presets, {}, "Performance", "Imported").size() == 1,
            "imported performance was not found")) return 1;
  std::vector<NodalPreset> voice_modes;
  for (uint8_t mode = 0; mode < 3; ++mode) {
    auto voice_dump = single;
    n2x::State::changeSingleParameter(voice_dump, n2x::VoiceMode, mode);
    voice_modes.push_back(nodal_make_preset(
        {voice_dump.begin(), voice_dump.begin() + n2x::g_singleDumpSize},
        directory / "Voice.syx", "User Bank"));
  }
  const auto choices = nodal_browser_tag_choices(voice_modes);
  for (const auto* tag : {"Mono", "Legato", "Poly"}) {
    if (check(std::find(choices.begin(), choices.end(), tag) != choices.end() &&
                  nodal_filter_presets(voice_modes, {}, tag, "User Bank").size() == 1,
              "a derived voice-mode tag was not selectable")) return 1;
  }
  if (check(nodal_browser_tag_count(voice_modes, "All") == voice_modes.size() + 5,
            "All tag count omitted current Browser rows")) return 1;
  if (check(nodal_browser_tag_count(voice_modes, "Program") == voice_modes.size() + 4,
            "Program tag count omitted current part rows")) return 1;
  if (check(nodal_browser_tag_count(voice_modes, "Performance") == 1,
            "Performance tag count omitted current performance row")) return 1;
  if (check(nodal_browser_tag_count(voice_modes, "Mono") == 1,
            "derived tag count changed unexpectedly")) return 1;

  // A local bank can contain Program and Performance rows with the same
  // index. Refreshing one must not replace the other Browser row.
  auto program_preset = nodal_make_preset(bytes, directory / "Shared.syx", "User Bank");
  program_preset.local_bank_path = directory / "Shared.syx";
  auto performance_preset = nodal_make_preset(
      performance, directory / "Shared.syx", "User Bank");
  performance_preset.local_bank_path = directory / "Shared.syx";
  if (check(nodal_preset_matches_local_entry(program_preset, directory / "Shared.syx",
                                             bytes[n2x::IdxMsgSpec], false),
            "Program local-bank identity did not match")) return 1;
  if (check(!nodal_preset_matches_local_entry(program_preset, directory / "Shared.syx",
                                              performance[n2x::IdxMsgSpec], true),
            "Program row matched Performance identity")) return 1;
  if (check(nodal_preset_matches_local_entry(performance_preset, directory / "Shared.syx",
                                             performance[n2x::IdxMsgSpec], true),
            "Performance local-bank identity did not match")) return 1;
  std::filesystem::remove_all(directory);
  return 0;
}
