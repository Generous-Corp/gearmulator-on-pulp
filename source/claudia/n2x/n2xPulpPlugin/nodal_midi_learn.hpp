#pragma once

// MIDI Learn as plain data and pure functions: the mappings a user learned, the
// preset that holds them (the source's JSON, version 1), which mapping an incoming
// event selects, what value it gives a parameter, and the learning state machine.
// Nothing here knows the processor, the editor or any thread, so each rule is
// testable on its own. The rules follow the source's MidiLearnMapping,
// MidiLearnPreset and MidiLearnTranslator.

#include "choc/text/choc_JSON.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pulp_importer_native_nodal {

// A short MIDI message: status byte (with channel) and two data bytes.
struct NodalMidiMessage {
  uint8_t a = 0, b = 0, c = 0;
};

enum class NodalLearnType : uint8_t { Invalid, ControlChange, PolyPressure, ChannelPressure, PitchBend, Nrpn };
enum class NodalLearnMode : uint8_t { Absolute, RelativeSigned, RelativeOffset };

inline constexpr uint8_t kNodalLearnAllChannels = 0xff;
inline constexpr uint8_t kNodalLearnAutoPart = 0xff;

inline NodalLearnType nodal_learn_type_of_status(uint8_t status) {
  switch (status & 0xf0) {
    case 0xb0: return NodalLearnType::ControlChange;
    case 0xa0: return NodalLearnType::PolyPressure;
    case 0xd0: return NodalLearnType::ChannelPressure;
    case 0xe0: return NodalLearnType::PitchBend;
    default: return NodalLearnType::Invalid;
  }
}

inline std::string_view nodal_learn_type_name(NodalLearnType type) {
  switch (type) {
    case NodalLearnType::PolyPressure: return "PolyPressure";
    case NodalLearnType::ChannelPressure: return "ChannelPressure";
    case NodalLearnType::PitchBend: return "PitchBend";
    case NodalLearnType::Nrpn: return "NRPN";
    default: return "ControlChange";
  }
}
inline NodalLearnType nodal_learn_type_from_name(std::string_view name) {
  for (const auto type : {NodalLearnType::PolyPressure, NodalLearnType::ChannelPressure,
                          NodalLearnType::PitchBend, NodalLearnType::Nrpn})
    if (name == nodal_learn_type_name(type)) return type;
  return NodalLearnType::ControlChange;
}
inline std::string_view nodal_learn_mode_name(NodalLearnMode mode) {
  switch (mode) {
    case NodalLearnMode::RelativeSigned: return "Relative Signed";
    case NodalLearnMode::RelativeOffset: return "Relative Offset";
    default: return "Absolute";
  }
}
inline NodalLearnMode nodal_learn_mode_from_name(std::string_view name) {
  for (const auto mode : {NodalLearnMode::RelativeSigned, NodalLearnMode::RelativeOffset})
    if (name == nodal_learn_mode_name(mode)) return mode;
  return NodalLearnMode::Absolute;
}

// The channel, controller and value an event carries, as the source reads them.
inline uint8_t nodal_learn_channel(const NodalMidiMessage& m) { return m.a & 0x0f; }
inline uint8_t nodal_learn_controller(const NodalMidiMessage& m) { return m.b; }
inline uint8_t nodal_learn_value(const NodalMidiMessage& m) {
  return (m.a & 0xf0) == 0xd0 ? m.b : m.c;
}

struct NodalLearnMapping {
  NodalLearnType type = NodalLearnType::ControlChange;
  NodalLearnMode mode = NodalLearnMode::Absolute;
  uint8_t channel = kNodalLearnAllChannels;
  uint8_t part = kNodalLearnAutoPart;
  uint8_t controller = 0;
  uint16_t nrpn = 0;
  std::string param;
  uint8_t feedback_targets = 0;
  bool invert = false;

