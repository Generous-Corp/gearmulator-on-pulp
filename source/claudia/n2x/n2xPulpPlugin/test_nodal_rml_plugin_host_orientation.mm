// Pixel-level orientation receipt for the CPU (CoreGraphics) plug-in editor
// path at backing scales 1 and 2.
//
// The AU editor runs with use_gpu=false, so the SDK's AppKit plug-in view
// paints through -drawRect: with a CoreGraphicsCanvas. That view is not
// flipped, so the Canvas must apply the top-down conversion exactly once. An
// SDK that skips it renders the RmlUi document mirrored: footer controls and
// footer text appear upside-down along the top edge while sprite artwork,
// which CoreGraphics counter-flips per image, stays upright but displaced.
// A RecordingCanvas cannot observe that, because the defect is in how the
// host constructs the Canvas, so this test reads real pixels from the SDK's
// own plug-in view host.
//
// The frame mirrors the production lowering: every command carries the
// document's root scale transform, the footer is a solid band at the bottom,
// and a raw RGBA glyph atlas (GenerateTexture contract, tinted by vertex
// colour) has opaque texels only in its upper half.

#include "nodal_rml_canvas_renderer.hpp"

#include <pulp/view/plugin_view_host.hpp>
#include <pulp/view/view.hpp>

#import <AppKit/AppKit.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace {

using pulp::view::rmlui::DrawCommand;
using pulp::view::rmlui::DrawVertex;
using pulp_importer_native_nodal::NodalRmlCanvasRenderer;

constexpr std::uint32_t kWidth = 200;
constexpr std::uint32_t kHeight = 100;
// Production fits a 2275-wide authored document into the editor with a root
// scale transform; geometry below is authored at 2x and scaled by 0.5.
constexpr float kRootScale = 0.5f;

constexpr std::uint32_t kRed = 0xff0000ff;
constexpr std::uint32_t kBlue = 0x0000ffff;
constexpr std::uint32_t kGreen = 0x00ff00ff;

int failures = 0;

void check(bool ok, const char* what, double scale) {
  if (!ok) {
    std::fprintf(stderr, "NODAL_PLUGIN_HOST_ORIENTATION_FAIL scale=%.0f %s\n", scale, what);
    ++failures;
  }
}

DrawCommand quad(float x0, float y0, float x1, float y1, std::uint32_t colour,
                 float u0 = 0.0f, float v0 = 0.0f, float u1 = 1.0f, float v1 = 1.0f) {
  DrawCommand command;
  command.vertices = std::make_shared<std::vector<DrawVertex>>(std::vector<DrawVertex>{
      {x0, y0, u0, v0, colour},
      {x1, y0, u1, v0, colour},
      {x1, y1, u1, v1, colour},
      {x0, y1, u0, v1, colour}});
  command.indices = std::make_shared<std::vector<std::uint32_t>>(
      std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3});
  // Backend bounds include the mesh minimum (translation is zero here).
  command.x = x0;
  command.y = y0;
  command.width = x1 - x0;
  command.height = y1 - y0;
  command.transform_enabled = true;
  command.transform.fill(0.0f);
  command.transform[0] = kRootScale;
  command.transform[5] = kRootScale;
  command.transform[10] = 1.0f;
  command.transform[15] = 1.0f;
  return command;
}

class FrameView final : public pulp::view::View {
 public:
  void paint(pulp::canvas::Canvas& canvas) override {
    device_scale = canvas.backing_scale();
    NodalRmlCanvasRenderer renderer(canvas);
    renderer.begin_frame(kWidth, kHeight);
    // Header band: top 20 px of the editor.
    renderer.submit(quad(0.0f, 0.0f, 400.0f, 40.0f, kRed));
    // Footer band: bottom 20 px of the editor, left half.
    renderer.submit(quad(0.0f, 160.0f, 200.0f, 200.0f, kBlue));
    // Footer text: a 4x4 glyph atlas whose upper two rows are opaque and
    // lower two rows transparent, drawn into editor rect x[120,160) y[80,96).
    auto atlas = std::make_shared<std::string>(4 * 4 * 4, '\0');
    for (int row = 0; row < 2; ++row)
      for (int col = 0; col < 4; ++col)
        for (int channel = 0; channel < 4; ++channel)
          (*atlas)[static_cast<std::size_t>((row * 4 + col) * 4 + channel)] = '\xff';
    auto glyph = quad(240.0f, 160.0f, 320.0f, 192.0f, kGreen);
    glyph.kind = DrawCommand::Kind::texture;
    glyph.texture_bytes = atlas;
    glyph.texture_width = 4;
    glyph.texture_height = 4;
    renderer.submit(glyph);
    renderer.end_frame();
    commands = renderer.command_count();
    unsupported = renderer.had_unsupported_features();
  }
  std::uint32_t commands = 0;
  bool unsupported = false;
  float device_scale = 0.0f;
};

