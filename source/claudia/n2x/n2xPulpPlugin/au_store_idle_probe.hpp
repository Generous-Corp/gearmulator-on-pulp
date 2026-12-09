// Included by the AU Cocoa harness after its shared helpers.
// No AudioUnitRender calls are allowed in this sequence: Store must work when
// a DAW has suspended processing. These are injected Cocoa gestures, not a
// claim about physical mouse interaction in Logic or REAPER.
bool store_fail(const char* reason) { fail(reason); return false; }

bool store_menu_key(NSWindow* window, unichar character, unsigned short code) {
  NSString* text = [NSString stringWithCharacters:&character length:1];
  NSEvent* event = [NSEvent keyEventWithType:NSEventTypeKeyDown
      location:NSZeroPoint modifierFlags:0 timestamp:0
      windowNumber:window.windowNumber context:nil characters:text
      charactersIgnoringModifiers:text isARepeat:NO keyCode:code];
  if (!event) return false;
  [window sendEvent:event];
  return true;
}

bool choose_store_action(NSWindow* window, int selectable_index) {
  if (!mouse_click(window, 609.5, 1088.5)) return false;
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
  if (!capture_window(window, std::getenv("PULP_AU_STORE_MENU_CAPTURE_PATH"))) return false;
  if (!store_menu_key(window, NSHomeFunctionKey, 115)) return false;
  for (int i = 0; i < selectable_index; ++i)
    if (!store_menu_key(window, NSDownArrowFunctionKey, 125)) return false;
  return store_menu_key(window, '\r', 36);
}

Bytes read_store_bank(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

bool await_store_bank(const std::filesystem::path& path, std::size_t size) {
  for (int i = 0; i < 100; ++i) {
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    if (read_store_bank(path).size() == size) {
      // Let the UI consume the writer completion and selected identity.
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.15]];
      return true;
    }
  }
  return false;
}