  bool matches(NodalLearnType event_type, uint8_t event_channel, uint8_t event_controller) const {
    if (type != event_type) return false;
    if (channel != kNodalLearnAllChannels && channel != event_channel) return false;
    if (type == NodalLearnType::Nrpn) return nrpn == event_controller;
    if (type == NodalLearnType::ControlChange || type == NodalLearnType::PolyPressure)
      return controller == event_controller;
    return true;
  }
  bool matches(const NodalMidiMessage& m) const {
    const auto event_type = nodal_learn_type_of_status(m.a);
    return event_type != NodalLearnType::Invalid &&
           matches(event_type, nodal_learn_channel(m), nodal_learn_controller(m));
  }
  friend bool operator==(const NodalLearnMapping&, const NodalLearnMapping&) = default;
};

// The parameter value an incoming event gives: absolute events scale across the
// range, relative ones step by one, both after the optional inversion.
inline int nodal_learn_apply(const NodalLearnMapping& mapping, int current, int minimum,
                             int maximum, const NodalMidiMessage& m) {
  const auto value = nodal_learn_value(m);
  const auto step = [&](uint8_t increment, uint8_t decrement) {
    const uint8_t up = mapping.invert ? decrement : increment;
    const uint8_t down = mapping.invert ? increment : decrement;
    if (value == down) return std::max(minimum, current - 1);
    if (value == up) return std::min(maximum, current + 1);
    return current;
  };
  if (mapping.mode == NodalLearnMode::RelativeSigned) return step(0x01, 0x7f);
  if (mapping.mode == NodalLearnMode::RelativeOffset) return step(0x41, 0x3f);
  float normalized;
  if (mapping.type == NodalLearnType::PitchBend)
    normalized = ((static_cast<uint16_t>(m.c) << 7) | (m.b & 0x7f)) / 16383.0f;
  else if (mapping.type == NodalLearnType::ChannelPressure)
    normalized = m.b / 127.0f;
  else
    normalized = m.c / 127.0f;
  if (mapping.invert) normalized = 1.0f - normalized;
  return static_cast<int>(static_cast<float>(minimum) + normalized * static_cast<float>(maximum - minimum));
}

// How the values of a learning gesture look: a relative encoder, or an absolute control.
inline NodalLearnMode nodal_learn_detect_mode(const std::vector<uint8_t>& values) {
  bool low = false, high = false, mid = false;
  for (const auto v : values) {
    if (v <= 0x02) low = true;
    else if (v >= 0x7d) high = true;
    else if (v >= 0x3e && v <= 0x42) mid = true;
  }
  if (low && high) return NodalLearnMode::RelativeSigned;
  if (mid) return NodalLearnMode::RelativeOffset;
  return NodalLearnMode::Absolute;
}

class NodalLearnPreset {
 public:
  std::string name;
  uint8_t default_feedback_targets = 0;
  std::vector<NodalLearnMapping> mappings;

  const NodalLearnMapping* find(const NodalMidiMessage& m) const {
    for (const auto& mapping : mappings)
      if (mapping.matches(m)) return &mapping;
    return nullptr;
  }
  std::vector<const NodalLearnMapping*> find_by_param(std::string_view param) const {
    std::vector<const NodalLearnMapping*> found;
    for (const auto& mapping : mappings)
      if (mapping.param == param) found.push_back(&mapping);
    return found;
  }
  // Clear MIDI Mapping: removes the parameter's mappings that are for `part` or for any part.
  std::size_t clear_param(std::string_view param, uint8_t part) {
    const auto before = mappings.size();
    mappings.erase(std::remove_if(mappings.begin(), mappings.end(),
                                  [&](const NodalLearnMapping& m) {
                                    return m.param == param &&
                                           (m.part == kNodalLearnAutoPart || m.part == part);
                                  }),
                   mappings.end());
    return before - mappings.size();
  }

