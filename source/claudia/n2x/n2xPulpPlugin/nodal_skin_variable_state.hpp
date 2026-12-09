#pragma once
#include "nodal_skin_variables.hpp"
#include <algorithm>
#include <span>

namespace pulp_importer_native_nodal {
inline constexpr size_t nodal_max_skin_state = 1024 * 1024;
inline std::string
nodal_skin_value_string(const NodalSkinVariables::Value &value) {
  if (const auto *integer = std::get_if<int64_t>(&value))
    return "i" + std::to_string(*integer);
  return "s" + std::get<std::string>(value);
}
inline NodalSkinVariables::Value
nodal_skin_value_parse(const std::string &value) {
  if (value.empty())
    return std::string{};
  if (value[0] == 'i') {
    try {
      return static_cast<int64_t>(std::stoll(value.substr(1)));
    } catch (...) {
      return int64_t{0};
    }
  }
  return value[0] == 's' ? value.substr(1) : value;
}
// Source SKNV version 1, little endian on supported macOS architectures.
// Empty instance scope emits no chunk, matching upstream saveChunkData.
inline std::optional<std::vector<uint8_t>>
nodal_encode_skin_state(const NodalSkinVariables::Values &values,
                        bool include_empty = false) {
  if (values.empty() && !include_empty)
    return std::vector<uint8_t>{};
  std::vector<uint8_t> bytes{'S', 'K', 'N', 'V'};
  const auto write = [&](uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
      bytes.push_back(uint8_t(value >> (8 * i)));
  };
  write(1);
  write(0);
  write(static_cast<uint32_t>(values.size()));
  for (const auto &[name, value] : values) {
    const auto encoded = nodal_skin_value_string(value);
    if (name.size() > nodal_max_skin_state ||
        encoded.size() > nodal_max_skin_state ||
        bytes.size() + 8 + name.size() + encoded.size() > nodal_max_skin_state)
      return {};
    write(static_cast<uint32_t>(name.size()));
    bytes.insert(bytes.end(), name.begin(), name.end());
    write(static_cast<uint32_t>(encoded.size()));
    bytes.insert(bytes.end(), encoded.begin(), encoded.end());
  }
  const auto length = static_cast<uint32_t>(bytes.size() - 12);
  for (unsigned i = 0; i < 4; ++i)
    bytes[8 + i] = uint8_t(length >> (8 * i));
  return bytes;
}
// nullopt rejects malformed data atomically; empty bytes are an absent chunk.
inline std::optional<NodalSkinVariables::Values>
nodal_decode_skin_state(std::span<const uint8_t> bytes) {
  NodalSkinVariables::Values values;
  if (bytes.empty())
    return values;
  if (bytes.size() < 16 || bytes.size() > nodal_max_skin_state ||
      !std::equal(bytes.begin(), bytes.begin() + 4, "SKNV"))
    return {};
  size_t offset = 4;
  const auto read = [&](uint32_t &value) {
    if (bytes.size() - offset < 4)
      return false;
    value = 0;
    for (unsigned i = 0; i < 4; ++i)
      value |= uint32_t(bytes[offset++]) << (8 * i);
    return true;
  };
  uint32_t version, length, count;
  if (!read(version) || version != 1 || !read(length) ||
      length != bytes.size() - 12 || !read(count) ||
      count > (bytes.size() - 16) / 8)
    return {};
  const auto string = [&](std::string &text) {
    uint32_t length;
    if (!read(length) || length > bytes.size() - offset)
      return false;
    text.assign(reinterpret_cast<const char *>(bytes.data() + offset), length);
    offset += length;
    return true;
  };
  for (uint32_t i = 0; i < count; ++i) {
    std::string name, value;
    if (!string(name) || !string(value))
      return {};
    if (!name.empty())
      values.insert_or_assign(name, nodal_skin_value_parse(value));
  }
  if (offset != bytes.size())
    return {};
  return values;
}
} // namespace pulp_importer_native_nodal
