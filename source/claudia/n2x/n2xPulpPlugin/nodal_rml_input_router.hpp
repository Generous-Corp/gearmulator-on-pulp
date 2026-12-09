#pragma once

#include "nodal_test_hooks.hpp"
#include "nodal_rml_host_access.hpp"
#include "nodal_parameter_text.hpp"
#include "nodal_vm_map.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <functional>
#include <limits>
#include <optional>
#include <unordered_map>
#include <regex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pulp_importer_native_nodal {

// Compatibility input layer for the Usual Suspects RmlUi skin.  The original
// frontend registers C++ `knob` and `button` elements; Pulp's renderer-neutral
// backend intentionally does not guess those product semantics.  This small
// importer seam consumes the source attributes (`param`, `valueOn`,
// `buttonhittest`) without rewriting the RML or RCSS and routes writes through
// the same authoritative host access used by model setters.
class NodalRmlInputRouter final {
 public:
  explicit NodalRmlInputRouter(NodalRmlHostAccess& access,
                               float view_width = 840.0f,
                               float view_height = 442.0f)
      : access_(access), view_width_(view_width), view_height_(view_height) {}

  void set_view_size(float width, float height) {
    view_width_ = std::max(1.0f, width);
    view_height_ = std::max(1.0f, height);
  }

  // The imported Store button is a source-specific action whose popup is
  // owned by the Pulp host. Keep the presenter outside the router so the
  // router remains renderer-neutral while fitted host clicks still reach the
  // same menu path as native RmlUi action dispatch.
  void set_store_menu_presenter(std::function<bool()> presenter) {
    store_menu_presenter_ = std::move(presenter);
  }

  void set_popup_active_query(std::function<bool()> query) {
    popup_active_ = std::move(query);
  }

  // Parse only the source control attributes. This is deliberately tolerant
  // of formatting and additional custom elements used by future skins.
  void load(std::string_view document) {
    active_ = nullptr;
    controls_.clear();
    static const std::regex tag(
        R"(<(knob|button|input|combo)\b([^>]*?)(?:/>|>))",
        std::regex::icase);
    const std::string source(document);
    const auto ancestry = enclosing_state(source);
    for (std::sregex_iterator it(source.begin(), source.end(), tag), end;
         it != end; ++it) {
      const auto kind = (*it)[1].str();
      const auto attrs = (*it)[2].str();
      Control control;
      control.kind = kind == "knob" ? Kind::knob
                     : kind == "input" ? Kind::range
                     : kind == "combo" ? Kind::combo
                                         : Kind::button;
      control.is_combo = kind == "combo";
      control.id = attr(attrs, "id");
      control.parameter = attr(attrs, "param");
      if (control.parameter.empty() && control.kind == Kind::knob && control.id == "MasterVolume")
        control.parameter = "MasterVolume";
      control.value_on = parse_int(attr(attrs, "valueOn"));
      control.is_toggle = attr(attrs, "isToggle") == "1";
      const auto style = attr(attrs, "style");
      control.bounds = parse_rect(style);
      // Source coordinates are local to every positioned ancestor: the page
      // containers and nested panels such as the LFO2/arpeggiator images.
      // RmlUi applies those offsets; the compatibility router must apply all
      // of them too or controls land on the wrong row and steal clicks (for
      // example the octave LED being mistaken for the pitch knob, or the
      // LFO2 destination rows sitting on top of the LFO1 rows).
      const auto found = ancestry.find(static_cast<std::size_t>(it->position()));
      const Enclosing enclosing =
          found == ancestry.end() ? Enclosing{} : found->second;
      // Panels shown by a skin condition (data-class-juceConditionDisabled)
      // share coordinates with their alternatives; only the live DOM knows
      // which one is visible, so leave their controls to it.
      if (enclosing.conditional) continue;
      control.bounds.x += enclosing.x;
      control.bounds.y += enclosing.y;
      control.page = containing_page(source, it->position());
      if (control.bounds.w <= 0.0f || control.bounds.h <= 0.0f)
        continue;
      control.hit = control.bounds;

      // Usual Suspects authors each button's clickable pill as a
      // <buttonhittest> child positioned relative to the 70dp LED sprite.
      // RmlUi bubbles a click on that child to the button, so the authored
      // clickable area is the LED box plus the pill. Read the pill from the
      // document rather than from a per-id table: a hand-maintained table
      // drifts from the skin (RingMod was missing from it, so a click on the
      // RING MOD label landed on the overlapping Sync row).
      if (control.kind == Kind::button) {
        const auto tag_text = (*it)[0].str();
        if (!tag_text.ends_with("/>")) {
          const auto body = it->position() + tag_text.size();
          const auto close = source.find("</button>", body);
          const auto child = source.find("<buttonhittest", body);
          if (close != std::string::npos && child != std::string::npos && child < close) {
            const auto child_end = source.find('>', child);
            const auto pill = parse_rect(attr(
                source.substr(child, child_end - child + 1), "style"));
            if (pill.w > 0.0f && pill.h > 0.0f) {
              control.pill = Rect{control.bounds.x + pill.x, control.bounds.y + pill.y,
                                  pill.w, pill.h};
              control.hit = union_of(control.bounds, *control.pill);
            }
          }
        }
      }
      controls_.push_back(std::move(control));
    }
    for (auto& control : controls_) {
      if (control.kind != Kind::knob) continue;
      const auto base = nodal_vm_base(control.parameter);
      if (base.empty()) continue;
      const bool sensitivity = control.parameter.ends_with("Sens");
      const auto peer = sensitivity ? base : base + "Sens";
      if (std::any_of(controls_.begin(), controls_.end(), [&](const auto& candidate) {
            return candidate.kind == Kind::knob && candidate.parameter == peer;
          })) control.vm_base = base;
    }
  }

