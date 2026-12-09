#include "nodal_midi_state.hpp"
#include <cstdio>
using namespace pulp_importer_native_nodal;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "MIDI state failure %d: %s\n", __LINE__, #x); return 1; } } while (false)
int main() {
  const std::vector<uint8_t> dsp{0xf0, 0x33, 0, 1, 2, 0xf7};
  auto legacy = nodal_decode_midi_state(dsp);
  CHECK(legacy.legacy && legacy.error == NodalMidiStateError::None && legacy.dsp.size() == dsp.size());
  const auto encoded = nodal_encode_midi_state(dsp, "input-stable-id", "output-stable-id");
  CHECK(encoded);
  const auto decoded = nodal_decode_midi_state(*encoded);
  CHECK(decoded.error == NodalMidiStateError::None && !decoded.legacy);
  CHECK(decoded.input == "input-stable-id" && decoded.output == "output-stable-id");
  CHECK(std::equal(decoded.dsp.begin(), decoded.dsp.end(), dsp.begin(), dsp.end()));
  // Every nonempty truncation is rejected before exposing any restore data.
  for (std::size_t n=1; n<encoded->size(); ++n) {
    const auto bad = nodal_decode_midi_state(std::span(*encoded).first(n));
    CHECK(bad.error == NodalMidiStateError::Truncated);
    CHECK(bad.dsp.empty() && bad.input.empty() && bad.output.empty());
  }
  auto bad = *encoded; bad[8] = 7;  // newest known envelope version is 6
  CHECK(nodal_decode_midi_state(bad).error == NodalMidiStateError::UnknownVersion);
  bad = *encoded; bad[19] = 0x7f;
  CHECK(nodal_decode_midi_state(bad).error == NodalMidiStateError::Oversized);
  bad = *encoded; bad.push_back(0);
  CHECK(nodal_decode_midi_state(bad).error == NodalMidiStateError::InvalidLength);
  bad = *encoded; bad[24+dsp.size()] = 0;
  CHECK(nodal_decode_midi_state(bad).error == NodalMidiStateError::InvalidLength);
  CHECK(!nodal_encode_midi_state({}, "", ""));
  CHECK(!nodal_encode_midi_state(dsp, std::string(4097,'x'), ""));
  CHECK(!nodal_encode_midi_state(dsp, std::string_view("a\0b",3), ""));
  const auto none = nodal_encode_midi_state(dsp, "", "");
  CHECK(none && nodal_decode_midi_state(*none).input.empty() && nodal_decode_midi_state(*none).output.empty());
  // version 3 carries the patch manager's per-part selection (upstream PMST bytes) and keeps everything else
  const std::vector<uint8_t> pm{1, 0, 0, 0, 2, 0, 0, 0, 'a', 'b'};
  const auto with_pm = nodal_encode_midi_state(dsp, "in", "out", {}, pm);
  CHECK(with_pm && (*with_pm)[8] == 3);
  const auto decoded_pm = nodal_decode_midi_state(*with_pm);
  CHECK(decoded_pm.error == NodalMidiStateError::None && decoded_pm.input == "in" && decoded_pm.output == "out");
  CHECK(std::equal(decoded_pm.patch_manager.begin(), decoded_pm.patch_manager.end(), pm.begin(), pm.end()));
  CHECK(std::equal(decoded_pm.dsp.begin(), decoded_pm.dsp.end(), dsp.begin(), dsp.end()));
  for (std::size_t n=1; n<with_pm->size(); ++n)
    CHECK(nodal_decode_midi_state(std::span(*with_pm).first(n)).error == NodalMidiStateError::Truncated);
  // without one, the encoder still writes version 1, as states saved before did
  CHECK((*encoded)[8] == 1 && nodal_decode_midi_state(*encoded).patch_manager.empty());
  // version 5 adds the MIDI Learn chunk after the links; every older version still loads, with none
  const std::vector<uint8_t> links{9, 8, 7};
  const std::vector<uint8_t> learn{4, 0, 0, 0, '{', '}', ' ', ' ', 0x18};
  const auto old4 = nodal_encode_midi_state(dsp, "in", "out", {}, pm, links);
  CHECK(old4 && (*old4)[8] == 4);
  const auto decoded4 = nodal_decode_midi_state(*old4);
  CHECK(decoded4.error == NodalMidiStateError::None && decoded4.learn.empty());
  CHECK(std::equal(decoded4.links.begin(), decoded4.links.end(), links.begin(), links.end()));
  const auto with_learn = nodal_encode_midi_state(dsp, "in", "out", {}, pm, links, learn);
  CHECK(with_learn && (*with_learn)[8] == 5);
  const auto decoded5 = nodal_decode_midi_state(*with_learn);
  CHECK(decoded5.error == NodalMidiStateError::None && decoded5.input == "in" && decoded5.output == "out");
  CHECK(std::equal(decoded5.learn.begin(), decoded5.learn.end(), learn.begin(), learn.end()));
  CHECK(std::equal(decoded5.links.begin(), decoded5.links.end(), links.begin(), links.end()));
  CHECK(std::equal(decoded5.patch_manager.begin(), decoded5.patch_manager.end(), pm.begin(), pm.end()));
  CHECK(std::equal(decoded5.dsp.begin(), decoded5.dsp.end(), dsp.begin(), dsp.end()));
  // learn alone (no links, no patch manager) keeps those empty
  const auto only_learn = nodal_encode_midi_state(dsp, "", "", {}, {}, {}, learn);
  CHECK(only_learn && nodal_decode_midi_state(*only_learn).links.empty() &&
        nodal_decode_midi_state(*only_learn).learn.size() == learn.size());
  for (std::size_t n = 1; n < with_learn->size(); ++n)
    CHECK(nodal_decode_midi_state(std::span(*with_learn).first(n)).error == NodalMidiStateError::Truncated);
  CHECK(!nodal_encode_midi_state(dsp, "", "", {}, {}, {}, std::vector<uint8_t>(nodal_max_learn_state + 1)));
  std::puts("NODAL_MIDI_STATE_PASS roundtrip legacy typed-negative no-partial-data patch-manager learn");
}