  // The source's JSON: name, version 1, mappings, defaultFeedbackTargets.
  std::string to_json() const {
    auto list = choc::value::createEmptyArray();
    for (const auto& m : mappings) {
      auto o = choc::value::createObject({});
      o.addMember("type", std::string(nodal_learn_type_name(m.type)));
      o.addMember("mode", std::string(nodal_learn_mode_name(m.mode)));
      o.addMember("channel", int32_t{m.channel});
      o.addMember("part", int32_t{m.part});
      o.addMember("controller", int32_t{m.controller});
      o.addMember("nrpn", int32_t{m.nrpn});
      o.addMember("paramName", m.param);
      o.addMember("feedbackTargets", int32_t{m.feedback_targets});
      o.addMember("invert", m.invert);
      list.addArrayElement(o);
    }
    auto root = choc::value::createObject({});
    root.addMember("name", name);
    root.addMember("version", int32_t{1});
    root.addMember("mappings", list);
    root.addMember("defaultFeedbackTargets", int32_t{default_feedback_targets});
    return choc::json::toString(root, true);
  }
  // False for text that is not a version 1 preset; the preset is then unchanged.
  bool from_json(std::string_view text) {
    choc::value::Value root;
    try { root = choc::json::parse(text); } catch (const std::exception&) { return false; }
    if (!root.isObject() || !root.hasObjectMember("version") || !number(root["version"], 0) ||
        *number(root["version"], 0) != 1)
      return false;
    NodalLearnPreset loaded;
    if (root.hasObjectMember("name") && root["name"].isString()) loaded.name = std::string(root["name"].getString());
    if (root.hasObjectMember("defaultFeedbackTargets"))
      loaded.default_feedback_targets = static_cast<uint8_t>(number(root["defaultFeedbackTargets"], 0).value_or(0));
    if (root.hasObjectMember("mappings") && root["mappings"].isArray()) {
      for (uint32_t i = 0; i < root["mappings"].size(); ++i) {
        const auto o = root["mappings"][i];
        if (!o.isObject()) continue;
        const auto get = [&](const char* key, int fallback) {
          return o.hasObjectMember(key) ? number(o[key], fallback).value_or(fallback) : fallback;
        };
        NodalLearnMapping m;
        if (o.hasObjectMember("type") && o["type"].isString()) m.type = nodal_learn_type_from_name(o["type"].getString());
        if (o.hasObjectMember("mode") && o["mode"].isString()) m.mode = nodal_learn_mode_from_name(o["mode"].getString());
        m.channel = static_cast<uint8_t>(get("channel", 0));
        m.part = static_cast<uint8_t>(get("part", kNodalLearnAutoPart));
        m.controller = static_cast<uint8_t>(get("controller", 0));
        m.nrpn = static_cast<uint16_t>(get("nrpn", 0));
        if (o.hasObjectMember("paramName") && o["paramName"].isString()) m.param = std::string(o["paramName"].getString());
        m.feedback_targets = static_cast<uint8_t>(get("feedbackTargets", 0));
        m.invert = o.hasObjectMember("invert") && o["invert"].isBool() && o["invert"].getBool();
        loaded.mappings.push_back(std::move(m));
      }
    }
    *this = std::move(loaded);
    return true;
  }

 private:
  static std::optional<int> number(const choc::value::ValueView& v, int) {
    if (v.isInt()) return static_cast<int>(v.get<int64_t>());
    if (v.isFloat()) return static_cast<int>(v.get<double>());
    if (v.isString()) return std::atoi(std::string(v.getString()).c_str());
    return std::nullopt;
  }
};

// Learning: an event of a learnable type fixes the type, channel and controller;
// further events of the same must bring a second distinct value (so a knob is
// turned both ways) and then the mapping is done.
class NodalLearner {
 public:
  static constexpr std::size_t kRequiredUniqueValues = 2;

  void start(std::string param) {
    learning_ = true;
    param_ = std::move(param);
    values_.clear();
  }
  void cancel() {
    learning_ = false;
    param_.clear();
    values_.clear();
  }
  bool learning() const { return learning_; }
  const std::string& param() const { return param_; }