  // Test-only sweep through the same fitted hit path used by the production
  // editor. Returns {attempted, accepted}; callers gate it with an environment
  // variable so normal hosts never synthesize gestures.
  std::pair<int, int> automation_selftest() {
    int attempted = 0, accepted = 0;
    const auto scale = source_scale();
    const auto original_page = access_.rml_page();
    const auto original_vm_map = access_.rml_vm_map_mode();
    // The editor normally opens with VM Map disabled. Normalize to that state
    // before the first pass so a host that retained the overlay from a
    // previous session still gets a complete normal-control sweep.
    if (access_.rml_vm_map_mode()) {
      for (const auto& control : controls_) {
        if (control.id != "VMMAP") continue;
        const float x = (control.bounds.x + control.bounds.w * 0.5f) * scale;
        const float y = (control.bounds.y + control.bounds.h * 0.5f) * scale;
        (void)down(x, y);
        up(x, y);
        break;
      }
    }
    // Exercise every authored page through the same host page-selection seam
    // used by the tab buttons.  The router has the complete parsed document,
    // so this avoids synthetic coordinates while still respecting the active
    // page hit filter and catches controls that were previously invisible to
    // the production self-test.
    for (uint8_t page = 0; page != 3; ++page) {
      if (page != original_page && !access_.rml_select_page(page)) continue;
      for (const auto& control : controls_) {
        if (control.page != static_cast<int>(page)) continue;
        ++attempted;
        const float x = (control.bounds.x + control.bounds.w * 0.5f) * scale;
        const float y = (control.bounds.y + control.bounds.h * 0.5f) * scale;
        if (!down(x, y)) {
          if (NODAL_TEST_ENV("PULP_NODAL_AUTOMATION_SELFTEST_VERBOSE"))
            std::fprintf(stderr, "NODAL_AUTOMATION_SELFTEST rejected page=%u id=%s parameter=%s x=%.1f y=%.1f\n",
                         static_cast<unsigned>(page), control.id.c_str(),
                         control.parameter.c_str(), x, y);
          continue;
        }
        ++accepted;
        drag(x + 12.0f, y);
        up(x + 12.0f, y);
      }
      // VM Map changes which of each base/sensitivity overlay pair owns the
      // shared hit region. Run a second page-0 pass after activating it so
      // both halves of each authored pair are exercised.
      if (page == 0) {
        for (const auto& control : controls_) {
          if (control.id != "VMMAP") continue;
          const float x = (control.bounds.x + control.bounds.w * 0.5f) * scale;
          const float y = (control.bounds.y + control.bounds.h * 0.5f) * scale;
          (void)down(x, y); up(x, y);
          break;
        }
        for (const auto& control : controls_) {
          if (control.page != 0 || !control.parameter.ends_with("Sens")) continue;
          ++attempted;
          const float x = (control.bounds.x + control.bounds.w * 0.5f) * scale;
          const float y = (control.bounds.y + control.bounds.h * 0.5f) * scale;
          if (!down(x, y)) continue;
          ++accepted;
          drag(x + 12.0f, y); up(x + 12.0f, y);
        }
        for (const auto& control : controls_) {
          if (control.id != "VMMAP") continue;
          const float x = (control.bounds.x + control.bounds.w * 0.5f) * scale;
          const float y = (control.bounds.y + control.bounds.h * 0.5f) * scale;
          (void)down(x, y); up(x, y);
          break;
        }
      }
    }
    if (access_.rml_page() != original_page) (void)access_.rml_select_page(original_page);
    if (access_.rml_vm_map_mode() != original_vm_map) {
      for (const auto& control : controls_) {
        if (control.id != "VMMAP") continue;
        const float x = (control.bounds.x + control.bounds.w * 0.5f) * scale;
        const float y = (control.bounds.y + control.bounds.h * 0.5f) * scale;
        (void)down(x, y);
        up(x, y);
        break;
      }
    }
    return {attempted, accepted};
  }

