// Renders the production Nodal editor's main, browser and performance pages
// to PNG through CoreGraphicsCanvas (the Canvas the AU editor's CPU host
// paints with) without opening a window, so two builds can be compared pixel for pixel.
//
//   native_nodal_rml_page_capture <bundle Resources/rml> <out dir> [scale]
//
// Writes main.png, browser.png and performance.png at 840x442 points times
// the backing scale (default 1).

#include "nodal_rml_production.hpp"

#include <pulp/canvas/cg_canvas.hpp>

#import <AppKit/AppKit.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pulp_importer_native_nodal;

namespace {

class Access final : public NodalRmlHostAccess {
 public:
  NodalProductModelSnapshot snapshot{};
  uint8_t page = 0;
  std::optional<NodalProductModelSnapshot> rml_snapshot() const override { return snapshot; }
  NodalStoreSelectionState::Snapshot rml_selection() const override { return {}; }
  bool rml_write_lfo2_dest(int) override { return true; }
  std::optional<int> rml_read_parameter(std::string_view) const override { return 0; }
  bool rml_write_parameter(std::string_view, int) override { return true; }
  bool rml_select_row(uint32_t, bool) override { return true; }
  bool rml_step_preset(bool) override { return true; }
  std::optional<NodalRmlMidiNote> rml_poll_midi_note() override { return {}; }
  void rml_deselect() override {}
  uint8_t rml_page() const override { return page; }
  bool rml_select_page(uint8_t value) override {
    page = value;
    return value < 3;
  }
};

// Paints through CoreGraphicsCanvas into a bitmap context, the same Canvas
// the CPU plug-in host's -drawRect: uses (with its default top-down flip).
bool capture(pulp::view::View& view, double scale, const std::string& path) {
  const auto width = static_cast<size_t>(840 * scale), height = static_cast<size_t>(442 * scale);
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef context = CGBitmapContextCreate(nullptr, width, height, 8, 0, space,
                                               kCGImageAlphaPremultipliedLast);
  CGColorSpaceRelease(space);
  if (!context) return false;
  CGContextScaleCTM(context, scale, scale);
  {
    pulp::canvas::CoreGraphicsCanvas canvas(context, 840.0f, 442.0f);
    canvas.set_fill_color(pulp::canvas::Color::hex(0x000000));
    canvas.fill_rect(0, 0, 840, 442);
    view.layout_children_if_needed();
    view.paint_all(canvas);
  }
  CGImageRef image = CGBitmapContextCreateImage(context);
  CGContextRelease(context);
  if (!image) return false;
  NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:image];
  CGImageRelease(image);
  NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
  return [png writeToFile:@(path.c_str()) atomically:YES];
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <bundle Resources/rml> <out dir> [scale]\n", argv[0]);
    return 2;
  }
  setenv("PULP_NODAL_RML_ROOT", argv[1], 1);
  const std::string out = argv[2];
  const double scale = argc > 3 ? std::atof(argv[3]) : 1.0;
  @autoreleasepool {
    [NSApplication sharedApplication];
    Access access;
    auto view = make_nodal_rml_view(access, 840, 442);
    if (!view) return 1;
    const char* names[] = {"main", "browser", "performance"};
    for (uint8_t page = 0; page != 3; ++page) {
      access.page = page;
      // The first paint reopens the document for the page; the second
      // renders the settled layout.
      for (int pass = 0; pass != 3; ++pass)
        if (!capture(*view, scale, out + "/" + names[page] + ".png")) return 1;
      std::printf("NODAL_PAGE_CAPTURE %s %s/%s.png\n", names[page], out.c_str(), names[page]);
    }
  }
  return 0;
}
