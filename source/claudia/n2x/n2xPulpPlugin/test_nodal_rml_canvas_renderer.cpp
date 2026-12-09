#include "nodal_rml_canvas_renderer.hpp"

#include <pulp/canvas/recording_canvas.hpp>

#include <pulp/runtime/crypto.hpp>

#include "nodal_test_require.hpp"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using namespace pulp_importer_native_nodal;

namespace {
class CanvasProbe final : public pulp::canvas::RecordingCanvas {
 public:
  struct Region {
    AffineTransform2x3 transform;
    float x, y, width, height;
    bool raw = false;
    Point2D top_left() const { return map(x, y); }
    Point2D bottom_right() const { return map(x + width, y + height); }
    Point2D map(float px, float py) const {
      return {transform.a * px + transform.c * py + transform.e,
              transform.b * px + transform.d * py + transform.f};
    }
  };
  void fill_rect(float x, float y, float width, float height) override {
    rectangles.push_back({current_transform(), x, y, width, height});
    RecordingCanvas::fill_rect(x, y, width, height);
  }
  void clip_rect(float x, float y, float width, float height) override {
    clips.push_back({current_transform(), x, y, width, height});
    RecordingCanvas::clip_rect(x, y, width, height);
  }
  bool draw_image_from_data_rect(const uint8_t* data, size_t size,
                                 float sx, float sy, float sw, float sh,
                                 float dx, float dy, float dw, float dh) override {
    images.push_back({current_transform(), dx, dy, dw, dh, false});
    return RecordingCanvas::draw_image_from_data_rect(
        data, size, sx, sy, sw, sh, dx, dy, dw, dh);
  }
  bool draw_image_from_rgba_rect(const uint8_t* data, size_t size,
                                 uint32_t width, uint32_t height,
                                 float sx, float sy, float sw, float sh,
                                 float dx, float dy, float dw, float dh) override {
    NODAL_REQUIRE(size == width * height * 4u);
    images.push_back({current_transform(), dx, dy, dw, dh, true});
    return RecordingCanvas::draw_image_from_data_rect(
        data, size, sx, sy, sw, sh, dx, dy, dw, dh);
  }
  void set_opacity(float alpha) override { opacities.push_back(alpha); }
  std::vector<float> opacities;
  std::vector<Region> images, rectangles, clips;
};
#if NODAL_CANVAS_HAS_KEYED_RGBA
// Records which image verb each draw used and the key it carried, so a test
// can prove a texture is hashed once and every draw is keyed.
class KeyProbe final : public pulp::canvas::RecordingCanvas {
 public:
  struct Draw {
    std::string key;
    std::string bytes;
    bool rgba = false;
  };
  bool draw_image_from_rgba_rect(const uint8_t*, size_t, uint32_t, uint32_t, float, float,
                                 float, float, float, float, float, float) override {
    ++unkeyed;
    return true;
  }
  bool draw_image_from_data_rect(const uint8_t*, size_t, float, float, float, float, float,
                                 float, float, float) override {
    ++unkeyed;
    return true;
  }
  bool draw_image_from_keyed_rgba_rect(const std::string& key, const uint8_t* data,
                                       size_t size, uint32_t, uint32_t, float, float, float,
                                       float, float, float, float, float) override {
    draws.push_back({key, std::string(reinterpret_cast<const char*>(data), size), true});
    return true;
  }
  bool draw_image_from_keyed_data_rect(const std::string& key, const uint8_t* data, size_t size,
                                       float, float, float, float, float, float, float,
                                       float) override {
    draws.push_back({key, std::string(reinterpret_cast<const char*>(data), size), false});
    return true;
  }
  std::vector<Draw> draws;
  int unkeyed = 0;
};

void check(bool condition, const char* message) {
  if (!condition) {
    std::fprintf(stderr, "NODAL_RML_CANVAS_RENDERER_FAIL: %s\n", message);
    std::abort();
  }
}

// Draw one quad from `bytes` through a fresh renderer, as each host paint
// builds a new renderer over the session's texture cache.
void draw_quad(KeyProbe& canvas, NodalRmlTextureCache* cache,
               const std::shared_ptr<const std::string>& bytes, std::uint32_t colour,
               const std::string& path = {}) {
  auto vertices = std::make_shared<std::vector<pulp::view::rmlui::DrawVertex>>(
      std::initializer_list<pulp::view::rmlui::DrawVertex>{
          {0.0f, 0.0f, 0.0f, 0.0f, colour}, {8.0f, 0.0f, 1.0f, 0.0f, colour},
          {8.0f, 8.0f, 1.0f, 1.0f, colour}, {0.0f, 8.0f, 0.0f, 1.0f, colour}});
  auto indices = std::make_shared<std::vector<std::uint32_t>>(
      std::initializer_list<std::uint32_t>{0, 1, 2, 0, 2, 3});
  pulp::view::rmlui::DrawCommand command;
  command.kind = pulp::view::rmlui::DrawCommand::Kind::texture;
  command.width = command.height = 8.0f;
  command.texture_bytes = bytes;
  command.texture_path = path;
  command.texture_width = command.texture_height = 2;
  command.vertices = vertices;
  command.indices = indices;
  NodalRmlCanvasRenderer renderer(canvas, cache);
  renderer.begin_frame(8, 8);
  renderer.submit(command);
  renderer.end_frame();
}

void texture_keys() {
  KeyProbe canvas;
  NodalRmlTextureCache cache;
  auto atlas = std::make_shared<const std::string>(16, '\xff');
  for (int frame = 0; frame != 3; ++frame) draw_quad(canvas, &cache, atlas, 0xff0000ff);
  check(canvas.unkeyed == 0 && canvas.draws.size() == 3, "every atlas draw is keyed");
  check(cache.hashes() == 1, "an atlas is tinted and hashed once across frames");
  const auto& first = canvas.draws.front();
  check(first.rgba && first.key == pulp::runtime::sha256_hex(
                                       reinterpret_cast<const uint8_t*>(first.bytes.data()),
                                       first.bytes.size()),
        "the key is the SHA-256 of exactly the bytes drawn");
  check(static_cast<unsigned char>(first.bytes[0]) == 0xff &&
            static_cast<unsigned char>(first.bytes[1]) == 0x00,
        "the drawn bytes carry the glyph tint");
  check(canvas.draws[1].key == first.key && canvas.draws[2].key == first.key,
        "later frames reuse the key");

  draw_quad(canvas, &cache, atlas, 0x00ff00ff);
  check(cache.hashes() == 2 && canvas.draws.back().key != first.key,
        "another tint is another image");

  // A replaced atlas never inherits the old entry, even with equal bytes.
  const auto old_key = first.key;
  atlas = std::make_shared<const std::string>(16, '\xff');
  draw_quad(canvas, &cache, atlas, 0xff0000ff);
  check(cache.hashes() == 3, "a new texture object is hashed again");
  check(canvas.draws.back().key == old_key, "equal bytes still produce an equal key");

  // Encoded assets are keyed by the SHA-256 of their own bytes.
  auto png = std::make_shared<const std::string>(16, '\x42');
  draw_quad(canvas, &cache, png, 0xffffffff, "assets/knob.png");
  check(!canvas.draws.back().rgba &&
            canvas.draws.back().key ==
                pulp::runtime::sha256_hex(reinterpret_cast<const uint8_t*>(png->data()),
                                          png->size()),
        "encoded textures are keyed by their bytes");

  // Without a cache (tests, other hosts) draws stay unkeyed.
  KeyProbe plain;
  draw_quad(plain, nullptr, atlas, 0xff0000ff);
  check(plain.unkeyed == 1 && plain.draws.empty(), "no cache, no key");
}

#endif  // NODAL_CANVAS_HAS_KEYED_RGBA

void assert_point(pulp::canvas::Point2D point, float x, float y) {
  NODAL_REQUIRE(point.x == x && point.y == y);
}
} // namespace