  void move(float x, float y) {
    if (!active_) return;
    active_->last_x = source_x(x);
    active_->last_y = source_y(y);
  }

  [[nodiscard]] bool last_action_was_store() const noexcept {
    return last_action_was_store_;
  }

  // True when a control bound to a parameter is under the point on the page
  // in view; such a right-click belongs to that parameter.
  [[nodiscard]] bool parameter_at(float x, float y) const {
    return !parameter_name_at(x, y).empty();
  }

  // The parameter of the control under the point on the page in view, empty
  // when none is bound there.
  [[nodiscard]] std::string parameter_name_at(float x, float y) const {
    const auto sx = source_x(x);
    const auto sy = source_y(y);
    // The topmost control wins, as for a press; a base knob and its
    // sensitivity knob share a spot and only the one in view takes input.
    for (auto it = controls_.rbegin(); it != controls_.rend(); ++it) {
      if (it->parameter.empty()) continue;
      if (it->page >= 0 && it->page != static_cast<int>(access_.rml_page())) continue;
      if (!contains(*it, sx, sy)) continue;
      if (!it->vm_base.empty() && it->parameter.ends_with("Sens") != access_.rml_vm_map_mode())
        continue;
      return it->parameter;
    }
    return {};
  }

  // The parameter whose MIDI Learn overlay is under the point. The overlay is a
  // strip across the top of its control, at most `kLearnOverlayHeight` tall, as
  // the original's stylesheet leaves it; the rest of the control is not covered.
  static constexpr float kLearnOverlayHeight = 35.0f;
  [[nodiscard]] std::string learn_overlay_parameter_at(float x, float y) const {
    const auto sx = source_x(x);
    const auto sy = source_y(y);
    for (auto it = controls_.rbegin(); it != controls_.rend(); ++it) {
      if (it->parameter.empty()) continue;
      if (it->page >= 0 && it->page != static_cast<int>(access_.rml_page())) continue;
      const auto& box = it->bounds;
      const float height = std::min(box.h, kLearnOverlayHeight);
      if (sx < box.x || sx > box.x + box.w || sy < box.y || sy > box.y + height) continue;
      if (!it->vm_base.empty() && it->parameter.ends_with("Sens") != access_.rml_vm_map_mode())
        continue;
      return it->parameter;
    }
    return {};
  }

