#pragma once

#include <pulp/runtime/trace.hpp>

#include <pulp/canvas/canvas.hpp>
#include <pulp/view/rmlui_backend.hpp>

#include "nodal_rml_texture_cache.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <optional>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

// Lowers the renderer-neutral RmlUi command stream to a live Pulp Canvas.
// This adapter is deliberately small and explicit: Skia/CoreGraphics own image
// decoding and text shaping. Transform and scissor state is lowered through
// Canvas save/restore scopes so the command stream remains isolated per draw.
// Which authored image assets are downscaled with the high-quality filter: the
// page background and the round/part button sprites. The three page-tab
// sprites and every knob/panel asset keep the default filter, which measured
// closer to the source plug-in for them.
inline bool nodal_sprite_uses_high_quality_filter(const std::string& path) {
  if (path == "background.png") return true;
  if (path.rfind("button_", 0) != 0) return false;
  for (const char* tab : {"button_main", "button_browser", "button_perf"})
    if (path.rfind(tab, 0) == 0) return false;
  return true;
}

// The shared stylesheet's lock and link marks are tinted by the skin, and the
// Settings window's check mark by its `image-color`.
inline bool nodal_glyph_is_tinted(std::string_view path) {
  const auto name = path.substr(path.find_last_of('/') == std::string_view::npos ? 0 : path.find_last_of('/') + 1);
  return name == "lock.png" || name == "link.png" || name == "check.png";
}

class NodalRmlCanvasRenderer final : public pulp::view::rmlui::RenderInterface {
 public:
  // `textures` outlives the renderer (one renderer is built per host paint)
  // and lets every draw pass a content key, so the canvas never hashes a
  // texture per draw. Without it, draws are unkeyed as before.
  explicit NodalRmlCanvasRenderer(pulp::canvas::Canvas& canvas,
                                  NodalRmlTextureCache* textures = nullptr)
      : canvas_(canvas), textures_(textures) {}

  void begin_frame(std::uint32_t width, std::uint32_t height) override {
    width_ = width;
    height_ = height;
    commands_ = 0;
    unsupported_ = false;
    // RmlUi may submit transformed geometry. Canvas::set_transform composes
    // those matrices onto the host paint transform only after the inbound
    // baseline has been captured. CanvasWidget normally captures it before a
    // View paints, but this renderer is also used by direct format-host paths
    // where that outer wrapper is not guaranteed. Capture at the renderer
    // boundary so transformed RmlUi commands cannot drop the host/DPI frame.
    canvas_.capture_paint_baseline_transform();
    canvas_.save();
    // AppKit plugin views hand CoreGraphics a top-left CTM
    // (CoreGraphicsCanvas is constructed with flip_y=false). Other Canvas
    // backends retain the historical bottom-left device baseline. Reflect
    // only the latter; applying this to the AU view in Logic flips the whole
    // document a second time.
    // The format host, rather than the Canvas implementation, determines
    // whether AppKit supplied the top-down CTM. CLAP's CoreGraphics path uses
    // the standalone orientation and still needs the reflection; the AU
    // plugin-view target opts into NODAL_RML_APPKIT_TOP_LEFT below.
    // The production Nodal RmlUi document is authored in AppKit top-left
    // coordinates. This renderer is compiled into the shared Core target, so
    // a format-target macro cannot safely control orientation here; keeping
    // the decision at this source boundary prevents AU/CLAP target drift.
    document_y_flip_ = false;
    if (document_y_flip_)
      canvas_.set_transform(1.0f, 0.0f, 0.0f, -1.0f, 0.0f,
                            static_cast<float>(height));
  }

