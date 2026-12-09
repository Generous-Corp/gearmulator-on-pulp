#pragma once

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace pulp_importer_native_nodal {

// Stacking for the imported page layout. RmlUi paints positioned siblings in
// document order and has no `!important` (a declaration carrying it is a
// syntax error and the whole declaration is dropped), so the layers are set by
// specificity alone:
//   #bg (-1)  <  page roots (0)  <  every other body child (1)
// Footer controls, footer text and the focused-parameter tooltip are body
// children, so they sit above all three page roots regardless of where the
// export put them. Each page root is its own stacking context, so its live
// controls stay above its artwork without a z-index of their own. Combo popups
// are appended to the body with the skin's `.menubox { z-index: 100 }`, a
// class selector that outranks `body > *`, so they stay above everything.
inline constexpr std::string_view kNodalRmlStackingStyle =
    "<style>body > * { z-index: 1; } body > #bg { z-index: -1; } "
    "body > #page_1_main, body > #page_2_browser, body > #page_3_perf { z-index: 0; }</style>";

// RmlUi treats <img> as a replaced element and does not propagate display:none
// to children nested in it.  Usual Suspects' framework export uses that image as a
// page container. Keep the authored root and bitmap while adding the stacking
// rule needed to keep footer controls interactive.
inline bool rewrite_nodal_main_page_root(std::string& document) {
  const auto main_open = document.find("<img id=\"page_1_main\"");
  if (main_open == std::string::npos) return false;
  const auto open_end = document.find('>', main_open);
  if (open_end == std::string::npos) return false;
  // The page contains nested conditional <img> sprites.  Find the matching
  // root close rather than the first nested </img>.
  std::size_t cursor = open_end + 1;
  std::size_t close = std::string::npos;
  int image_depth = 1;
  while (image_depth > 0) {
    const auto next_open = document.find("<img", cursor);
    const auto next_close = document.find("</img>", cursor);
    if (next_close == std::string::npos) break;
    if (next_open != std::string::npos && next_open < next_close) {
      const auto nested_end = document.find('>', next_open);
      if (nested_end == std::string::npos) break;
      if (nested_end == 0 || document[nested_end - 1] != '/') ++image_depth;
      cursor = nested_end + 1;
    } else {
      --image_depth;
      if (image_depth == 0) close = next_close;
      cursor = next_close + std::strlen("</img>");
    }
  }
  if (close == std::string::npos) return false;
  const auto opening = document.substr(main_open, open_end - main_open + 1);
  if (opening.find("z-index: 0;") != std::string::npos) return false;
  const auto src = opening.find(" src=\"panel_1_main.png\"");
  if (src == std::string::npos) return false;

  // Turn the authored image root into a normal container. RmlUi treats an
  // <img> as a replaced element and will not paint its nested live controls;
  // the imported document uses that element as a page container.
  auto replacement = opening;
  replacement.replace(1, 3, "div");
  replacement.erase(src, std::string(" src=\"panel_1_main.png\"").size());
  const auto style = replacement.find(" style=\"");
  if (style == std::string::npos) return false;
  const auto style_end = replacement.find('"', style + 8);
  if (style_end == std::string::npos) return false;
  // The framework export puts the footer controls before this page image in the
  // document.  RmlUi paints positioned siblings in document order, so the
  // page container would otherwise cover the footer (and make it look as if
  // the lower half of the editor had vanished).  Keep the page as a lower
  // stacking layer; its nested controls remain visible inside that layer.
  replacement.insert(style_end,
                     " decorator: image(panel_1_main.png scale-none left top); z-index: 0;");
  const auto close_shift = static_cast<std::ptrdiff_t>(replacement.size()) -
                           static_cast<std::ptrdiff_t>(opening.size());
  document.replace(main_open, opening.size(), replacement);
  document.replace(static_cast<std::size_t>(static_cast<std::ptrdiff_t>(close) + close_shift),
                   std::strlen("</img>"), "</div>");
  // Footer controls are authored before the page image in the framework export.
  // Give positioned body siblings a higher layer while keeping the page
  // roots below them. This preserves the source coordinates and lets the
  // page's own nested controls paint normally.
  // RmlUi paints siblings in document order and does not reproduce the original framework's
  // source-specific stacking. Move the active page container before footer
  // siblings so those controls paint afterward and remain visible/clickable.
  const auto root_start = document.find("<div id=\"page_1_main\"");
  const auto bg_tag = document.find("<img id=\"bg\"");
  const auto bg_end = document.find("</img>", bg_tag);
  if (root_start != std::string::npos && bg_end != std::string::npos && root_start > bg_end) {
    std::size_t scan = root_start;
    int depth = 0;
    std::size_t root_end = std::string::npos;
    while (scan < document.size()) {
      const auto open = document.find("<div", scan);
      const auto close_tag = document.find("</div>", scan);
      if (close_tag == std::string::npos) break;
      if (open != std::string::npos && open < close_tag) {
        const auto open_end = document.find('>', open);
        if (open_end == std::string::npos) break;
        ++depth;
        scan = open_end + 1;
      } else {
        --depth;
        scan = close_tag + std::strlen("</div>");
        if (depth == 0) { root_end = scan; break; }
      }
    }
    if (root_end != std::string::npos) {
      auto root = document.substr(root_start, root_end - root_start);
      document.erase(root_start, root_end - root_start);
      const auto insert_at = document.find("</img>", document.find("<img id=\"bg\"")) + std::strlen("</img>");
      document.insert(insert_at, "\n" + root);
    }
  }

  const auto head_end = document.find("</head>");
  if (head_end != std::string::npos)
    document.insert(head_end, kNodalRmlStackingStyle);
  return true;
}

// The original editor lays its document out at a dp ratio of (editor width /
// authored width), so a `dp` length follows the editor size while a `px`
// length stays one editor pixel. The port lays the authored document out at a
// ratio of 1 and scales the whole of it by the same fit, which also scales
// `px`. Rewriting each layout `px` length as `px / fit` dp gives it the
// original's size again: a 2px list-entry border stays 2 editor pixels, and
// rows have the original's pitch. Lengths inside an @spritesheet block are
// rectangles in the sprite image, not layout, and stay as they are; comments
// are copied unchanged. Returns how many lengths were rewritten.
inline int scale_layout_px(std::string& rcss, float fit) {
  if (fit <= 0.0f) return 0;
  std::string out;
  out.reserve(rcss.size() + rcss.size() / 8);
  int rewritten = 0;
  size_t i = 0;
  const auto n = rcss.size();
  const auto is_ident = [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.';
  };
  while (i < n) {
    if (rcss.compare(i, 2, "/*") == 0) {
      const auto end = rcss.find("*/", i + 2);
      const auto stop = end == std::string::npos ? n : end + 2;
      out.append(rcss, i, stop - i);
      i = stop;
      continue;
    }
    if (rcss.compare(i, 12, "@spritesheet") == 0) {
      const auto open = rcss.find('{', i);
      const auto close = open == std::string::npos ? std::string::npos : rcss.find('}', open);
      const auto stop = close == std::string::npos ? n : close + 1;
      out.append(rcss, i, stop - i);
      i = stop;
      continue;
    }
    const char c = rcss[i];
    const bool starts_number = (std::isdigit(static_cast<unsigned char>(c)) ||
                                (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(rcss[i + 1])))) &&
                               (i == 0 || (!is_ident(rcss[i - 1]) || rcss[i - 1] == '-'));
    if (starts_number) {
      size_t j = i;
      while (j < n && (std::isdigit(static_cast<unsigned char>(rcss[j])) || rcss[j] == '.')) ++j;
      if (rcss.compare(j, 2, "px") == 0 && (j + 2 >= n || !is_ident(rcss[j + 2]))) {
        const auto value = std::strtof(rcss.substr(i, j - i).c_str(), nullptr) / fit;
        char text[32] = {};
        std::snprintf(text, sizeof(text), "%.4gdp", value);
        out += text;
        ++rewritten;
        i = j + 2;
        continue;
      }
      out.append(rcss, i, j - i);
      i = j;
      continue;
    }
    out += c;
    ++i;
  }
  rcss.swap(out);
  return rewritten;
}

}  // namespace pulp_importer_native_nodal