  // Takes one event while learning. Returns the mapping once the gesture is complete.
  std::optional<NodalLearnMapping> feed(const NodalMidiMessage& m) {
    if (!learning_) return std::nullopt;
    const auto type = nodal_learn_type_of_status(m.a);
    if (type == NodalLearnType::Invalid) return std::nullopt;
    const auto channel = nodal_learn_channel(m), controller = nodal_learn_controller(m);
    const auto value = nodal_learn_value(m);
    if (values_.empty()) {
      type_ = type; channel_ = channel; controller_ = controller;
      values_.push_back(value);
      return std::nullopt;
    }
    if (type != type_ || channel != channel_) return std::nullopt;
    if ((type == NodalLearnType::ControlChange || type == NodalLearnType::PolyPressure) &&
        controller != controller_)
      return std::nullopt;
    if (std::find(values_.begin(), values_.end(), value) == values_.end()) values_.push_back(value);
    if (values_.size() < kRequiredUniqueValues) return std::nullopt;
    NodalLearnMapping mapping;
    mapping.type = type_;
    mapping.channel = channel_;
    mapping.controller = controller_;
    mapping.param = param_;
    mapping.mode = type_ == NodalLearnType::ControlChange ? nodal_learn_detect_mode(values_)
                                                         : NodalLearnMode::Absolute;
    cancel();
    return mapping;
  }

 private:
  bool learning_ = false;
  std::string param_;
  std::vector<uint8_t> values_;
  NodalLearnType type_ = NodalLearnType::ControlChange;
  uint8_t channel_ = 0, controller_ = 0;
};


// The sources whose events MIDI Learn listens to: one bit per source, as the
// source numbers them (Host 3, Physical 4). Both are on by default.
inline constexpr uint8_t kNodalLearnSourceHost = 1u << 3;
inline constexpr uint8_t kNodalLearnSourcePhysical = 1u << 4;
inline constexpr uint8_t kNodalLearnDefaultSources = kNodalLearnSourceHost | kNodalLearnSourcePhysical;

// Where a mapping sends feedback, one bit per target.
inline constexpr uint8_t kNodalLearnFeedbackDevice = 0x01;
inline constexpr uint8_t kNodalLearnFeedbackEditor = 0x02;
inline constexpr uint8_t kNodalLearnFeedbackHost = 0x04;
inline constexpr uint8_t kNodalLearnFeedbackPhysical = 0x08;

// What a control shows once it is mapped: "CC 74", "PB", "AT", "PP 60", "NRPN 5".
inline std::string nodal_learn_label(const NodalLearnMapping& mapping) {
  switch (mapping.type) {
    case NodalLearnType::ControlChange: return "CC " + std::to_string(mapping.controller);
    case NodalLearnType::PitchBend: return "PB";
    case NodalLearnType::ChannelPressure: return "AT";
    case NodalLearnType::PolyPressure: return "PP " + std::to_string(mapping.controller);
    case NodalLearnType::Nrpn: return "NRPN " + std::to_string(mapping.nrpn);
    default: return {};
  }
}

// The label of the control of `param` on `part`: the first mapping that reaches
// that part, from a part-specific mapping, an any-channel one, or one whose
// channel is the part's. `part_channel(part)` is the part's MIDI channel (16 when off).
template <class PartChannel>
std::string nodal_learn_label_for(const NodalLearnPreset& preset, std::string_view param,
                                  uint8_t part, PartChannel&& part_channel) {
  for (const auto* mapping : preset.find_by_param(param)) {
    if (mapping->part != kNodalLearnAutoPart) {
      if (mapping->part != part) continue;
      return nodal_learn_label(*mapping);
    }
    if (mapping->channel == kNodalLearnAllChannels) return nodal_learn_label(*mapping);
    if (part_channel(part) == mapping->channel) return nodal_learn_label(*mapping);
  }
  return {};
}