  void submit(const pulp::view::rmlui::DrawCommand& command) override {
    ++commands_;
    // Backend command bounds already include the mesh minimum and RmlUi's
    // translation. Vertex payloads retain their original local coordinates.
    // Subtract the minimum once to avoid moving glyphs/sprites twice.
    float offset_x = command.x, offset_y = command.y;
    if (command.indices && !command.indices->empty() &&
        (!command.vertices || command.vertices->empty())) {
      unsupported_ = true;
      return;
    }
    if (command.vertices && !command.vertices->empty()) {
      float min_x = std::numeric_limits<float>::infinity();
      float min_y = std::numeric_limits<float>::infinity();
      for (const auto& vertex : *command.vertices) {
        min_x = std::min(min_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
      }
      offset_x -= min_x;
      offset_y -= min_y;
      if (command.indices)
        for (const auto index : *command.indices)
          if (index >= command.vertices->size()) {
            unsupported_ = true;
            return;
          }
    }
    const bool scoped = command.transform_enabled || command.scissor_enabled;
    if (scoped) canvas_.save();
    // RmlUi scissors are in window coordinates regardless of the geometry's
    // transform. The frame's host-coordinate conversion still applies.
    if (command.scissor_enabled)
      canvas_.clip_rect(static_cast<float>(command.scissor.x),
                        static_cast<float>(command.scissor.y),
                        static_cast<float>(command.scissor.width),
                        static_cast<float>(command.scissor.height));
    if (command.transform_enabled) {
      const auto& m = command.transform;
      // RmlUi's 4x4 matrix is column-major; Canvas consumes the affine
      // [a c e; b d f] subset used by the 2D document renderer.
      // The frame owns the document-space top-left counter-transform. RmlUi's
      // command matrix is local to that document; concatenate it so the page
      // artwork and its live children share the same orientation. Replacing
      // the matrix here silently drops the frame transform for transformed
      // page commands and separates the artwork from the controls.
      canvas_.concat_transform(m[0], m[1], m[4], m[5], m[12], m[13]);
    }
    if (command.kind == pulp::view::rmlui::DrawCommand::Kind::texture &&
        command.texture_bytes && !command.texture_bytes->empty()) {
      if (draw_texture(command, offset_x, offset_y)) {
        if (scoped) canvas_.restore();
        return;
      }
    }
    if (command.vertices && command.indices && !command.indices->empty()) {
      const auto& vertices = *command.vertices;
      const auto& indices = *command.indices;
      for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        if (indices[i] >= vertices.size() || indices[i + 1] >= vertices.size() ||
            indices[i + 2] >= vertices.size()) {
          unsupported_ = true;
          continue;
        }
        // RmlUi emits a filled rectangle as two triangles sharing a diagonal.
        // Filling them separately leaves an anti-aliased seam along that
        // diagonal on translucent or dark fills, so a single-colour quad is
        // filled as one polygon.
        if (const auto quad = solid_quad(vertices, indices, i)) {
          canvas_.set_fill_color(fill_colour(vertices[(*quad)[0]].colour));
          pulp::canvas::Point2D polygon[] = {
              {vertices[(*quad)[0]].x + offset_x, vertices[(*quad)[0]].y + offset_y},
              {vertices[(*quad)[1]].x + offset_x, vertices[(*quad)[1]].y + offset_y},
              {vertices[(*quad)[2]].x + offset_x, vertices[(*quad)[2]].y + offset_y},
              {vertices[(*quad)[3]].x + offset_x, vertices[(*quad)[3]].y + offset_y}};
          snap_to_device_pixels(polygon);
          canvas_.fill_path(polygon, 4);
          i += 3;
          continue;
        }
        const auto& first = vertices[indices[i]];
        canvas_.set_fill_color(fill_colour(first.colour));
        const pulp::canvas::Point2D triangle[] = {
            {first.x + offset_x, first.y + offset_y},
            {vertices[indices[i + 1]].x + offset_x,
             vertices[indices[i + 1]].y + offset_y},
            {vertices[indices[i + 2]].x + offset_x,
             vertices[indices[i + 2]].y + offset_y}};
        canvas_.fill_path(triangle, 3);
      }
      if (scoped) canvas_.restore();
      return;
    }
    if (command.kind == pulp::view::rmlui::DrawCommand::Kind::text && !command.text.empty()) {
      canvas_.fill_text(command.text, command.x, command.y);
      if (scoped) canvas_.restore();
      return;
    }
    canvas_.set_fill_color(pulp::canvas::Color::rgba(1.0f, 1.0f, 1.0f, 1.0f));
    canvas_.fill_rect(command.x, command.y, command.width, command.height);
    if (scoped) canvas_.restore();
  }