int main() {
  CanvasProbe canvas;
  NodalRmlCanvasRenderer renderer(canvas);
  // The AU host already provides a top-left CTM. Preserve its DPI scale
  // and offset; reflecting the document here would invert it a second time.
  canvas.set_transform(2.0f, 0.0f, 0.0f, 2.0f, 11.0f, 13.0f);
  const auto host_transform_commands = canvas.count(pulp::canvas::DrawCommand::Type::set_transform);
  renderer.begin_frame(320, 200);
  const CanvasProbe::Region document{canvas.current_transform(), 0, 0, 320, 200};
  assert_point(document.top_left(), 11, 13);
  assert_point(document.bottom_right(), 651, 413);
  NODAL_REQUIRE(canvas.count(pulp::canvas::DrawCommand::Type::set_transform) == host_transform_commands);

  auto vertices = std::make_shared<std::vector<pulp::view::rmlui::DrawVertex>>(
      std::initializer_list<pulp::view::rmlui::DrawVertex>{
          {0.0f, 0.0f, 0.0f, 0.0f, 0xff0000ff},
          {20.0f, 0.0f, 1.0f, 0.0f, 0xff0000ff},
          {0.0f, 20.0f, 0.0f, 1.0f, 0xff0000ff}});
  auto indices = std::make_shared<std::vector<std::uint32_t>>(
      std::initializer_list<std::uint32_t>{0, 1, 2});
  pulp::view::rmlui::DrawCommand mesh;
  mesh.vertices = vertices;
  mesh.indices = indices;
  renderer.submit(mesh);

  // Generated RmlUi textures are tightly packed premultiplied RGBA8, not
  // encoded PNG bytes. Verify the adapter consumes the atlas UV rectangle
  // instead of asking Canvas to decode the raw payload or drawing the whole
  // atlas (both paths produce inverted/misplaced glyphs on the live renderer).
  auto texture_vertices = std::make_shared<std::vector<pulp::view::rmlui::DrawVertex>>(
      std::initializer_list<pulp::view::rmlui::DrawVertex>{
          {10.0f, 10.0f, 0.25f, 0.125f, 0xffffffff},
          {30.0f, 10.0f, 0.75f, 0.125f, 0xffffffff},
          {30.0f, 20.0f, 0.75f, 0.625f, 0xffffffff},
          {10.0f, 20.0f, 0.25f, 0.625f, 0xffffffff}});
  auto texture_indices = std::make_shared<std::vector<std::uint32_t>>(
      std::initializer_list<std::uint32_t>{0, 1, 2, 0, 2, 3});
  auto rgba = std::make_shared<std::string>(64, '\x7f');
  pulp::view::rmlui::DrawCommand texture;
  // Backend bounds = mesh minimum(10,10) + translation(7,13).
  texture.x = 17.0f;
  texture.y = 23.0f;
  texture.width = 20.0f;
  texture.height = 10.0f;
  texture.kind = pulp::view::rmlui::DrawCommand::Kind::texture;
  texture.texture_bytes = rgba;
  texture.texture_width = 4;
  texture.texture_height = 4;
  texture.vertices = texture_vertices;
  texture.indices = texture_indices;
  renderer.submit(texture);
  texture.texture_path = "assets/text.png";
  renderer.submit(texture);

  pulp::view::rmlui::DrawCommand rect;
  rect.x = 30.0f;
  rect.y = 40.0f;
  rect.width = 12.0f;
  rect.height = 8.0f;
  renderer.submit(rect);

  pulp::view::rmlui::DrawCommand transformed;
  transformed.transform_enabled = true;
  transformed.scissor_enabled = true;
  transformed.transform[0] = 1.0f;
  transformed.transform[5] = 1.0f;
  transformed.transform[12] = 4.0f;
  transformed.transform[13] = 6.0f;
  transformed.scissor = {0, 0, 100, 80};
  transformed.width = 10.0f;
  transformed.height = 10.0f;
  renderer.submit(transformed);
  renderer.end_frame();
  NODAL_REQUIRE(renderer.command_count() == 5);

  NODAL_REQUIRE(canvas.images.size() == 2);
  NODAL_REQUIRE(canvas.images[0].raw && !canvas.images[1].raw);
  for (const auto& image : canvas.images) {
    // Top-left atlas texels map to the top-left destination, for both raw
    // glyph atlases and encoded sprites. No texture-only reflection is valid.
    assert_point(image.top_left(), 45, 59);
    assert_point(image.bottom_right(), 85, 79);
  }
  assert_point(canvas.rectangles.back().top_left(), 19, 25);
  assert_point(canvas.rectangles.back().bottom_right(), 39, 45);
  assert_point(canvas.clips.back().top_left(), 11, 13);
  assert_point(canvas.clips.back().bottom_right(), 211, 173);

  // Each paint can arrive with a new host transform. Re-capture it without
  // retaining the previous frame's scale, offset, or element translation.
  canvas.set_transform(1.5f, 0.0f, 0.0f, 1.5f, 7.0f, 9.0f);
  renderer.begin_frame(320, 200);
  renderer.submit(transformed);
  renderer.end_frame();

  NODAL_REQUIRE(renderer.width() == 320 && renderer.height() == 200);
  NODAL_REQUIRE(renderer.command_count() == 1);
  NODAL_REQUIRE(!renderer.had_unsupported_features());
  NODAL_REQUIRE(canvas.baseline_capture_count() == 2);
  assert_point(canvas.rectangles.back().top_left(), 13, 18);
  assert_point(canvas.rectangles.back().bottom_right(), 28, 33);
  assert_point(canvas.clips.back().top_left(), 7, 9);
  assert_point(canvas.clips.back().bottom_right(), 157, 129);
  NODAL_REQUIRE(canvas.count(pulp::canvas::DrawCommand::Type::clip_rect) == 2);
  NODAL_REQUIRE(canvas.count(pulp::canvas::DrawCommand::Type::draw_image) == 2);
  for (std::size_t i = 0; i < canvas.commands().size(); ++i) {
    if (canvas.commands()[i].type != pulp::canvas::DrawCommand::Type::clip_rect) continue;
    // Applying the geometry transform first would move the window scissor
    // along with the element and clip the wrong portion of a scaled list.
    NODAL_REQUIRE(i > 0 && i + 1 < canvas.commands().size());
    NODAL_REQUIRE(canvas.commands()[i - 1].type == pulp::canvas::DrawCommand::Type::save);
    NODAL_REQUIRE(canvas.commands()[i + 1].type == pulp::canvas::DrawCommand::Type::concat_transform);
  }
  std::size_t image_count = 0;
  for (const auto& command : canvas.commands()) {
    if (command.type != pulp::canvas::DrawCommand::Type::draw_image) continue;
    NODAL_REQUIRE(command.f[0] == 17.0f && command.f[1] == 23.0f);
    NODAL_REQUIRE(command.f[2] == 20.0f && command.f[3] == 10.0f);
    NODAL_REQUIRE(command.floats.size() == 4);
    NODAL_REQUIRE(command.floats[0] == 1.0f && command.floats[1] == 0.5f);
    NODAL_REQUIRE(command.floats[2] == 2.0f && command.floats[3] == 2.0f);
    ++image_count;
  }
  NODAL_REQUIRE(image_count == 2);
  NODAL_REQUIRE(canvas.save_count() == 0);
  const auto transform = canvas.current_transform();
  NODAL_REQUIRE(transform.a == 1.5f && transform.b == 0.0f && transform.c == 0.0f &&
         transform.d == 1.5f && transform.e == 7.0f && transform.f == 9.0f);
  NODAL_REQUIRE(!canvas.commands().empty());
#if NODAL_CANVAS_HAS_KEYED_RGBA
  texture_keys();
#else
  std::puts("NODAL_RML_CANVAS_RENDERER_NOTE texture keys not checked: SDK lacks keyed RGBA draws");
#endif

  // A single-colour RmlUi quad is two triangles; filling them separately
  // leaves an anti-aliased diagonal seam. It must reach the canvas as ONE
  // polygon, while a gradient quad (differing vertex colours) keeps two.
  {
    CanvasProbe quad_canvas;
    NodalRmlCanvasRenderer quad_renderer(quad_canvas);
    quad_renderer.begin_frame(100, 100);
    auto quad_indices = std::make_shared<std::vector<std::uint32_t>>(
        std::initializer_list<std::uint32_t>{0, 1, 2, 0, 2, 3});
    auto make = [&](std::uint32_t c0, std::uint32_t c2) {
      pulp::view::rmlui::DrawCommand quad;
      quad.vertices = std::make_shared<std::vector<pulp::view::rmlui::DrawVertex>>(
          std::initializer_list<pulp::view::rmlui::DrawVertex>{
              {0.0f, 0.0f, 0.0f, 0.0f, c0}, {40.0f, 0.0f, 0.0f, 0.0f, c0},
              {40.0f, 30.0f, 0.0f, 0.0f, c2}, {0.0f, 30.0f, 0.0f, 0.0f, c0}});
      quad.indices = quad_indices;
      return quad;
    };
    quad_renderer.submit(make(0x202020ff, 0x202020ff));
    NODAL_REQUIRE(quad_canvas.count(pulp::canvas::DrawCommand::Type::fill_current_path) == 1);
    quad_renderer.submit(make(0x202020ff, 0x404040ff));
    NODAL_REQUIRE(quad_canvas.count(pulp::canvas::DrawCommand::Type::fill_current_path) == 3);
    // Other index windings (RmlUi does not promise (0,1,2)(0,2,3)) still join.
    for (auto pattern : {std::initializer_list<std::uint32_t>{0, 3, 1, 1, 3, 2},
                         std::initializer_list<std::uint32_t>{0, 2, 1, 0, 3, 2},
                         std::initializer_list<std::uint32_t>{0, 1, 2, 2, 3, 0}}) {
      quad_indices = std::make_shared<std::vector<std::uint32_t>>(pattern);
      const auto before = quad_canvas.count(pulp::canvas::DrawCommand::Type::fill_current_path);
      quad_renderer.submit(make(0x202020ff, 0x202020ff));
      NODAL_REQUIRE(quad_canvas.count(pulp::canvas::DrawCommand::Type::fill_current_path) == before + 1);
    }
    // Two unrelated triangles in one command are not merged.
    quad_indices = std::make_shared<std::vector<std::uint32_t>>(
        std::initializer_list<std::uint32_t>{0, 1, 2, 0, 1, 2});
    const auto degenerate = quad_canvas.count(pulp::canvas::DrawCommand::Type::fill_current_path);
    quad_renderer.submit(make(0x202020ff, 0x202020ff));
    NODAL_REQUIRE(quad_canvas.count(pulp::canvas::DrawCommand::Type::fill_current_path) == degenerate + 2);
    quad_renderer.end_frame();
    NODAL_REQUIRE(!quad_renderer.had_unsupported_features());
  }
  // An element's opacity reaches us only as the alpha of its image quad's
  // vertex colour (premultiplied). Encoded images must honour it: half alpha
  // draws at 0.5 opacity, full alpha leaves opacity alone, zero draws nothing.
  {
    CanvasProbe opacity_canvas;
    NodalRmlCanvasRenderer opacity_renderer(opacity_canvas);
    opacity_renderer.begin_frame(100, 100);
    auto quad_indices = std::make_shared<std::vector<std::uint32_t>>(
        std::initializer_list<std::uint32_t>{0, 1, 2, 0, 2, 3});
    auto image_bytes = std::make_shared<std::string>(64, '\x7f');
    auto make = [&](std::uint32_t colour) {
      pulp::view::rmlui::DrawCommand image;
      image.vertices = std::make_shared<std::vector<pulp::view::rmlui::DrawVertex>>(
          std::initializer_list<pulp::view::rmlui::DrawVertex>{
              {10.0f, 10.0f, 0.0f, 0.0f, colour}, {30.0f, 10.0f, 1.0f, 0.0f, colour},
              {30.0f, 20.0f, 1.0f, 1.0f, colour}, {10.0f, 20.0f, 0.0f, 1.0f, colour}});
      image.indices = quad_indices;
      image.kind = pulp::view::rmlui::DrawCommand::Kind::texture;
      image.texture_bytes = image_bytes;
      image.texture_width = 4;
      image.texture_height = 4;
      image.texture_path = "assets/lamp.png";
      image.x = 10.0f; image.y = 10.0f; image.width = 20.0f; image.height = 10.0f;
      return image;
    };
    opacity_renderer.submit(make(0xffffffffu));
    NODAL_REQUIRE(opacity_canvas.opacities.empty() && opacity_canvas.images.size() == 1);
    opacity_renderer.submit(make(0x7f7f7f7fu));
    NODAL_REQUIRE(opacity_canvas.opacities.size() == 1);
    NODAL_REQUIRE(opacity_canvas.opacities[0] > 0.49f && opacity_canvas.opacities[0] < 0.51f);
    NODAL_REQUIRE(opacity_canvas.images.size() == 2);
    opacity_renderer.submit(make(0x00000000u));
    NODAL_REQUIRE(opacity_canvas.images.size() == 2);
    opacity_renderer.end_frame();
  }
  // Filter policy: background and part/round button sprites are crisp; page
  // tabs, knob frames and panels keep the default filter.
  NODAL_REQUIRE(nodal_sprite_uses_high_quality_filter("background.png"));
  NODAL_REQUIRE(nodal_sprite_uses_high_quality_filter("button_a_default.png"));
  NODAL_REQUIRE(nodal_sprite_uses_high_quality_filter("button_round.png"));
  NODAL_REQUIRE(!nodal_sprite_uses_high_quality_filter("button_main.png"));
  NODAL_REQUIRE(!nodal_sprite_uses_high_quality_filter("button_browser.png"));
  NODAL_REQUIRE(!nodal_sprite_uses_high_quality_filter("button_perf.png"));
  NODAL_REQUIRE(!nodal_sprite_uses_high_quality_filter("knob_big_010.png"));
  NODAL_REQUIRE(!nodal_sprite_uses_high_quality_filter("panel_1_main.png"));
  std::puts("NODAL_RML_CANVAS_RENDERER_PASS");
}