  bool down(float x, float y) {
    active_ = nullptr;
    pressed_button_.clear();
    last_action_was_store_ = false;
    const auto sx = source_x(x);
    const auto sy = source_y(y);
    // Popup geometry and selection belong exclusively to the live RmlUi DOM.
    // Even outside clicks must reach it for dismissal, without activating a
    // control underneath the menu through this compatibility path.
    if (popup_active_ && popup_active_()) return false;
    // The patch-manager's list and tree templates own their layout, scroll
    // position and opaque row IDs. Leave these hits to the live DOM; source
    // coordinates cannot identify a row after layout or scrolling.
    // Stacked selector LEDs intentionally overlap their 70dp sprite boxes
    // (the source skin advances rows by 37dp).  Resolve an overlapping hit by
    // the nearest authored row centre (the pill's, where authored) instead of whichever element happened
    // to be parsed last; this keeps the lower Octave/ModWheel rows reachable.
    // When expanded labels share that row centre, use the nearer authored x
    // centre as the deterministic tie-break (for example FilterKeytrack and
    // Distortion), preserving both original hit regions.
    const Control* nearest_choice = nullptr;
    float nearest_choice_distance = std::numeric_limits<float>::max();
    for (const auto& candidate : controls_) {
      if (candidate.page >= 0 && candidate.page != static_cast<int>(access_.rml_page()))
        continue;
      if (candidate.kind != Kind::button ||
          (!candidate.value_on && !candidate.is_toggle) ||
          !contains(candidate, sx, sy))
        continue;
      const float distance = std::abs(sy - row_center(candidate));
      const bool same_row =
          std::abs(distance - nearest_choice_distance) < 0.001f;
      const float candidate_x_distance = std::abs(sx - column_center(candidate));
      const float nearest_x_distance = nearest_choice == nullptr
                                          ? std::numeric_limits<float>::max()
                                          : std::abs(sx - column_center(*nearest_choice));
      if (distance < nearest_choice_distance ||
          (same_row && candidate_x_distance < nearest_x_distance)) {
        nearest_choice = &candidate;
        nearest_choice_distance = distance;
      }
    }
    if (nearest_choice) {
      debug("button", *nearest_choice, sx, sy, 0);
      pressed_button_ = nearest_choice->id;
      activate_button(*nearest_choice);
      return true;
    }
    for (auto it = controls_.rbegin(); it != controls_.rend(); ++it) {
      if (it->page >= 0 && it->page != static_cast<int>(access_.rml_page()))
        continue;
      if (!contains(*it, sx, sy)) continue;
      if (!it->vm_base.empty() &&
          it->parameter.ends_with("Sens") != access_.rml_vm_map_mode()) continue;
      // Combo boxes own their popup DOM in the RmlUi extension host. Let the
      // backend receive both the opening click and the menu-item click so the
      // active skin owns popup geometry and hit testing. The old router-side
      // grid was only a synthetic fallback and could report a state change
      // while drawing the menu at a different location.
      if (it->kind == Kind::combo) {
        return false;
      }
      if (it->kind == Kind::knob || it->kind == Kind::range) {
        it->start_x = sx;
        it->start_y = sy;
        it->start_value = (!it->vm_base.empty() && it->parameter.ends_with("Sens")
            ? nodal_vm_value(access_, it->vm_base)
            : access_.rml_read_parameter(it->parameter)).value_or(0);
        it->last_x = sx;
        it->last_y = sy;
        active_ = &*it;
        access_.rml_begin_parameter_gesture(active_->parameter);
        debug("down", *it, sx, sy, it->start_value);
        return true;
      }
      debug("button", *it, sx, sy, 0);
      pressed_button_ = it->id;
      return activate_button(*it);
    }
    return false;
  }

  // The button the last press activated, empty when it hit none (a knob, a combo, the document).
  const std::string& pressed_button() const { return pressed_button_; }

  void drag(float x, float y) {
    if (!active_) return;
    if (!active_->vm_base.empty() &&
        active_->parameter.ends_with("Sens") != access_.rml_vm_map_mode()) return;
    const auto sx = source_x(x);
    const auto sy = source_y(y);
    if (active_->kind == Kind::range) {
      const auto width = std::max(1.0f, active_->bounds.w);
      const auto max_value = parameter_max(*active_);
      const auto min_value = parameter_min(*active_);
      int next = active_->start_value;
      // Cocoa normally supplies absolute positions. Some AU hosts supply
      // per-event movement deltas instead; recognize those small coordinates
      // and accumulate them so the thumb keeps moving rather than clamping to
      // the left edge on every sample.
      if (sx >= active_->bounds.x - 20.0f &&
          sx <= active_->bounds.x + width + 20.0f) {
        const auto normalized = std::clamp((sx - active_->bounds.x) / width,
                                           0.0f, 1.0f);
        next = min_value + static_cast<int>(std::lround(
            normalized * (max_value - min_value)));
      } else {
        const auto delta = (sx - active_->last_x) + (active_->last_y - sy);
        next = std::clamp(active_->start_value + static_cast<int>(std::lround(
            delta / 20.0f * (max_value - min_value))), min_value, max_value);
        active_->start_value = next;
      }
      (void)access_.rml_write_parameter(active_->parameter, next);
      active_->last_x = sx;
      active_->last_y = sy;
      return;
    }
    const auto max_value = parameter_max(*active_);
    const auto delta = (sx - active_->start_x) + (active_->start_y - sy);
    const auto value = std::clamp(
        active_->start_value + static_cast<int>(std::lround(
            delta / 150.0f * (max_value - parameter_min(*active_)))),
        parameter_min(*active_), max_value);
    if (!active_->vm_base.empty() && active_->parameter.ends_with("Sens"))
      (void)nodal_vm_write(access_, active_->vm_base, value);
    else
      (void)access_.rml_write_parameter(active_->parameter, value);
    active_->last_x = sx;
    active_->last_y = sy;
  }