  void end_frame() override { canvas_.restore(); }

  [[nodiscard]] std::uint32_t command_count() const noexcept { return commands_; }
  [[nodiscard]] bool had_unsupported_features() const noexcept { return unsupported_; }
  [[nodiscard]] std::uint32_t width() const noexcept { return width_; }
  [[nodiscard]] std::uint32_t height() const noexcept { return height_; }

 private:
  struct Bounds {
    float min_x = std::numeric_limits<float>::infinity();
    float min_y = std::numeric_limits<float>::infinity();
    float max_x = -std::numeric_limits<float>::infinity();
    float max_y = -std::numeric_limits<float>::infinity();

    void include(float x, float y) {
      min_x = std::min(min_x, x);
      min_y = std::min(min_y, y);
      max_x = std::max(max_x, x);
      max_y = std::max(max_y, y);
    }
    [[nodiscard]] bool valid() const noexcept {
      return std::isfinite(min_x) && std::isfinite(min_y) &&
             std::isfinite(max_x) && std::isfinite(max_y) &&
             max_x > min_x && max_y > min_y;
    }
  };

  static Bounds bounds_for_triangle(
      const std::vector<pulp::view::rmlui::DrawVertex>& vertices,
                                    const std::vector<std::uint32_t>& indices,
                                    std::size_t offset, float x, float y,
                                    bool uv) {
    Bounds result;
    for (std::size_t n = 0; n != 3; ++n) {
      const auto& vertex = vertices[indices[offset + n]];
      result.include(uv ? vertex.u : vertex.x + x,
                     uv ? vertex.v : vertex.y + y);
    }
    return result;
  }

