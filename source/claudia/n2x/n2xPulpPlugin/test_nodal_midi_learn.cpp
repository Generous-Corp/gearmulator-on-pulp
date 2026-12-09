#include "nodal_midi_learn.hpp"
#include "nodal_test_require.hpp"

using namespace pulp_importer_native_nodal;

namespace {
NodalMidiMessage cc(uint8_t channel, uint8_t controller, uint8_t value) {
  return {static_cast<uint8_t>(0xb0 | channel), controller, value};
}

void test_matching_and_apply() {
  NodalLearnMapping m;
  m.controller = 74;
  m.channel = 2;
  m.param = "Cutoff";
  NODAL_REQUIRE(m.matches(cc(2, 74, 5)));
  NODAL_REQUIRE(!m.matches(cc(3, 74, 5)));          // other channel
  NODAL_REQUIRE(!m.matches(cc(2, 75, 5)));          // other controller
  NODAL_REQUIRE(!m.matches(NodalMidiMessage{0x92, 74, 5}));  // not a controller change
  m.channel = kNodalLearnAllChannels;
  NODAL_REQUIRE(m.matches(cc(9, 74, 5)));
  // Absolute: the value scales across the range, and inverts.
  NODAL_REQUIRE(nodal_learn_apply(m, 0, 0, 127, cc(0, 74, 0)) == 0);
  NODAL_REQUIRE(nodal_learn_apply(m, 0, 0, 127, cc(0, 74, 127)) == 127);
  NODAL_REQUIRE(nodal_learn_apply(m, 0, 0, 100, cc(0, 74, 127)) == 100);
  m.invert = true;
  NODAL_REQUIRE(nodal_learn_apply(m, 0, 0, 127, cc(0, 74, 127)) == 0);
  m.invert = false;
  // Relative signed: 1 up, 127 down, inside the range.
  m.mode = NodalLearnMode::RelativeSigned;
  NODAL_REQUIRE(nodal_learn_apply(m, 10, 0, 127, cc(0, 74, 1)) == 11);
  NODAL_REQUIRE(nodal_learn_apply(m, 10, 0, 127, cc(0, 74, 127)) == 9);
  NODAL_REQUIRE(nodal_learn_apply(m, 0, 0, 127, cc(0, 74, 127)) == 0);
  NODAL_REQUIRE(nodal_learn_apply(m, 10, 0, 127, cc(0, 74, 50)) == 10);
  m.invert = true;
  NODAL_REQUIRE(nodal_learn_apply(m, 10, 0, 127, cc(0, 74, 1)) == 9);
  // Relative offset: 65 up, 63 down.
  m.invert = false;
  m.mode = NodalLearnMode::RelativeOffset;
  NODAL_REQUIRE(nodal_learn_apply(m, 10, 0, 127, cc(0, 74, 65)) == 11);
  NODAL_REQUIRE(nodal_learn_apply(m, 10, 0, 127, cc(0, 74, 63)) == 9);
  // Pitch bend uses 14 bits, channel pressure its first data byte.
  NodalLearnMapping pb;
  pb.type = NodalLearnType::PitchBend;
  NODAL_REQUIRE(nodal_learn_apply(pb, 0, 0, 127, NodalMidiMessage{0xe0, 0x7f, 0x7f}) == 127);
  NODAL_REQUIRE(nodal_learn_apply(pb, 0, 0, 127, NodalMidiMessage{0xe0, 0, 0}) == 0);
  NodalLearnMapping at;
  at.type = NodalLearnType::ChannelPressure;
  NODAL_REQUIRE(nodal_learn_apply(at, 0, 0, 127, NodalMidiMessage{0xd0, 127, 0}) == 127);
}

void test_learning() {
  NodalLearner learner;
  NODAL_REQUIRE(!learner.feed(cc(0, 10, 1)));         // not learning: nothing
  learner.start("Resonance");
  NODAL_REQUIRE(!learner.feed(NodalMidiMessage{0x90, 60, 100}));  // a note is not learnable
  NODAL_REQUIRE(!learner.feed(cc(1, 10, 20)));        // fixes channel 1, controller 10
  NODAL_REQUIRE(!learner.feed(cc(2, 10, 30)));        // other channel ignored
  NODAL_REQUIRE(!learner.feed(cc(1, 11, 30)));        // other controller ignored
  NODAL_REQUIRE(!learner.feed(cc(1, 10, 20)));        // the same value is not a second one
  const auto learned = learner.feed(cc(1, 10, 24));
  NODAL_REQUIRE(learned.has_value());
  NODAL_REQUIRE(learned->param == "Resonance" && learned->channel == 1 && learned->controller == 10);
  NODAL_REQUIRE(learned->mode == NodalLearnMode::Absolute && !learner.learning());
  // An encoder sending 1 and 127 is relative signed; 63 and 65 relative offset.
  learner.start("Cutoff");
  (void)learner.feed(cc(0, 20, 1));
  NODAL_REQUIRE(learner.feed(cc(0, 20, 127))->mode == NodalLearnMode::RelativeSigned);
  learner.start("Cutoff");
  (void)learner.feed(cc(0, 20, 65));
  NODAL_REQUIRE(learner.feed(cc(0, 20, 63))->mode == NodalLearnMode::RelativeOffset);
  // Pressure is always absolute; cancelling stops learning.
  learner.start("Mix");
  (void)learner.feed(NodalMidiMessage{0xd0, 1, 0});
  const auto pressure = learner.feed(NodalMidiMessage{0xd0, 100, 0});
  NODAL_REQUIRE(pressure && pressure->type == NodalLearnType::ChannelPressure &&
                pressure->mode == NodalLearnMode::Absolute);
  learner.start("Mix");
  learner.cancel();
  NODAL_REQUIRE(!learner.learning() && !learner.feed(cc(0, 1, 1)));
}

void test_preset() {
  NodalLearnPreset preset;
  preset.name = "__default";
  NodalLearnMapping a;
  a.param = "Cutoff"; a.controller = 74; a.channel = 3; a.part = 1; a.mode = NodalLearnMode::RelativeSigned;
  a.invert = true; a.feedback_targets = 5;
  NodalLearnMapping b;
  b.param = "Cutoff"; b.controller = 75;                  // any part
  NodalLearnMapping c;
  c.param = "Mix"; c.controller = 7; c.part = 2;
  preset.mappings = {a, b, c};
  NODAL_REQUIRE(preset.find(cc(3, 74, 1)) == &preset.mappings[0]);
  NODAL_REQUIRE(preset.find(cc(0, 99, 1)) == nullptr);
  NODAL_REQUIRE(preset.find_by_param("Cutoff").size() == 2);
  // The JSON is the source's, and reads back to the same preset.
  const auto json = preset.to_json();
  NODAL_REQUIRE(json.find("\"version\": 1") != std::string::npos && json.find("\"paramName\": \"Cutoff\"") != std::string::npos);
  NODAL_REQUIRE(json.find("\"mode\": \"Relative Signed\"") != std::string::npos);
  NodalLearnPreset back;
  NODAL_REQUIRE(back.from_json(json));
  NODAL_REQUIRE(back.name == "__default" && back.mappings == preset.mappings);
  // Not a version 1 preset: refused, preset unchanged. A mapping without a part is for any part.
  NODAL_REQUIRE(!back.from_json(R"({"name":"x","version":2,"mappings":[]})"));
  NODAL_REQUIRE(!back.from_json("junk"));
  NODAL_REQUIRE(back.mappings.size() == 3);
  NodalLearnPreset old;
  NODAL_REQUIRE(old.from_json(R"({"name":"o","version":1,"mappings":[{"type":"ControlChange","mode":"Absolute","channel":0,"controller":5,"nrpn":0,"paramName":"Mix","feedbackTargets":0}]})"));
  NODAL_REQUIRE(old.mappings.size() == 1 && old.mappings[0].part == kNodalLearnAutoPart && !old.mappings[0].invert);
  // Clear MIDI Mapping removes the parameter's mappings for this part and for any part, not for another part.
  NODAL_REQUIRE(preset.clear_param("Cutoff", 1) == 2);
  NODAL_REQUIRE(preset.mappings.size() == 1 && preset.mappings[0].param == "Mix");
  NODAL_REQUIRE(preset.clear_param("Mix", 0) == 0);
}

NodalLearnMapping learned(uint8_t channel, uint8_t controller, const char* param) {
  NodalLearnMapping m;
  m.channel = channel;
  m.controller = controller;
  m.param = param;
  return m;
}

void test_merge_and_labels() {
  NodalLearnPreset preset;
  preset.default_feedback_targets = kNodalLearnFeedbackHost;
  // First mapping: no existing one needs a specific channel or part, so it widens.
  nodal_learn_merge(preset, learned(3, 74, "Cutoff"), 1);
  NODAL_REQUIRE(preset.mappings.size() == 1);
  NODAL_REQUIRE(preset.mappings[0].channel == kNodalLearnAllChannels && preset.mappings[0].part == kNodalLearnAutoPart);
  NODAL_REQUIRE(preset.mappings[0].feedback_targets == kNodalLearnFeedbackHost);
  // The same controller for another parameter replaces the first.
  nodal_learn_merge(preset, learned(0, 74, "Resonance"), 0);
  NODAL_REQUIRE(preset.mappings.size() == 1 && preset.mappings[0].param == "Resonance");
  // The same parameter again replaces its mapping, on every part.
  nodal_learn_merge(preset, learned(0, 21, "Resonance"), 0);
  NODAL_REQUIRE(preset.mappings.size() == 1 && preset.mappings[0].controller == 21);
  // A part-specific mapping for the parameter keeps the next one part-specific, for the clicked part.
  preset.mappings[0].part = 2;
  nodal_learn_merge(preset, learned(0, 22, "Resonance"), 1);
  NODAL_REQUIRE(preset.mappings.size() == 2);
  NODAL_REQUIRE(preset.mappings.back().part == 1 && preset.mappings.back().controller == 22);
  // A controller that is on a specific channel elsewhere keeps its channel.
  NodalLearnPreset other;
  NodalLearnMapping specific = learned(5, 10, "Mix");
  other.mappings.push_back(specific);
  nodal_learn_merge(other, learned(6, 10, "Gain"), 0);
  NODAL_REQUIRE(other.mappings.size() == 2 && other.mappings.back().channel == 6);
  nodal_learn_merge(other, learned(5, 10, "Cutoff"), 0);  // same source: replaces the channel 5 one only
  NODAL_REQUIRE(other.find_by_param("Mix").empty() && other.find_by_param("Gain").size() == 1);

  // Labels.
  NODAL_REQUIRE(nodal_learn_label(learned(0, 74, "x")) == "CC 74");
  NodalLearnMapping pb; pb.type = NodalLearnType::PitchBend;
  NodalLearnMapping at; at.type = NodalLearnType::ChannelPressure;
  NodalLearnMapping pp; pp.type = NodalLearnType::PolyPressure; pp.controller = 60;
  NODAL_REQUIRE(nodal_learn_label(pb) == "PB" && nodal_learn_label(at) == "AT" && nodal_learn_label(pp) == "PP 60");
  // A control's label follows the part: part-specific, any channel, or the channel the part listens on.
  NodalLearnPreset labels;
  auto any = learned(kNodalLearnAllChannels, 7, "Gain");
  auto for_part = learned(kNodalLearnAllChannels, 8, "Mix"); for_part.part = 2;
  auto on_channel = learned(4, 9, "Cutoff");
  labels.mappings = {any, for_part, on_channel};
  const auto channel_of = [](uint8_t part) { return static_cast<uint8_t>(part == 1 ? 4 : 16); };
  NODAL_REQUIRE(nodal_learn_label_for(labels, "Gain", 3, channel_of) == "CC 7");
  NODAL_REQUIRE(nodal_learn_label_for(labels, "Mix", 2, channel_of) == "CC 8");
  NODAL_REQUIRE(nodal_learn_label_for(labels, "Mix", 1, channel_of).empty());
  NODAL_REQUIRE(nodal_learn_label_for(labels, "Cutoff", 1, channel_of) == "CC 9");
  NODAL_REQUIRE(nodal_learn_label_for(labels, "Cutoff", 0, channel_of).empty());
}

void test_feedback_and_state() {
  NodalLearnMapping m = learned(2, 74, "Cutoff");
  const auto full = nodal_learn_feedback(m, 1.0f);
  NODAL_REQUIRE(full && full->a == 0xb2 && full->b == 74 && full->c == 127);
  const auto half = nodal_learn_feedback(m, 0.5f);
  NODAL_REQUIRE(half && half->c == 63);
  m.invert = true;
  NODAL_REQUIRE(nodal_learn_feedback(m, 1.0f)->c == 0);
  m.invert = false;
  m.channel = kNodalLearnAllChannels;
  NODAL_REQUIRE(nodal_learn_feedback(m, 0.0f)->a == 0xb0);
  m.type = NodalLearnType::PitchBend;
  const auto bend = nodal_learn_feedback(m, 1.0f);
  NODAL_REQUIRE(bend && bend->a == 0xe0 && bend->b == 0x7f && bend->c == 0x7f);
  m.type = NodalLearnType::ChannelPressure;
  NODAL_REQUIRE(nodal_learn_feedback(m, 1.0f)->b == 127);
  m.type = NodalLearnType::Nrpn;
  NODAL_REQUIRE(!nodal_learn_feedback(m, 1.0f));

  NodalLearnPreset preset;
  preset.name = "__default";
  preset.mappings = {learned(kNodalLearnAllChannels, 74, "Cutoff"), learned(1, 7, "Gain")};
  const auto bytes = nodal_learn_encode_state(preset, kNodalLearnSourceHost);
  const auto back = nodal_learn_decode_state(bytes.data(), bytes.size());
  NODAL_REQUIRE(back && back->preset.mappings == preset.mappings && back->sources == kNodalLearnSourceHost);
  // the older layout has no mask byte: the default sources
  const auto older = nodal_learn_decode_state(bytes.data(), bytes.size() - 1);
  NODAL_REQUIRE(older && older->sources == kNodalLearnDefaultSources && older->preset.mappings == preset.mappings);
  NODAL_REQUIRE(!nodal_learn_decode_state(bytes.data(), 3));
  NODAL_REQUIRE(!nodal_learn_decode_state(bytes.data(), 10));  // JSON longer than the bytes
  const std::vector<uint8_t> junk{4, 0, 0, 0, 'j', 'u', 'n', 'k'};
  NODAL_REQUIRE(!nodal_learn_decode_state(junk.data(), junk.size()));
}
}  // namespace

int main() {
  test_matching_and_apply();
  test_learning();
  test_preset();
  test_merge_and_labels();
  test_feedback_and_state();
  std::puts("native_nodal_midi_learn: PASS");
  return 0;
}
