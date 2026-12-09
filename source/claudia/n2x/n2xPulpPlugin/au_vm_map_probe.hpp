#pragma once

// VM MAP receipt for the AU v2 Cocoa editor.
//
// In the source plug-in, VM MAP only swaps which knob of each base/sensitivity
// pair takes input: a sensitivity knob is invisible until its offset is
// non-zero, and then shows base+offset. With every offset at zero, switching
// VM MAP on must leave every knob pointer exactly where it was. Pixel hashes
// of the Osc2 Semitones and Fine tune knobs prove that, and prove a non-zero
// offset does change the sensitivity knob and zero hides it again.
//
// The instrument is controlled: an offset written through the host surface
// must change the knob pixels (otherwise the hash could not see a change).

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

struct VmKnob {
  const char* name;
  const char* sens_host;
  double left, top;
};

void vm_pump(double seconds) {
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
}

bool run_vm_map_probe(NSWindow* window, AudioUnit unit) {
  constexpr double kKnob = 113.0;
  // Knob rectangles are authored inside page_1_main, which sits at (60,60) in
  // the document; the VMMAP button is outside the page.
  constexpr double kPage = 60.0;
  const VmKnob knobs[] = {{"O2Pitch", "o2_pitch_sens", kPage + 921.0, kPage + 107.0},
                          {"O2PitchFine", "o2_pitch_fine_sens", kPage + 923.0, kPage + 377.0}};
  const char* capture_dir = std::getenv("PULP_AU_VM_CAPTURE_DIR");
  auto shot = [&](const char* name) {
    if (!capture_dir || !*capture_dir) return;
    (void)capture_window(window, (std::string(capture_dir) + "/" + name).c_str());
  };
  auto hash = [&](const VmKnob& k) { return region_hash(window, k.left, k.top, kKnob, kKnob); };
  // VMMAP button: left 41, top 1071, 70x70 (document dp).
  auto button = [&] { return region_hash(window, 41.0, 1071.0, 70.0, 70.0); };
  auto toggle = [&] {
    const bool clicked = mouse_click(window, 76.0, 1106.0);  // down and up
    vm_pump(0.5);
    return clicked;
  };

  vm_pump(1.0);
  // The first capture of a freshly opened editor differs from every later one
  // across the whole page (edges shift by about a pixel), so take the baseline
  // after one full VM MAP cycle has run.
  if (!toggle() || !toggle()) { std::printf("AU_VM_MAP_RESULT PASS=0 reason=prime_failed\n"); return false; }
  uint64_t off[2], on_zero[2], with_offset[2], back_to_zero[2], off_again[2];
  for (int i = 0; i < 2; ++i) off[i] = hash(knobs[i]);
  const auto button_off = button();
  shot("vm-map-off.png");
  if (!toggle()) { std::printf("AU_VM_MAP_RESULT PASS=0 reason=click_failed\n"); return false; }
  const auto button_on = button();
  for (int i = 0; i < 2; ++i) on_zero[i] = hash(knobs[i]);
  shot("vm-map-on.png");

  bool offsets_visible = true;
  for (int i = 0; i < 2; ++i) {
    if (!pulp_importer_native_nodal::nodal_probe_set(unit, knobs[i].sens_host, 40.0f)) {
      std::printf("AU_VM_MAP_RESULT PASS=0 reason=sens_write_failed name=%s\n", knobs[i].sens_host);
      return false;
    }
    vm_pump(0.5);
    with_offset[i] = hash(knobs[i]);
    shot(i == 0 ? "vm-map-on-offset-pitch.png" : "vm-map-on-offset-fine.png");
    (void)pulp_importer_native_nodal::nodal_probe_set(unit, knobs[i].sens_host, 0.0f);
    vm_pump(0.5);
    back_to_zero[i] = hash(knobs[i]);
    std::fprintf(stderr, "vm-map knob=%s on_zero=%llx with_offset=%llx back=%llx\n", knobs[i].name,
                 (unsigned long long)on_zero[i], (unsigned long long)with_offset[i],
                 (unsigned long long)back_to_zero[i]);
    offsets_visible = offsets_visible && with_offset[i] != on_zero[i] && with_offset[i] != 0;
  }
  if (!toggle()) { std::printf("AU_VM_MAP_RESULT PASS=0 reason=click_off_failed\n"); return false; }
  for (int i = 0; i < 2; ++i) off_again[i] = hash(knobs[i]);
  shot("vm-map-off-again.png");

  bool zero_offset_unchanged = true, hides_again = true, restored = true;
  for (int i = 0; i < 2; ++i) {
    zero_offset_unchanged = zero_offset_unchanged && off[i] != 0 && on_zero[i] == off[i];
    hides_again = hides_again && back_to_zero[i] == on_zero[i];
    restored = restored && off_again[i] == off[i];
  }
  const bool button_changed = button_off != 0 && button_on != 0 && button_off != button_on;
  const bool pass = zero_offset_unchanged && offsets_visible && hides_again && restored && button_changed;
  std::printf("AU_VM_MAP_RESULT PASS=%d zero_offset_knobs_unchanged=%d nonzero_offset_visible=%d "
              "zero_offset_hidden_again=%d off_restored=%d vm_button_changed=%d\n",
              pass ? 1 : 0, zero_offset_unchanged, offsets_visible, hides_again, restored,
              button_changed);
  return pass;
}

}  // namespace