  bool draw_texture(const pulp::view::rmlui::DrawCommand& command, float offset_x, float offset_y) {
    PULP_TRACE_SCOPE_NAMED("render", "rmlui_draw_texture");
    const auto& bytes = *command.texture_bytes;
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
    const auto& vertices = command.vertices;
    const auto& indices = command.indices;
    const bool has_dimensions = command.texture_width > 0 && command.texture_height > 0;
    // RenderAdapter leaves texture_path empty only for GenerateTexture, whose
    // contract is raw premultiplied RGBA8. Do not infer the format solely from
    // byte count: an encoded asset can coincidentally have width*height*4 bytes.
    const bool raw_rgba = command.texture_path.empty() && has_dimensions &&
                          bytes.size() == static_cast<std::size_t>(command.texture_width) *
                                              static_cast<std::size_t>(command.texture_height) * 4u;

    // RmlUi's generated glyph atlases are raw RGBA and carry the CSS text
    // colour in each quad's vertex colour. Canvas image draws have no tint
    // parameter, so preserve that colour at this seam instead of silently
    // drawing the atlas' white texels. Encoded image assets keep their normal
    // path and are never modified.
    // Reuse the scratch storage across draw commands. RmlUi can emit many
    // glyph-atlas quads per frame; allocating a fresh tint buffer for each
    // quad made knob feedback contend with the UI allocator.
    const bool tint_atlas = raw_rgba && vertices && !vertices->empty();
    const auto apply_tint = [&](std::vector<std::uint8_t>& pixels) {
      const auto tint = unpack((*vertices)[0].colour);
      const auto to_byte = [](float value) -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
      };
      for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const auto alpha = pixels[i + 3];
        pixels[i + 0] = static_cast<std::uint8_t>(
            (static_cast<unsigned>(to_byte(tint.r)) * alpha + 127u) / 255u);
        pixels[i + 1] = static_cast<std::uint8_t>(
            (static_cast<unsigned>(to_byte(tint.g)) * alpha + 127u) / 255u);
        pixels[i + 2] = static_cast<std::uint8_t>(
            (static_cast<unsigned>(to_byte(tint.b)) * alpha + 127u) / 255u);
      }
    };
    // With a texture cache, each (texture, tint) is tinted and hashed once
    // per texture lifetime, and every draw carries that content key.
    std::string key;
    thread_local std::vector<std::uint8_t> tinted;
    if (textures_) {
      const auto& entry = tint_atlas
          ? textures_->tinted(command.texture_bytes, (*vertices)[0].colour, apply_tint)
          : textures_->untinted(command.texture_bytes);
      data = entry.data();
      key = entry.key;
      if (!data) return false;
    } else if (tint_atlas) {
      tinted.assign(bytes.begin(), bytes.end());
      apply_tint(tinted);
      data = tinted.data();
    }

    // RmlUi has no layer support here, so it folds an element's opacity into
    // the (premultiplied) vertex colour of its image quads. Encoded image
    // assets would otherwise draw at full strength: apply that alpha as the
    // canvas opacity, and skip a fully transparent quad. (Atlas glyphs are
    // handled by the tint above.)
    float image_opacity = 1.0f;
    if (!raw_rgba && vertices && !vertices->empty())
      image_opacity = static_cast<float>((*vertices)[0].colour & 0xffu) / 255.0f;

    // The lock and link marks are one-colour glyphs the skin tints with
    // `image-color`. Canvas image draws carry no tint, so a glyph is drawn into
    // a layer and the tint laid over it where the glyph has alpha.
    std::optional<pulp::canvas::Color> glyph_tint;
    if (!raw_rgba && vertices && !vertices->empty() && nodal_glyph_is_tinted(command.texture_path)) {
      const auto premultiplied = unpack((*vertices)[0].colour);
      if (premultiplied.a > 0.0f) {
        const auto unmultiplied = pulp::canvas::Color::rgba(
            std::min(premultiplied.r / premultiplied.a, 1.0f),
            std::min(premultiplied.g / premultiplied.a, 1.0f),
            std::min(premultiplied.b / premultiplied.a, 1.0f), 1.0f);
        glyph_tint = unmultiplied;
      }
    }

    // The page background and the button sprites (which carry their labels)
    // are drawn well below their authored size; the high-quality filter keeps
    // them as crisp as the source plug-in's. Knob frames and the panel
    // artwork measure closer to the source with the default filter, so they keep it.
    const auto& path = command.texture_path;
    const bool crisp_sprite = !raw_rgba && nodal_sprite_uses_high_quality_filter(path);

    auto draw_region = [&](const Bounds& destination, const Bounds& uv) {
      if (!destination.valid() || !uv.valid()) return false;
      if (image_opacity <= 0.0f) return true;
      const float sx = std::clamp(uv.min_x, 0.0f, 1.0f) * command.texture_width;
      const float sy = std::clamp(uv.min_y, 0.0f, 1.0f) * command.texture_height;
      const float ex = std::clamp(uv.max_x, 0.0f, 1.0f) * command.texture_width;
      const float ey = std::clamp(uv.max_y, 0.0f, 1.0f) * command.texture_height;
      if (!(ex > sx && ey > sy)) return false;
      // The frame transform flips document geometry into the host's device
      // space. Counter-flip only the image around its destination center so
      // the bitmap remains readable without moving its bounds.
      canvas_.save();
      if (crisp_sprite)
        canvas_.set_image_smoothing(true, pulp::canvas::Canvas::ImageSmoothingQuality::high);
      if (glyph_tint) {
        canvas_.save_layer(destination.min_x, destination.min_y,
                           destination.max_x - destination.min_x,
                           destination.max_y - destination.min_y, image_opacity);
      } else if (image_opacity < 1.0f) {
        canvas_.set_opacity(image_opacity);
      }
      if (document_y_flip_)
        canvas_.concat_transform(
            1.0f, 0.0f, 0.0f, -1.0f, 0.0f,
            destination.min_y + destination.max_y);
      const auto drawn = raw_rgba
        ? draw_rgba_rect(canvas_, key,
            data, bytes.size(), command.texture_width, command.texture_height,
            sx, sy, ex - sx, ey - sy, destination.min_x, destination.min_y,
            destination.max_x - destination.min_x, destination.max_y - destination.min_y)
        : draw_data_rect(canvas_, key,
            data, bytes.size(), sx, sy, ex - sx, ey - sy, destination.min_x,
            destination.min_y, destination.max_x - destination.min_x,
            destination.max_y - destination.min_y);
      if (glyph_tint && drawn) {
        canvas_.set_blend_mode(pulp::canvas::Canvas::BlendMode::source_in);
        canvas_.set_fill_color(*glyph_tint);
        canvas_.fill_rect(destination.min_x, destination.min_y,
                          destination.max_x - destination.min_x,
                          destination.max_y - destination.min_y);
        canvas_.set_blend_mode(pulp::canvas::Canvas::BlendMode::normal);
      }
      // The layer is composited by its own restore, which is one more than the
      // draw's own save.
      if (glyph_tint) canvas_.restore();
      canvas_.restore();
      if (crisp_sprite)
        canvas_.set_image_smoothing(true, pulp::canvas::Canvas::ImageSmoothingQuality::low);
      return drawn;
    };

    // RmlUi emits textured quads as two triangles. Pair those triangles so a
    // glyph is drawn once (avoiding alpha accumulation), while preserving its
    // atlas UV rectangle. A non-quad mesh falls back to one source/destination
    // region per triangle; this remains bounded and fails closed if the Canvas
    // backend cannot consume the source format.
    if (vertices && indices && indices->size() >= 3 && has_dimensions) {
      const auto& v = *vertices;
      const auto& idx = *indices;
      bool drew = false;
      for (std::size_t i = 0; i + 2 < idx.size();) {
        const auto first = bounds_for_triangle(v, idx, i, offset_x, offset_y, false);
        const auto first_uv = bounds_for_triangle(v, idx, i, 0.0f, 0.0f, true);
        std::size_t consumed = 3;
        Bounds destination = first;
        Bounds uv = first_uv;
        if (i + 5 < idx.size()) {
          const auto second = bounds_for_triangle(v, idx, i + 3, offset_x, offset_y, false);
          const auto second_uv = bounds_for_triangle(v, idx, i + 3, 0.0f, 0.0f, true);
          std::size_t unique = 0;
          const std::uint32_t candidate[] = {idx[i], idx[i + 1], idx[i + 2],
                                              idx[i + 3], idx[i + 4], idx[i + 5]};
          for (std::size_t n = 0; n != 6; ++n) {
            bool seen = false;
            for (std::size_t p = 0; p != n; ++p) seen |= candidate[p] == candidate[n];
            if (!seen) ++unique;
          }
          if (unique == 4) {
            destination.include(second.min_x, second.min_y);
            destination.include(second.max_x, second.max_y);
            uv.include(second_uv.min_x, second_uv.min_y);
            uv.include(second_uv.max_x, second_uv.max_y);
            consumed = 6;
          }
        }
        drew = draw_region(destination, uv) || drew;
        i += consumed;
      }
      if (drew) return true;
    }

    if (raw_rgba && has_dimensions)
      return draw_rgba(canvas_, key, data, bytes.size(), command.texture_width,
                       command.texture_height, command.x, command.y, command.width,
                       command.height);
    return draw_data(canvas_, key, data, bytes.size(), command.x, command.y,
                     command.width, command.height);
  }

  // Keyed draws when the canvas offers them (Pulp SDKs with the keyed RGBA
  // verb) and a key is known; the unkeyed verbs otherwise. The fallback keeps
  // this source building against SDKs without the keyed RGBA verb.
  template <class C>
  static bool draw_rgba_rect(C& canvas, const std::string& key, const std::uint8_t* data,
                             std::size_t size, std::uint32_t w, std::uint32_t h, float sx,
                             float sy, float sw, float sh, float dx, float dy, float dw,
                             float dh) {
    if constexpr (requires {
                    canvas.draw_image_from_keyed_rgba_rect(key, data, size, w, h, sx, sy, sw,
                                                           sh, dx, dy, dw, dh);
                  }) {
      if (!key.empty())
        return canvas.draw_image_from_keyed_rgba_rect(key, data, size, w, h, sx, sy, sw, sh,
                                                      dx, dy, dw, dh);
    }
    return canvas.draw_image_from_rgba_rect(data, size, w, h, sx, sy, sw, sh, dx, dy, dw, dh);
  }
  template <class C>
  static bool draw_rgba(C& canvas, const std::string& key, const std::uint8_t* data,
                        std::size_t size, std::uint32_t w, std::uint32_t h, float x, float y,
                        float dw, float dh) {
    if constexpr (requires {
                    canvas.draw_image_from_keyed_rgba(key, data, size, w, h, x, y, dw, dh);
                  }) {
      if (!key.empty())
        return canvas.draw_image_from_keyed_rgba(key, data, size, w, h, x, y, dw, dh);
    }
    return canvas.draw_image_from_rgba(data, size, w, h, x, y, dw, dh);
  }
  template <class C>
  static bool draw_data_rect(C& canvas, const std::string& key, const std::uint8_t* data,
                             std::size_t size, float sx, float sy, float sw, float sh,
                             float dx, float dy, float dw, float dh) {
    if (!key.empty())
      return canvas.draw_image_from_keyed_data_rect(key, data, size, sx, sy, sw, sh, dx, dy,
                                                    dw, dh);
    return canvas.draw_image_from_data_rect(data, size, sx, sy, sw, sh, dx, dy, dw, dh);
  }
  template <class C>
  static bool draw_data(C& canvas, const std::string& key, const std::uint8_t* data,
                        std::size_t size, float x, float y, float w, float h) {
    if (!key.empty()) return canvas.draw_image_from_keyed_data(key, data, size, x, y, w, h);
    return canvas.draw_image_from_data(data, size, x, y, w, h);
  }

  // Corner indices, in polygon order, when triangles i and i+1 are the two
  // halves of one quad: they share exactly one edge (matched by position, so
  // either index winding or duplicated vertices work), the fourth corners
  // differ, and all vertices carry one colour.
  // The original's RmlUi renderer rasterises without anti-aliasing, so a
  // solid rectangle covers whole device pixels: those whose centres it
  // contains. The fitted document scale (for example 1137/2275) leaves box
  // edges between pixels, and an anti-aliased fill then smears each edge over
  // two partial pixels; the browser's splitter read as a thicker dark border
  // (one extra partial pixel on each side). For an axis-aligned rectangle under
  // an axis-aligned transform, move each edge to the device pixel boundary
  // that pixel-centre coverage gives, keeping at least one device pixel so a
  // thin rule never disappears. Other geometry keeps its exact coordinates.
  void snap_to_device_pixels(pulp::canvas::Point2D (&polygon)[4]) const {
    const auto t = canvas_.current_transform();
    constexpr float kTolerance = 1.0e-5f;
    if (std::abs(t.b) > kTolerance || std::abs(t.c) > kTolerance ||
        std::abs(t.a) < kTolerance || std::abs(t.d) < kTolerance)
      return;
    float min_x = polygon[0].x, max_x = polygon[0].x;
    float min_y = polygon[0].y, max_y = polygon[0].y;
    for (const auto& point : polygon) {
      min_x = std::min(min_x, point.x); max_x = std::max(max_x, point.x);
      min_y = std::min(min_y, point.y); max_y = std::max(max_y, point.y);
    }
    for (const auto& point : polygon)
      if ((point.x != min_x && point.x != max_x) || (point.y != min_y && point.y != max_y))
        return;  // not an axis-aligned rectangle
    const auto snap = [](float scale, float offset, float lo, float hi, float& out_lo,
                         float& out_hi) {
      auto a = scale * lo + offset, b = scale * hi + offset;
      if (a > b) std::swap(a, b);  // a flipped device axis
      auto snapped_a = std::floor(a + 0.5f), snapped_b = std::floor(b + 0.5f);
      if (snapped_b - snapped_a < 1.0f) snapped_b = snapped_a + 1.0f;
      out_lo = (snapped_a - offset) / scale;
      out_hi = (snapped_b - offset) / scale;
      if (out_lo > out_hi) std::swap(out_lo, out_hi);
    };
    float x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    snap(t.a, t.e, min_x, max_x, x0, x1);
    snap(t.d, t.f, min_y, max_y, y0, y1);
    for (auto& point : polygon) {
      point.x = point.x == min_x ? x0 : x1;
      point.y = point.y == min_y ? y0 : y1;
    }
  }

  static std::optional<std::array<std::uint32_t, 4>> solid_quad(
      const std::vector<pulp::view::rmlui::DrawVertex>& vertices,
      const std::vector<std::uint32_t>& indices, std::size_t i) {
    if (i + 5 >= indices.size()) return std::nullopt;
    std::array<std::uint32_t, 6> v{};
    for (std::size_t n = 0; n != 6; ++n) {
      v[n] = indices[i + n];
      if (v[n] >= vertices.size()) return std::nullopt;
    }
    const auto colour = vertices[v[0]].colour;
    for (const auto index : v)
      if (vertices[index].colour != colour) return std::nullopt;
    const auto same = [&](std::uint32_t p, std::uint32_t q) {
      return vertices[p].x == vertices[q].x && vertices[p].y == vertices[q].y;
    };
    // Triangle one's corners that also appear in triangle two.
    std::array<bool, 3> shared{};
    std::array<int, 3> partner{-1, -1, -1};
    int shared_count = 0;
    for (std::size_t a = 0; a != 3; ++a)
      for (std::size_t b = 3; b != 6; ++b)
        if (same(v[a], v[b])) {
          shared[a] = true;
          partner[a] = static_cast<int>(b);
          ++shared_count;
          break;
        }
    if (shared_count != 2) return std::nullopt;
    std::size_t u1 = 0;
    while (shared[u1]) ++u1;
    std::size_t u2 = 3;
    for (std::size_t b = 3; b != 6; ++b)
      if (static_cast<int>(b) != partner[0] && static_cast<int>(b) != partner[1] &&
          static_cast<int>(b) != partner[2]) u2 = b;
    if (u2 == 3 && (partner[0] == 3 || partner[1] == 3 || partner[2] == 3)) return std::nullopt;
    if (same(v[u1], v[u2])) return std::nullopt;
    std::array<std::uint32_t, 2> edge{};
    std::size_t k = 0;
    for (std::size_t a = 0; a != 3; ++a)
      if (shared[a]) edge[k++] = v[a];
    return std::array<std::uint32_t, 4>{v[u1], edge[0], v[u2], edge[1]};
  }

  // RmlUi's vertex colours are premultiplied by their alpha; a canvas fill
  // colour is not. Filling with the premultiplied value draws a translucent
  // light colour darker than authored (`#fff3` came out as `#3333` at 20 %).
  static pulp::canvas::Color fill_colour(std::uint32_t premultiplied) {
    const auto c = unpack(premultiplied);
    if (c.a <= 0.0f || c.a >= 1.0f) return c;
    return pulp::canvas::Color::rgba(std::min(c.r / c.a, 1.0f), std::min(c.g / c.a, 1.0f),
                                     std::min(c.b / c.a, 1.0f), c.a);
  }

  static pulp::canvas::Color unpack(std::uint32_t rgba) {
    return pulp::canvas::Color::rgba8(static_cast<std::uint8_t>(rgba >> 24),
                                      static_cast<std::uint8_t>(rgba >> 16),
                                      static_cast<std::uint8_t>(rgba >> 8),
                                      static_cast<std::uint8_t>(rgba));
  }

  pulp::canvas::Canvas& canvas_;
  NodalRmlTextureCache* textures_ = nullptr;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t commands_ = 0;
  bool unsupported_ = false;
  bool document_y_flip_ = true;
};

}  // namespace pulp_importer_native_nodal