// A learned mapping joins the preset the way the editor adds it: the channel and
// part widen to any unless an existing mapping already needs them specific, and
// whatever the new mapping collides with (the same parameter on the same part,
// or the same controller on the same channel) is replaced. `selected_part` is
// the part of the control that was clicked.
inline void nodal_learn_merge(NodalLearnPreset& preset, NodalLearnMapping mapping,
                              std::optional<uint8_t> selected_part) {
  const auto same_source = [&](const NodalLearnMapping& m) {
    return m.type == mapping.type &&
           (m.type == NodalLearnType::ChannelPressure || m.type == NodalLearnType::PitchBend ||
            m.controller == mapping.controller);
  };
  const bool channel_specific = std::any_of(preset.mappings.begin(), preset.mappings.end(),
      [&](const NodalLearnMapping& m) { return same_source(m) && m.channel != kNodalLearnAllChannels; });
  const bool part_specific = std::any_of(preset.mappings.begin(), preset.mappings.end(),
      [&](const NodalLearnMapping& m) { return m.param == mapping.param && m.part != kNodalLearnAutoPart; });
  if (!channel_specific) mapping.channel = kNodalLearnAllChannels;
  if (!part_specific) mapping.part = kNodalLearnAutoPart;
  else if (selected_part) mapping.part = *selected_part;
  auto& all = preset.mappings;
  all.erase(std::remove_if(all.begin(), all.end(), [&](const NodalLearnMapping& m) {
              if (m.param == mapping.param) {
                if (mapping.part == kNodalLearnAutoPart || m.part == kNodalLearnAutoPart ||
                    m.part == mapping.part)
                  return true;
              }
              if (!same_source(m)) return false;
              if (mapping.channel == kNodalLearnAllChannels || m.channel == kNodalLearnAllChannels)
                return true;
              return m.channel == mapping.channel;
            }),
            all.end());
  mapping.feedback_targets = preset.default_feedback_targets;
  all.push_back(std::move(mapping));
}

// The message a mapping sends back for a parameter at `normalized` (0 to 1):
// always absolute, inverted when the mapping inverts. None for a type without
// feedback (NRPN).
inline std::optional<NodalMidiMessage> nodal_learn_feedback(const NodalLearnMapping& mapping,
                                                            float normalized) {
  if (mapping.invert) normalized = 1.0f - normalized;
  const auto value = static_cast<uint8_t>(std::clamp(normalized * 127.0f, 0.0f, 127.0f));
  const uint8_t channel = mapping.channel == kNodalLearnAllChannels ? 0 : (mapping.channel & 0x0f);
  switch (mapping.type) {
    case NodalLearnType::ControlChange:
      return NodalMidiMessage{static_cast<uint8_t>(0xb0 | channel), mapping.controller, value};
    case NodalLearnType::PolyPressure:
      return NodalMidiMessage{static_cast<uint8_t>(0xa0 | channel), mapping.controller, value};
    case NodalLearnType::ChannelPressure:
      return NodalMidiMessage{static_cast<uint8_t>(0xd0 | channel), value, 0};
    case NodalLearnType::PitchBend: {
      const auto bend = static_cast<uint16_t>(normalized * 16383.0f);
      return NodalMidiMessage{static_cast<uint8_t>(0xe0 | channel), static_cast<uint8_t>(bend & 0x7f),
                              static_cast<uint8_t>((bend >> 7) & 0x7f)};
    }
    default: return std::nullopt;
  }
}

// What a state keeps of MIDI Learn: the preset's JSON and the input-source mask,
// in the source's MDLN layout (length-prefixed JSON, then the mask byte; a chunk
// without the mask byte is the older layout and leaves the default sources).
inline std::vector<uint8_t> nodal_learn_encode_state(const NodalLearnPreset& preset, uint8_t sources) {
  const auto json = preset.to_json();
  std::vector<uint8_t> out;
  const auto size = static_cast<uint32_t>(json.size());
  for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(size >> (8 * i)));
  out.insert(out.end(), json.begin(), json.end());
  out.push_back(sources);
  return out;
}
struct NodalLearnState {
  NodalLearnPreset preset;
  uint8_t sources = kNodalLearnDefaultSources;
};
// Nothing when the bytes are not a well formed chunk with a version 1 preset.
inline std::optional<NodalLearnState> nodal_learn_decode_state(const uint8_t* data, std::size_t size) {
  if (size < 4) return std::nullopt;
  uint32_t length = 0;
  for (unsigned i = 0; i < 4; ++i) length |= uint32_t(data[i]) << (8 * i);
  if (length > size - 4) return std::nullopt;
  NodalLearnState state;
  if (!state.preset.from_json(std::string_view(reinterpret_cast<const char*>(data + 4), length)))
    return std::nullopt;
  if (size > 4 + length) state.sources = data[4 + length];
  return state;
}

}  // namespace pulp_importer_native_nodal
