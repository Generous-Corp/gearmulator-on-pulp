#pragma once

#include "nodal_editor_scale.hpp"
#include "nodal_test_hooks.hpp"
#include <pulp/canvas/canvas.hpp>
#include <pulp/format/host_quirks.hpp>
#include <pulp/format/plugin_descriptor.hpp>
#include <pulp/view/buttons.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <utility>

namespace pulp_importer_native_nodal {

// The authored Usual Suspects document is 2275x1197 design units. The editor
// opens at its 100 % scale (half the authored size) in a fixed design space
// that the host scales uniformly (a pinned design viewport), so every editor
// size keeps the authored aspect.
inline constexpr double kNodalAuthoredWidth = 2275.0;
inline constexpr double kNodalAuthoredHeight = 1197.0;
inline constexpr std::uint32_t kNodalEditorWidth =
    static_cast<std::uint32_t>(kNodalAuthoredDocumentWidth * kNodalRootScale);
inline constexpr std::uint32_t kNodalEditorHeight =
    static_cast<std::uint32_t>(kNodalAuthoredDocumentHeight * kNodalRootScale);
// The resize envelope spans the smallest and largest scales the editor offers.
inline constexpr std::uint32_t kNodalEditorMinWidth =
    static_cast<std::uint32_t>(kNodalAuthoredDocumentWidth * kNodalRootScale * 0.5f);
inline constexpr std::uint32_t kNodalEditorMaxWidth =
    static_cast<std::uint32_t>(kNodalAuthoredDocumentWidth * kNodalRootScale * 4.0f);

struct NodalEditorSize {
  std::uint32_t width = kNodalEditorWidth;
  std::uint32_t height = kNodalEditorHeight;
  friend bool operator==(const NodalEditorSize&, const NodalEditorSize&) = default;
};

[[nodiscard]] inline std::uint32_t nodal_editor_height_for_width(std::uint32_t width) {
  return static_cast<std::uint32_t>(
      std::lround(width * kNodalAuthoredHeight / kNodalAuthoredWidth));
}

// Proportional resize: project the dragged corner (start + delta) onto the
// authored aspect line, so horizontal, vertical and diagonal drags all grow
// or shrink the editor without ever distorting it. The result is clamped to
// the supported envelope and its height is derived from the snapped width.
[[nodiscard]] inline NodalEditorSize nodal_proportional_editor_size(
    double start_width, double start_height, double dx, double dy) {
  const double aw = kNodalAuthoredWidth, ah = kNodalAuthoredHeight;
  const double scale = ((start_width + dx) * aw + (start_height + dy) * ah) /
                       (aw * aw + ah * ah);
  const double width = std::clamp(scale * aw,
                                  static_cast<double>(kNodalEditorMinWidth),
                                  static_cast<double>(kNodalEditorMaxWidth));
  const auto snapped = static_cast<std::uint32_t>(std::lround(width));
  return {snapped, nodal_editor_height_for_width(snapped)};
}

// Host size hints: keep the editor's design space (its opening size), open at the stored
// scale, and lock the authored aspect. Min/max stay zero so hosts that own window resizing (CLAP,
// VST3, non-Logic AU hosts) keep their existing fixed-size behavior; the grip
// clamps its own requests to the supported envelope.
[[nodiscard]] inline pulp::format::ViewSize nodal_editor_view_size(
    double scale_percent = kNodalDefaultScalePercent) {
  const auto open = nodal_editor_size_for_scale(scale_percent);
  pulp::format::ViewSize hints{open.width, open.height, 0, 0, 0, 0};
  hints.aspect_ratio = kNodalAuthoredWidth / kNodalAuthoredHeight;
  hints.design_width = open.width;
  hints.design_height = open.height;
  hints.viewport_policy = pulp::format::ViewportPolicy::FixedDesign;
  return hints;
}

// The grip is shown only where the AU v2 adapter can honour a plug-in
// initiated resize: Logic's AU v2 container, the same host quirk the adapter
// gates on. Other hosts own window resizing, and an inert grip would mislead.
// PULP_NODAL_RESIZE_GRIP=1/0 forces it on/off for captures and diagnosis in a
// test-hook build (nodal_test_hooks.hpp).
[[nodiscard]] inline bool nodal_editor_owns_resize_grip() {
  if (const char* forced = NODAL_TEST_ENV("PULP_NODAL_RESIZE_GRIP"); forced && *forced)
    return std::strcmp(forced, "0") != 0;
  return pulp::format::detect_quirks().logic_au_v2_container_resize;
}

// Lower-right drag handle for hosts that give the plug-in no window resize
// affordance of its own (Logic's AU v2 container). It lives in the design
// space, over a corner of the authored skin that has no controls.
class NodalResizeGrip final : public pulp::view::ResizableCorner {
 public:
  static constexpr float kSize = 18.0f;

  using SizeQuery = std::function<NodalEditorSize()>;
  using ResizeRequest = std::function<bool(std::uint32_t, std::uint32_t)>;

  // `design` is the size of the space the grip lives in: the editor's opening
  // size.
  NodalResizeGrip(SizeQuery live_size, ResizeRequest request,
                  NodalEditorSize design = {})
      : live_size_(std::move(live_size)), request_(std::move(request)) {
    set_bounds({static_cast<float>(design.width) - kSize,
                static_cast<float>(design.height) - kSize, kSize, kSize});
    on_resize = [this](float dx, float dy) { drag_to(dx, dy); };
  }

  void on_mouse_down(pulp::view::Point position) override {
    start_ = live_size_ ? live_size_() : NodalEditorSize{};
    last_requested_ = start_;
    pulp::view::ResizableCorner::on_mouse_down(position);
  }

  void on_mouse_up(pulp::view::Point position) override {
    pulp::view::ResizableCorner::on_mouse_up(position);
    if (on_settled && last_requested_ != start_) on_settled(last_requested_);
  }

  // Told the size a drag ended on, once, when it changed the editor.
  std::function<void(NodalEditorSize)> on_settled;

  void paint(pulp::canvas::Canvas& canvas) override {
    // macOS 26 rounds the window corner; keep the hit box flush but inset the
    // ink so the grip is not masked.
    const float w = bounds().width, h = bounds().height;
    constexpr float kInset = 4.0f;
    canvas.set_stroke_color(pulp::canvas::Color::rgba8(255, 255, 255, 150));
    canvas.set_line_width(1.0f);
    for (int i = 0; i < 3; ++i) {
      const float offset = kInset + static_cast<float>(i) * 4.0f;
      canvas.stroke_line(w - offset, h - kInset, w - kInset, h - offset);
    }
  }

  [[nodiscard]] NodalEditorSize last_requested() const noexcept { return last_requested_; }

 private:
  // Deltas are cumulative from the drag start, in host window points (the
  // native movement channel), so the result does not drift as the pinned
  // viewport rescales underneath the cursor.
  void drag_to(float dx, float dy) {
    const auto next = nodal_proportional_editor_size(start_.width, start_.height, dx, dy);
    if (next == last_requested_ || !request_) return;
    if (request_(next.width, next.height)) last_requested_ = next;
  }

  SizeQuery live_size_;
  ResizeRequest request_;
  NodalEditorSize start_{};
  NodalEditorSize last_requested_{};
};

}  // namespace pulp_importer_native_nodal
