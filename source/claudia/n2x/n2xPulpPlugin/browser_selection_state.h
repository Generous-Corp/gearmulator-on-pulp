#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <span>
#include <string_view>

namespace native_nodal {

inline bool browser_source_row_visible(std::string_view path,
                                       std::string_view filter,
                                       bool parent_expanded) {
  if (filter.empty()) return parent_expanded;
  return std::search(path.begin(), path.end(), filter.begin(), filter.end(),
                     [](unsigned char a, unsigned char b) {
                       return std::tolower(a) == std::tolower(b);
                     }) != path.end();
}

inline std::size_t preserve_browser_scroll(std::span<const std::size_t> visible_ids,
                                           int selected_id,
                                           std::size_t previous_scroll,
                                           std::size_t visible_count) {
  visible_count = std::max<std::size_t>(1, visible_count);
  const auto max_scroll = visible_ids.size() > visible_count
                              ? visible_ids.size() - visible_count : 0;
  const auto selected = selected_id < 0
                          ? visible_ids.end()
                          : std::find(visible_ids.begin(), visible_ids.end(),
                                      static_cast<std::size_t>(selected_id));
  if (selected == visible_ids.end()) return 0;
  auto scroll = std::min(previous_scroll, max_scroll);
  const auto selected_row = static_cast<std::size_t>(selected - visible_ids.begin());
  if (selected_row < scroll) scroll = selected_row;
  else if (selected_row >= scroll + visible_count) scroll = selected_row - visible_count + 1;
  return std::min(scroll, max_scroll);
}

} // namespace native_nodal