bool run_store_idle_probe(NSWindow* window, AudioUnit unit, AudioUnit peer) {
  const auto* directory = std::getenv("PULP_NODAL_PRESET_DIR");
  if (!directory || !*directory) return store_fail("store_requires_isolated_preset_dir");
  const std::filesystem::path root(directory);
  std::error_code error;
  if (std::filesystem::exists(root, error) && !std::filesystem::is_empty(root, error))
    return store_fail("store_requires_empty_preset_dir");
  if (error) return store_fail("store_preset_dir_unreadable");
  const auto bank = root / "LocalStorage" / "User Bank.syx";
  const auto peer_before = class_info(peer);
  auto expected_device = class_info_device_bytes(class_info(unit));
  if (expected_device.size() < 715) return store_fail("idle_initial_device_state");
  const auto initial_device = expected_device;
  const auto& manifest = pulp_importer_native_nodal::kNodalUiManifest;
  unsigned part = 0;
  if (const auto* requested_part = std::getenv("PULP_AU_STORE_PART")) {
    if (std::strlen(requested_part) != 1 || *requested_part < '0' || *requested_part > '3')
      return store_fail("idle_invalid_part");
    part = static_cast<unsigned>(*requested_part - '0');
  }
  using pulp_importer_native_nodal::nodal_probe_get;
  using pulp_importer_native_nodal::nodal_probe_set;
  if (!nodal_probe_set(unit, "selected_part", static_cast<Float32>(part)))
    return store_fail("idle_select_part");
  const auto attack = std::find_if(manifest.begin(), manifest.end(), [](const auto& spec) {
    return std::string_view(spec.id) == "filter_env_attack";
  });
  if (attack == manifest.end()) return store_fail("idle_edit_manifest");
  // The selected part's host parameter, which hosts automate.
  const auto* attack_host = pulp_importer_native_nodal::nodal_probe_host_parameter(
      attack->id, static_cast<uint8_t>(part));
  if (!attack_host) return store_fail("idle_edit_host_parameter");
  Float32 initial_attack = 0;
  if (!nodal_probe_get(unit, attack_host, initial_attack)) return store_fail("idle_read_attack");
  const auto edited_attack = static_cast<uint8_t>(initial_attack < 64 ? 103 : 21);
  if (!nodal_probe_set(unit, attack_host, edited_attack)) return store_fail("idle_edit_attack");
  Float32 host_attack = 0;
  if (!nodal_probe_get(unit, attack_host, host_attack) ||
      host_attack != edited_attack) return store_fail("idle_edit_host_value");
  const auto& performance = pulp_importer_native_nodal::kNodalPerformanceManifest;
  const auto detune = std::find_if(performance.begin(), performance.end(), [](const auto& spec) {
    return std::string_view(spec.id) == "perf_unison_detune";
  });
  if (detune == performance.end()) return store_fail("idle_detune_manifest");
  const auto* detune_host = pulp_importer_native_nodal::nodal_probe_host_parameter(detune->id);
  if (!detune_host) return store_fail("idle_detune_host_parameter");
  Float32 initial_detune = 0;
  if (!nodal_probe_get(unit, detune_host, initial_detune)) return store_fail("idle_read_detune");
  const auto edited_detune = static_cast<uint8_t>(initial_detune < 4 ? 7 : 2);
  if (!nodal_probe_set(unit, detune_host, edited_detune)) return store_fail("idle_edit_detune");
  Float32 host_detune = 0;
  if (!nodal_probe_get(unit, detune_host, host_detune) ||
      host_detune != edited_detune) return store_fail("idle_detune_host_value");
  auto edited_parameters = host_parameters(unit);
  // Build the oracle from the pre-edit device payload, changing exactly the
  // two original-protocol fields. All other fields and parts must survive.
  constexpr std::size_t attack_offset = 6 + 8 * 2;
  constexpr std::size_t detune_offset = 6 + 313 * 2; // MultiParam::UnisonDetune
  constexpr std::size_t selected_part_offset = 6 + 322 * 2;
  expected_device[attack_offset + part * 132] = edited_attack & 0xf;
  expected_device[attack_offset + part * 132 + 1] = edited_attack >> 4;
  expected_device[detune_offset] = edited_detune & 0xf;
  expected_device[detune_offset + 1] = edited_detune >> 4;
  expected_device[selected_part_offset] = static_cast<uint8_t>(part);
  expected_device[selected_part_offset + 1] = 0;
  if (!choose_store_action(window, 0) || !await_store_bank(bank, 139))
    return store_fail("idle_create_program");
  const auto first = read_store_bank(bank);
  if (first.size() != 139) return store_fail("idle_program_read_size");
  // Original N2X SingleParam::FilterEnvA is byte 8, packed low nibble first
  // after the six-byte header. Check the file independently of device state:
  // comparing only against ClassInfo would accept the same stale DSP value.
  const auto saved_attack = first[attack_offset] | (first[attack_offset + 1] << 4);
  std::printf("AU_STORE_IDLE_EDIT part=%u host=%u saved=%u render_calls=0\n",
              part, static_cast<unsigned>(edited_attack), static_cast<unsigned>(saved_attack));
  if (saved_attack != edited_attack) return store_fail("idle_edited_attack_payload");
  if (!preset_matches_device_payload(first, expected_device, part))
    return store_fail("idle_program_payload");
  // An exact selected local patch now offers overwrite then add, followed
  // by the Performance group. Duplicate add is a successful no-op.
  if (!choose_store_action(window, 1)) return store_fail("idle_duplicate_action");
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.4]];
  if (read_store_bank(bank) != first) return store_fail("idle_duplicate_changed_bank");
  if (!choose_store_action(window, 2) || !await_store_bank(bank, 715))
    return store_fail("idle_cross_kind_performance");
  const auto stored_performance = read_store_bank(bank);
  if (stored_performance.size() != 715) return store_fail("idle_performance_read_size");
  const auto saved_detune = stored_performance[detune_offset] |
      (stored_performance[detune_offset + 1] << 4);
  std::printf("AU_STORE_IDLE_PERFORMANCE_EDIT host=%u saved=%u render_calls=0\n",
              static_cast<unsigned>(edited_detune), static_cast<unsigned>(saved_detune));
  if (saved_detune != edited_detune) return store_fail("idle_edited_detune_payload");
  if (!preset_matches_device_payload(stored_performance, expected_device))
    return store_fail("idle_performance_payload");
  if (!choose_store_action(window, 0) || !await_store_bank(bank, 139) ||
      read_store_bank(bank) != first)
    return store_fail("idle_cross_kind_program");
  if (class_info_device_bytes(class_info(unit)) != initial_device)
    return store_fail("store_mutated_live_device");
  const auto restored_state = class_info(unit);
  if (!nodal_probe_set(unit, attack_host, 17) || !nodal_probe_set(unit, detune_host, 2) ||
      !restore_class_info(unit, restored_state) || host_parameters(unit) != edited_parameters)
    return store_fail("idle_restore_host_values");
  // Restore is listener-silent. Detune must remain 7; only the new Attack
  // edit is changed. A stale observation ledger would refuse this Store.
  constexpr uint8_t post_restore_attack = 57;
  if (!nodal_probe_set(unit, attack_host, post_restore_attack))
    return store_fail("idle_post_restore_attack");
  edited_parameters[static_cast<std::size_t>(attack_host - pulp_importer_native_nodal::kNodalHostSurface.data())] =
      post_restore_attack;
  expected_device[attack_offset + part * 132] = post_restore_attack & 0xf;
  expected_device[attack_offset + part * 132 + 1] = post_restore_attack >> 4;
  if (!choose_store_action(window, 0) || !await_store_bank(bank, 278))
    return store_fail("idle_store_after_restore");
  const auto restored_bank = read_store_bank(bank);
  if (restored_bank.size() != 278 ||
      !std::equal(first.begin(), first.end(), restored_bank.begin()) ||
      !preset_matches_device_payload(Bytes(restored_bank.begin() + 139, restored_bank.end()),
                                     expected_device, part))
    return store_fail("idle_post_restore_payload");
  const bool unchanged = edited_parameters == host_parameters(unit) &&
                         peer_before == class_info(peer);
  std::printf("AU_STORE_IDLE PASS=%d program_bytes=139 performance_bytes=715 "
      "single_and_performance_edits=1 full_payload_match=1 restore_then_store=1 "
      "duplicate_attempt_unchanged=1 cross_kind_roundtrip=1 render_calls_during_store=0 peer_isolated=%d\n",
      unchanged ? 1 : 0, unchanged ? 1 : 0);
  return unchanged;
}