  void up(float, float) {
    if (active_) access_.rml_end_parameter_gesture(active_->parameter);
    active_ = nullptr;
  }

 private:
  enum class Kind { knob, button, range, combo };
  struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
  };
  struct Control {
    Kind kind = Kind::button;
    std::string id;
    std::string parameter;
    std::string vm_base;
    std::optional<int> value_on;
    bool is_toggle = false;
    bool is_combo = false;
    int page = -1;
    Rect bounds;
    // Clickable area: the authored box, extended by the buttonhittest pill.
    Rect hit;
    std::optional<Rect> pill;
    float start_x = 0.0f;
    float start_y = 0.0f;
    float last_x = 0.0f;
    float last_y = 0.0f;
    int start_value = 0;
  };

  static std::string attr(const std::string& attrs, std::string_view name) {
    const std::regex pattern("(?:^|\\s)" + std::string(name) +
                             R"(\s*=\s*["']([^"']*)["'])",
                             std::regex::icase);
    std::smatch match;
    return std::regex_search(attrs, match, pattern) ? match[1].str() : "";
  }

  static std::optional<int> parse_int(const std::string& value) {
    if (value.empty()) return std::nullopt;
    char* end = nullptr;
    const auto parsed = std::strtol(value.c_str(), &end, 10);
    return end != value.c_str() && *end == '\0' ? std::optional<int>(parsed)
                                               : std::nullopt;
  }

  static Rect parse_rect(const std::string& style) {
    Rect result;
    const std::regex property(R"((left|top|width|height)\s*:\s*([-+0-9.]+)dp?)",
                              std::regex::icase);
    for (std::sregex_iterator it(style.begin(), style.end(), property), end;
         it != end; ++it) {
      const auto value = std::strtof((*it)[2].str().c_str(), nullptr);
      const auto key = (*it)[1].str();
      if (key == "left") result.x = value;
      else if (key == "top") result.y = value;
      else if (key == "width") result.w = value;
      else if (key == "height") result.h = value;
    }
    return result;
  }

  struct Enclosing {
    float x = 0.0f;
    float y = 0.0f;
    bool conditional = false;
  };

  // One pass over the document's element structure: for every opening tag,
  // the summed left/top of its open ancestors and whether any of them is
  // conditionally displayed. The scan is quote-aware (skin conditions contain
  // '>' inside attribute values) and skips comments and the bodies of script
  // and style elements, whose Lua/RCSS text may contain '<'.
  static std::unordered_map<std::size_t, Enclosing> enclosing_state(
      const std::string& source) {
    struct Open {
      std::string name;
      Enclosing state;
    };
    std::vector<Open> stack;
    std::unordered_map<std::size_t, Enclosing> result;
    std::size_t pos = 0;
    while ((pos = source.find('<', pos)) != std::string::npos) {
      if (source.compare(pos, 4, "<!--") == 0) {
        const auto close = source.find("-->", pos);
        if (close == std::string::npos) break;
        pos = close + 3;
        continue;
      }
      const bool closing = pos + 1 < source.size() && source[pos + 1] == '/';
      auto cursor = pos + (closing ? 2 : 1);
      const auto name_start = cursor;
      while (cursor < source.size() &&
             (std::isalnum(static_cast<unsigned char>(source[cursor])) ||
              source[cursor] == '-' || source[cursor] == '_'))
        ++cursor;
      if (cursor == name_start) {  // not an element (<?xml, stray '<')
        ++pos;
        continue;
      }
      const auto name = source.substr(name_start, cursor - name_start);
      char quote = 0;
      while (cursor < source.size() && (quote || source[cursor] != '>')) {
        if (quote) {
          if (source[cursor] == quote) quote = 0;
        } else if (source[cursor] == '"' || source[cursor] == '\'') {
          quote = source[cursor];
        }
        ++cursor;
      }
      if (cursor >= source.size()) break;
      const auto tag_end = cursor;  // index of '>'
      if (closing) {
        for (auto open = stack.rbegin(); open != stack.rend(); ++open) {
          if (open->name == name) {
            stack.erase(std::next(open).base(), stack.end());
            break;
          }
        }
        pos = tag_end + 1;
        continue;
      }
      const Enclosing parent = stack.empty() ? Enclosing{} : stack.back().state;
      result[pos] = parent;
      const bool self_closing = source[tag_end - 1] == '/';
      if (!self_closing && (name == "script" || name == "style")) {
        const auto close = source.find("</" + name, tag_end);
        if (close == std::string::npos) break;
        pos = close;
        continue;
      }
      if (!self_closing) {
        const auto attrs = source.substr(name_start, tag_end - name_start);
        const auto rect = parse_rect(attr(attrs, "style"));
        Enclosing state = parent;
        state.x += rect.x;
        state.y += rect.y;
        state.conditional =
            parent.conditional ||
            attrs.find("data-class-juceConditionDisabled") != std::string::npos;
        stack.push_back({name, state});
      }
      pos = tag_end + 1;
    }
    return result;
  }

  static int containing_page(const std::string& source, std::size_t position) {
    constexpr std::array<std::string_view, 3> pages = {
        "page_1_main", "page_2_browser", "page_3_perf"};
    std::size_t best_open = std::string::npos;
    int best_index = -1;
    for (std::size_t index = 0; index < pages.size(); ++index) {
      const auto open = page_open(source, position, pages[index]);
      if (open != std::string::npos && (best_open == std::string::npos || open > best_open)) {
        best_open = open;
        best_index = static_cast<int>(index);
      }
    }
    return best_index;
  }

  static std::size_t page_open(const std::string& source, std::size_t position,
                               std::string_view page) {
    const auto quoted = source.rfind("id=\"" + std::string(page), position);
    const auto spaced = source.rfind("id = \"" + std::string(page), position);
    const auto token = quoted == std::string::npos ? spaced
                       : spaced == std::string::npos ? quoted
                                                     : std::max(quoted, spaced);
    if (token == std::string::npos) return token;
    return std::max(source.rfind("<img", token), source.rfind("<div", token));
  }

  // Keep pointer routing in the same fitted design space as the production
  // RmlUi document. The renderer fits the authored 2275x1197 root uniformly
  // (with the exact fitted viewport); using width-only conversion here caused
  // controls near the footer and right edge to miss their visual targets.
  float source_scale() const {
    return std::min(view_width_ / 2275.0f, view_height_ / 1197.0f);
  }
  float source_x(float x) const { return x / source_scale(); }
  float source_y(float y) const { return y / source_scale(); }

  static bool contains(const Control& control, float x, float y) {
    const float slop = (control.kind == Kind::knob || control.kind == Kind::range)
                           ? 8.0f
                           : 0.0f;
    return x >= control.hit.x - slop && x <= control.hit.x + control.hit.w + slop &&
           y >= control.hit.y - slop && y <= control.hit.y + control.hit.h + slop;
  }

  static Rect union_of(const Rect& a, const Rect& b) {
    const float left = std::min(a.x, b.x), top = std::min(a.y, b.y);
    return Rect{left, top, std::max(a.x + a.w, b.x + b.w) - left,
                std::max(a.y + a.h, b.y + b.h) - top};
  }

  // The row a user aims at: the authored pill when there is one (it carries
  // the label), otherwise the sprite box.
  static float row_center(const Control& control) {
    const auto& row = control.pill ? *control.pill : control.bounds;
    return row.y + row.h * 0.5f;
  }
  static float column_center(const Control& control) {
    const auto& row = control.pill ? *control.pill : control.bounds;
    return row.x + row.w * 0.5f;
  }

  static int parameter_max(const Control& control) {
    if (control.parameter == "MasterVolume") return 255;
    if (control.value_on) return std::max(1, *control.value_on);
    const auto* metadata = nodal_parameter_description(control.vm_base.empty() ? control.parameter : control.vm_base);
    return metadata ? metadata->maximum : 0;
  }

  static int parameter_min(const Control& control) {
    const auto* metadata = nodal_parameter_description(control.vm_base.empty() ? control.parameter : control.vm_base);
    return metadata ? metadata->minimum : 0;
  }

  bool activate_button(const Control& control) {
    if (control.id == "button_store") {
      last_action_was_store_ = true;
      return store_menu_presenter_ ? store_menu_presenter_() : false;
    }
    if (control.id == "button_1_main") return access_.rml_select_page(0);
    if (control.id == "button_2_browser") return access_.rml_select_page(1);
    if (control.id == "button_3_perf") return access_.rml_select_page(2);
    if (control.id == "PresetNext") return access_.rml_step_preset(true);
    if (control.id == "PresetPrev") return access_.rml_step_preset(false);
    if (control.id == "Panic") return access_.rml_button_action("Panic");
    if (control.id == "VMMAP") return access_.rml_button_action("VMMAP");
    if (control.id == "ArpHold") return access_.rml_button_action("ArpHold");
    if (control.id == "ArpEnabled") return access_.rml_button_action("ArpEnabled");
    if (control.id == "PerfSlotActiveA" || control.id == "PerfSlotActiveB" ||
        control.id == "PerfSlotActiveC" || control.id == "PerfSlotActiveD")
      return access_.rml_button_action(control.id);
    if (control.id == "Program" || control.id == "Performance")
      return access_.rml_button_action(control.id);
    if (control.id == "O2Pitch_LED") {
      const auto value = access_.rml_read_parameter("Osc2Pitch");
      return value && access_.rml_write_parameter("Osc2Pitch", (*value / 12) * 12);
    }
    if (control.parameter.empty()) return false;
    if (control.value_on) {
      access_.rml_begin_parameter_gesture(control.parameter);
      const bool wrote = access_.rml_write_parameter(control.parameter, *control.value_on);
      access_.rml_end_parameter_gesture(control.parameter);
      debug_write(control, *control.value_on, wrote,
                  access_.rml_read_parameter(control.parameter));
      return wrote;
    }
    const auto current = access_.rml_read_parameter(control.parameter);
    if (current) {
      const int next = *current ? 0 : 1;
      access_.rml_begin_parameter_gesture(control.parameter);
      const bool wrote = access_.rml_write_parameter(control.parameter, next);
      access_.rml_end_parameter_gesture(control.parameter);
      debug_write(control, next, wrote,
                  access_.rml_read_parameter(control.parameter));
      return wrote;
    }
    return false;
  }

  static void debug(const char* event, const Control& control, float x, float y,
                    int value) {
    if (!NODAL_TEST_ENV("NODAL_RML_ROUTER_DEBUG")) return;
    std::fprintf(stderr, "RML_ROUTER %s id=%s page=%d param=%s x=%.1f y=%.1f value=%d\n",
                 event, control.id.c_str(), control.page, control.parameter.c_str(), x, y,
                 value);
  }

  static void debug_write(const Control& control, int requested, bool wrote,
                          std::optional<int> observed) {
    if (!NODAL_TEST_ENV("NODAL_RML_ROUTER_DEBUG")) return;
    std::fprintf(stderr,
                 "RML_ROUTER write id=%s param=%s requested=%d wrote=%d observed=%d\n",
                 control.id.c_str(), control.parameter.c_str(), requested,
                 wrote ? 1 : 0, observed.value_or(-1));
  }

  NodalRmlHostAccess& access_;
  std::function<bool()> store_menu_presenter_;
  float view_width_;
  float view_height_;
  std::vector<Control> controls_;
  Control* active_ = nullptr;
  std::string pressed_button_;
  std::function<bool()> popup_active_;
  bool last_action_was_store_ = false;
};

}  // namespace pulp_importer_native_nodal