struct Rgb {
  int r = 0, g = 0, b = 0;
};

Rgb sample(NSBitmapImageRep* rep, double scale, double x, double y) {
  // (x, y) are editor points measured from the top-left corner.
  NSColor* colour = [[rep colorAtX:static_cast<NSInteger>(x * scale)
                                 y:static_cast<NSInteger>(y * scale)]
      colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
  if (!colour) return {};
  return {static_cast<int>(colour.redComponent * 255.0 + 0.5),
          static_cast<int>(colour.greenComponent * 255.0 + 0.5),
          static_cast<int>(colour.blueComponent * 255.0 + 0.5)};
}

bool is_red(Rgb c) { return c.r > 200 && c.g < 60 && c.b < 60; }
bool is_blue(Rgb c) { return c.b > 200 && c.r < 60 && c.g < 60; }
bool is_green(Rgb c) { return c.g > 200 && c.r < 60 && c.b < 60; }

void run(double scale) {
  FrameView root;
  pulp::view::PluginViewHost::Options options;
  options.size = {kWidth, kHeight};
  options.use_gpu = false;
  options.background_rgb = 0x000000;
  auto host = pulp::view::PluginViewHost::create(root, options);
  check(host != nullptr, "PluginViewHost::create returned null", scale);
  if (!host) return;
  check(!host->is_gpu_backed(), "host is GPU backed; the AU editor path is CPU", scale);
  NSView* view = (__bridge NSView*)host->native_handle();
  check(view != nil, "native_handle is nil", scale);
  if (!view) return;
  [view setFrame:NSMakeRect(0, 0, kWidth, kHeight)];

  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
      initWithBitmapDataPlanes:nullptr
                    pixelsWide:static_cast<NSInteger>(kWidth * scale)
                    pixelsHigh:static_cast<NSInteger>(kHeight * scale)
                 bitsPerSample:8
               samplesPerPixel:4
                      hasAlpha:YES
                      isPlanar:NO
                colorSpaceName:NSCalibratedRGBColorSpace
                   bytesPerRow:0
                  bitsPerPixel:0];
  // The point size makes AppKit hand -drawRect: a context whose CTM carries
  // the backing scale, exactly as a 1x or 2x display does.
  rep.size = NSMakeSize(kWidth, kHeight);
  [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];

  check(root.commands == 3 && !root.unsupported,
        "renderer did not consume the synthetic frame", scale);
  // Control: the paint really ran at the requested device scale, so the 2x
  // pass is not a second 1x pass.
  check(std::abs(root.device_scale - static_cast<float>(scale)) < 0.01f,
        "paint did not run at the requested backing scale", scale);
  const auto header = sample(rep, scale, 100.0, 5.0);
  const auto footer = sample(rep, scale, 50.0, 95.0);
  const auto top_left = sample(rep, scale, 50.0, 5.0);
  const auto glyph_top = sample(rep, scale, 140.0, 82.0);
  const auto glyph_bottom = sample(rep, scale, 140.0, 94.0);
  std::printf("NODAL_PLUGIN_HOST_ORIENTATION scale=%.0f device_scale=%.2f header=(%d,%d,%d) footer=(%d,%d,%d) "
              "glyph_top=(%d,%d,%d) glyph_bottom=(%d,%d,%d)\n",
              scale, root.device_scale, header.r, header.g, header.b, footer.r, footer.g, footer.b,
              glyph_top.r, glyph_top.g, glyph_top.b, glyph_bottom.r, glyph_bottom.g,
              glyph_bottom.b);
  check(is_red(header) && is_red(top_left), "header band is not at the top edge", scale);
  check(is_blue(footer), "footer band is not in the bottom band", scale);
  check(is_green(glyph_top), "glyph atlas upper rows are not at the glyph top (text inverted)",
        scale);
  check(!is_green(glyph_bottom), "glyph atlas transparent rows painted (text inverted)", scale);
}

}  // namespace

int main() {
  @autoreleasepool {
    [NSApplication sharedApplication];
    run(1.0);
    run(2.0);
  }
  if (failures != 0) return 1;
  std::printf("NODAL_PLUGIN_HOST_ORIENTATION_PASS scales=1,2\n");
  return 0;
}
