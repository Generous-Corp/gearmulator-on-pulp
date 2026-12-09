#include "../../../framework/pulp/pulpUiLib/testWindowOffscreen.h"  // GM_PULP_TEST_WINDOWS_OFFSCREEN=1 places every window beyond the displays
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>

#include <clap/entry.h>
#include <clap/factory/plugin-factory.h>
#include <clap/ext/gui.h>
#include <clap/ext/state.h>
#include <clap/process.h>
#include "probe_window_capture.h"
#include <dlfcn.h>

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <string>
#include <vector>
#include <fstream>
#include <thread>
#include <chrono>

namespace {
void restart(const clap_host_t*) {}
void request_process(const clap_host_t*) {}
void request_callback(const clap_host_t*) {}
void resize_hints_changed(const clap_host_t*) {}
bool request_resize(const clap_host_t*, uint32_t, uint32_t) { return true; }
bool request_show(const clap_host_t*) { return true; }
bool request_hide(const clap_host_t*) { return true; }

const void* host_get_extension(const clap_host_t*, const char* id) {
  static const clap_host_gui_t gui{
      .resize_hints_changed = resize_hints_changed,
      .request_resize = request_resize,
      .request_show = request_show,
      .request_hide = request_hide,
  };
  return std::strcmp(id, CLAP_EXT_GUI) == 0 ? &gui : nullptr;
}

int fail(const char* message) {
  std::fprintf(stderr, "native Nodal GUI probe: FAIL: %s\n", message);
  return 1;
}

struct StateBuffer { std::vector<uint8_t> bytes; };
uint32_t empty_event_count(const clap_input_events_t*) { return 0; }
const clap_event_header_t* empty_event_get(const clap_input_events_t*, uint32_t) {
  return nullptr;
}
int64_t write_state(const clap_ostream_t* stream, const void* bytes, uint64_t size) {
  auto* output = static_cast<StateBuffer*>(stream->ctx);
  const auto* first = static_cast<const uint8_t*>(bytes);
  output->bytes.insert(output->bytes.end(), first, first + size);
  return static_cast<int64_t>(size);
}

bool process_blocks(const clap_plugin_t* plugin, int count, int start_block) {
  constexpr uint32_t frames = 64;
  std::vector<float> left(frames), right(frames), cd_left(frames), cd_right(frames);
  float* ab_channels[] = {left.data(), right.data()};
  float* cd_channels[] = {cd_left.data(), cd_right.data()};
  clap_audio_buffer_t audio[2]{};
  audio[0].data32 = ab_channels;
  audio[0].channel_count = 2;
  audio[1].data32 = cd_channels;
  audio[1].channel_count = 2;
  clap_input_events_t events{.ctx = nullptr, .size = empty_event_count,
                             .get = empty_event_get};
  bool ok = true;
  for (int block = 0; block < count && ok; ++block) {
    clap_process_t context{};
    context.frames_count = frames;
    context.audio_outputs = audio;
    context.audio_outputs_count = 2;
    context.in_events = &events;
    context.steady_time = static_cast<int64_t>(start_block + block) * frames;
    ok = plugin->process(plugin, &context) != CLAP_PROCESS_ERROR;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return ok;
}

bool save_state(const clap_plugin_t* plugin, const char* path) {
  bool ok = true;
  {
    auto* state = static_cast<const clap_plugin_state_t*>(
        plugin->get_extension(plugin, CLAP_EXT_STATE));
    StateBuffer output;
    clap_ostream_t stream{.ctx = &output, .write = write_state};
    ok = state && state->save(plugin, &stream) && !output.bytes.empty();
    if (ok) {
      std::ofstream file(path, std::ios::binary | std::ios::trunc);
      file.write(reinterpret_cast<const char*>(output.bytes.data()),
                 static_cast<std::streamsize>(output.bytes.size()));
      ok = static_cast<bool>(file);
    }
  }
  return ok;
}

std::vector<uint8_t> snapshot_state(const clap_plugin_t* plugin) {
  auto* state = static_cast<const clap_plugin_state_t*>(
      plugin->get_extension(plugin, CLAP_EXT_STATE));
  StateBuffer output;
  clap_ostream_t stream{.ctx = &output, .write = write_state};
  if (!state || !state->save(plugin, &stream)) return {};
  return output.bytes;
}
}


static bool select_page(NSWindow* window, int page) {
  if (!window || page < 0 || page > 2)
    return page == 0;
  // The imported Nodal tab strip is at source coordinates x=1658, y=897,
  // with 184x67.5 tabs. Convert its logical coordinates to the 1680x884
  // probe surface and dispatch a normal Cocoa click through the host window.
  // Source RML coordinates are first normalized to the 1680-wide design and
  // then fitted by the host to the reported editor width (960 by default).
  // Use the actual window width so this probe exercises the same hit region as
  // REAPER/Logic instead of dispatching outside the Cocoa child view.
  const CGFloat scale = window.contentView.bounds.size.width / 2275.0;
  const CGFloat x = (1658.0 + (static_cast<CGFloat>(page) + 0.5) * 184.0) * scale;
  const CGFloat y_from_top = 897.0 * scale + 33.75 * scale;
  const CGFloat y = window.contentView.bounds.size.height - y_from_top;
  const auto point = NSMakePoint(x, y);
  const auto down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:1.0];
  const auto up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:0.0];
  if (!down || !up)
    return false;
  [window sendEvent:down];
  [window sendEvent:up];
  return true;
}

static bool select_browser_row(NSWindow* window, int row) {
  if (!window || row < 0 || row > 4)
    return row < 0;
  const CGFloat scale = window.contentView.bounds.size.width / 2275.0;
  const CGFloat browser_x = 75.0 * scale;
  const CGFloat browser_y = 105.0 * scale;
  const CGFloat browser_w = 2128.0 * scale;
  const CGFloat list_x = browser_w * 0.48;
  // The patch-manager list is a flex child below the tree header.  Its first
  // card is centered around authored y=365dp and the two-column grid advances
  // by 230dp; the old 100dp/44dp approximation clicked in the empty header,
  // so Browser rows appeared selected without ever reaching the data model.
  const CGFloat local_y = (260.0 + static_cast<CGFloat>(row) * 230.0) * scale;
  const CGFloat x = browser_x + list_x + 20.0;
  const CGFloat y_from_top = browser_y + local_y;
  const CGFloat y = window.contentView.bounds.size.height - y_from_top;
  const auto point = NSMakePoint(x, y);
  const auto down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:1.0];
  const auto up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:0.0];
  if (!down || !up)
    return false;
  [window sendEvent:down];
  [window sendEvent:up];
  return true;
}

static bool select_browser_source(NSWindow* window, int row) {
  if (!window || row < 0 || row > 2) return false;
  const CGFloat scale = window.contentView.bounds.size.width / 2275.0;
  const CGFloat x = (75.0 + 100.0) * scale;
  // The tree's visible entries are laid out below its heading at authored
  // y=280dp with an 80dp row pitch.  Keep this in design coordinates so the
  // same event remains valid at the fitted AU/CLAP editor size.
  const CGFloat y_from_top = (280.0 + static_cast<CGFloat>(row) * 80.0) * scale;
  const auto point = NSMakePoint(x, window.contentView.bounds.size.height - y_from_top);
  const auto down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:1.0];
  const auto up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:0.0];
  if (!down || !up) return false;
  [window sendEvent:down];
  [window sendEvent:up];
  return true;
}

static bool click_design_point(NSWindow* window, CGFloat design_x, CGFloat design_y) {
  if (!window) return false;
  const CGFloat scale = window.contentView.bounds.size.width / 2275.0;
  const CGFloat x = design_x * scale;
  const CGFloat y_from_top = design_y * scale;
  const NSPoint point = NSMakePoint(x, window.contentView.bounds.size.height - y_from_top);
  const auto down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:1.0];
  const auto up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:0.0];
  if (!down || !up) return false;
  [window sendEvent:down];
  [window sendEvent:up];
  return true;
}

static bool wheel_design_point(NSWindow* window, CGFloat design_x,
                               CGFloat design_y, int delta_y) {
  if (!window || !window.screen) return false;
  const CGFloat scale = window.contentView.bounds.size.width / 2275.0;
  const NSPoint local = NSMakePoint(design_x * scale,
      window.contentView.bounds.size.height - design_y * scale);
  const NSPoint screen = [window convertPointToScreen:local];
  const NSRect screen_bounds = window.screen.frame;
  const CGFloat quartz_y = NSMaxY(screen_bounds) - screen.y;
  CGEventRef cg_event = CGEventCreateScrollWheelEvent(
      nullptr, kCGScrollEventUnitLine, 1, static_cast<int32_t>(delta_y));
  if (!cg_event) return false;
  CGEventSetLocation(cg_event, CGPointMake(screen.x, quartz_y));
  NSEvent* event = [NSEvent eventWithCGEvent:cg_event];
  CFRelease(cg_event);
  if (!event) return false;
  [window sendEvent:event];
  return true;
}

static bool type_text(NSWindow* window, const char* utf8) {
  if (!window || !utf8) return false;
  if (!window.contentView.subviews.count ||
      ![window makeFirstResponder:window.contentView.subviews.firstObject] ||
      ![window.firstResponder respondsToSelector:@selector(insertText:replacementRange:)])
    return false;
  NSString* text = [NSString stringWithUTF8String:utf8];
  if (!text) return false;
  // The borderless probe window is not key at the macOS password screen.
  // Exercise the Cocoa text-input client of the attached plug-in view;
  // keyboard focus and OS event delivery still require a real DAW check.
  [(id<NSTextInputClient>)window.firstResponder insertText:text
      replacementRange:NSMakeRange(NSNotFound, 0)];
  return true;
}

static bool drag_design_range(NSWindow* window, CGFloat design_x0,
                              CGFloat design_y, CGFloat design_x1) {
  if (!window) return false;
  const CGFloat scale = window.contentView.bounds.size.width / 2275.0;
  const auto point_for = [&](CGFloat x) {
    return NSMakePoint(x * scale,
                       window.contentView.bounds.size.height - design_y * scale);
  };
  const auto down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:point_for(design_x0) modifierFlags:0 timestamp:0
      windowNumber:window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1.0];
  if (!down) return false;
  [window sendEvent:down];
  // Send intermediate points as real drag events. This verifies that a range
  // overlay handles continuous motion instead of only cycling on click.
  for (int step = 1; step <= 4; ++step) {
    const CGFloat x = design_x0 + (design_x1 - design_x0) *
        (static_cast<CGFloat>(step) / 4.0);
    const auto move = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDragged
        location:point_for(x) modifierFlags:0 timestamp:0
        windowNumber:window.windowNumber context:nil eventNumber:step
        clickCount:1 pressure:1.0];
    if (!move) return false;
    [window sendEvent:move];
  }
  const auto up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:point_for(design_x1) modifierFlags:0 timestamp:0
      windowNumber:window.windowNumber context:nil eventNumber:5 clickCount:1 pressure:0.0];
  if (!up) return false;
  [window sendEvent:up];
  return true;
}

static bool drag_design_knob(NSWindow* window, CGFloat design_x,
                             CGFloat design_y0, CGFloat design_y1) {
  if (!window) return false;
  const CGFloat scale = window.contentView.bounds.size.width / 2275.0;
  const auto point_for = [&](CGFloat y) {
    return NSMakePoint(design_x * scale,
                       window.contentView.bounds.size.height - y * scale);
  };
  const auto down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:point_for(design_y0) modifierFlags:0 timestamp:0
      windowNumber:window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1.0];
  if (!down) return false;
  [window sendEvent:down];
  for (int step = 1; step <= 30; ++step) {
    const CGFloat y = design_y0 + (design_y1 - design_y0) *
        (static_cast<CGFloat>(step) / 30.0);
    const auto move = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDragged
        location:point_for(y) modifierFlags:0 timestamp:step / 60.0
        windowNumber:window.windowNumber context:nil eventNumber:step
        clickCount:1 pressure:1.0];
    if (!move) return false;
    [window sendEvent:move];
    [[NSRunLoop currentRunLoop]
        runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1.0 / 60.0]];
  }
  const auto up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:point_for(design_y1) modifierFlags:0 timestamp:31.0 / 60.0
      windowNumber:window.windowNumber context:nil eventNumber:31
      clickCount:1 pressure:0.0];
  if (!up) return false;
  [window sendEvent:up];
  return true;
}

static bool capture_window(NSWindow* window, const char* path) {
  if (!path || !*path) return true;
  CGImageRef image = probe_capture::window_image(window);
  if (!image) return false;
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
                                                           (const UInt8*)path, strlen(path), false);
  CGImageDestinationRef destination = url ? CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr) : nullptr;
  bool ok = false;
  if (destination) {
    CGImageDestinationAddImage(destination, image, nullptr);
    ok = CGImageDestinationFinalize(destination);
  }
  if (destination) CFRelease(destination);
  if (url) CFRelease(url);
  CGImageRelease(image);
  return ok;
}

int main(int argc, char** argv) {
  if (argc < 2 || argc > 3) return fail("usage: native_nodal_gui_probe <CLAP executable> [capture.png]");
  @autoreleasepool {
    [NSApplication sharedApplication];
    void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (handle) probe_capture::set_library(handle);
    if (!handle) return fail(dlerror());
    auto close = [&] { dlclose(handle); };
    auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(handle, "clap_entry"));
    if (!entry || !entry->init(argv[1])) { close(); return fail("entry init"); }
    auto finish = [&] { entry->deinit(); close(); };
    auto* factory = static_cast<const clap_plugin_factory_t*>(
        entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!factory || factory->get_plugin_count(factory) != 1) {
      finish(); return fail("factory/count");
    }
    auto* descriptor = factory->get_plugin_descriptor(factory, 0);
    clap_host_t host{};
    host.clap_version = CLAP_VERSION;
    host.name = "Pulp native Nodal GUI probe";
    host.vendor = "Pulp Importer";
    host.version = "1";
    host.get_extension = host_get_extension;
    host.request_restart = restart;
    host.request_process = request_process;
    host.request_callback = request_callback;
    auto* plugin = factory->create_plugin(factory, &host, descriptor->id);
    if (!plugin || !plugin->init(plugin)) {
      if (plugin) plugin->destroy(plugin);
      finish(); return fail("plugin init");
    }
    auto* gui = static_cast<const clap_plugin_gui_t*>(
        plugin->get_extension(plugin, CLAP_EXT_GUI));
    if (!gui || !gui->is_api_supported(plugin, CLAP_WINDOW_API_COCOA, false)) {
      plugin->destroy(plugin); finish(); return fail("embedded Cocoa unsupported");
    }
    if (!gui->create(plugin, CLAP_WINDOW_API_COCOA, false)) {
      plugin->destroy(plugin); finish(); return fail("gui create");
    }
    uint32_t width = 0, height = 0;
    const bool sized = gui->get_size(plugin, &width, &height);
    if (!sized || width == 0 || height == 0) {
      gui->destroy(plugin); plugin->destroy(plugin); finish();
      return fail("native view did not report a size");
    }
    NSRect rect = NSMakeRect(0, 0, width, height);
    NSWindow* window = [[NSWindow alloc]
        initWithContentRect:rect
                  styleMask:NSWindowStyleMaskBorderless
                    backing:NSBackingStoreBuffered
                      defer:NO];
    clap_window_t parent{};
    parent.api = CLAP_WINDOW_API_COCOA;
    // Pulp's Cocoa PluginViewHost attaches its layer to an NSView, not the
    // containing NSWindow. Passing the window would be accepted by the CLAP
    // ABI but fails when the host calls addSubview:.
    parent.cocoa = (__bridge void*)[window contentView];
    if (!gui->set_parent(plugin, &parent) || !gui->show(plugin)) {
      gui->destroy(plugin); plugin->destroy(plugin); finish();
      return fail("native view attach/show");
    }
    [window orderFront:nil];
    const char* wait_env = std::getenv("PULP_GUI_PROBE_WAIT_MS");
    const double wait_seconds = wait_env ? std::max(0.1, std::atof(wait_env) / 1000.0) : 0.1;
    [[NSRunLoop currentRunLoop]
        runUntilDate:[NSDate dateWithTimeIntervalSinceNow:wait_seconds]];
    const char* state_path = std::getenv("PULP_GUI_PROBE_STATE_PATH");
    const bool processing = state_path && *state_path;
    constexpr uint32_t frames = 64;
    constexpr int warm_blocks = 4096;
    if (processing && (!plugin->activate(plugin, 98304.0, 1, frames) ||
                       !plugin->start_processing(plugin) ||
                       !process_blocks(plugin, warm_blocks, 0))) {
      gui->destroy(plugin); plugin->destroy(plugin); finish();
      return fail("warm processing");
    }
    // A second live instance must not consume the first editor's Browser
    // selection. Keep its state before and after the real Cocoa row click.
    const bool isolate_patch = std::getenv("PULP_GUI_PROBE_PATCH_ISOLATION") != nullptr;
    const bool require_primary_change =
        std::getenv("PULP_GUI_PROBE_REQUIRE_PRIMARY_CHANGE") != nullptr;
    if (isolate_patch && !processing)
      return fail("patch isolation requires PULP_GUI_PROBE_STATE_PATH");
    const clap_plugin_t* peer = nullptr;
    std::vector<uint8_t> primary_before;
    std::vector<uint8_t> peer_before;
    if (isolate_patch) {
      peer = factory->create_plugin(factory, &host, descriptor->id);
      if (!peer || !peer->init(peer) ||
          !peer->activate(peer, 98304.0, 1, frames) ||
          !peer->start_processing(peer) ||
          !process_blocks(peer, warm_blocks, 0) ||
          (primary_before = snapshot_state(plugin)).empty() ||
          (peer_before = snapshot_state(peer)).empty())
        return fail("peer warm processing/state");
    }
    [[NSRunLoop currentRunLoop]
        runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    const char* page_env = std::getenv("PULP_GUI_PROBE_PAGE");
    const int requested_page = page_env ? std::clamp(std::atoi(page_env), 0, 2) : 0;
    if (!select_page(window, requested_page)) {
      gui->destroy(plugin); plugin->destroy(plugin); finish();
      return fail("page selection");
    }
    [[NSRunLoop currentRunLoop]
        runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    if (const char* source_env = std::getenv("PULP_GUI_PROBE_SOURCE_ROW");
        requested_page == 1 && source_env && *source_env &&
        !select_browser_source(window, std::clamp(std::atoi(source_env), 0, 2))) {
      gui->destroy(plugin); plugin->destroy(plugin); finish();
      return fail("browser source selection");
    }
    const char* row_env = std::getenv("PULP_GUI_PROBE_ROW");
    const int requested_row = row_env ? std::clamp(std::atoi(row_env), -1, 4) : -1;
    if (requested_page == 1 && requested_row >= 0 &&
        !select_browser_row(window, requested_row)) {
      gui->destroy(plugin); plugin->destroy(plugin); finish();
      return fail("browser row selection");
    }
    // Optional semantic click probes use source-design coordinates, so the
    // same event path is exercised at the fitted size used by REAPER/Logic.
    // Format: PULP_GUI_PROBE_CLICKS="x,y;x,y".
    if (const char* clicks = std::getenv("PULP_GUI_PROBE_CLICKS"); clicks && *clicks) {
      std::string text(clicks);
      std::size_t begin = 0;
      while (begin < text.size()) {
        const auto end = text.find(';', begin);
        const auto token = text.substr(begin, end == std::string::npos ? end : end - begin);
        const auto comma = token.find(',');
        if (comma != std::string::npos) {
          const CGFloat x = std::atof(token.substr(0, comma).c_str());
          const CGFloat y = std::atof(token.substr(comma + 1).c_str());
          if (!click_design_point(window, x, y)) {
            gui->destroy(plugin); plugin->destroy(plugin); finish();
            return fail("semantic click probe");
          }
        }
        if (end == std::string::npos) break;
        begin = end + 1;
      }
    }
    if (const char* typed = std::getenv("PULP_GUI_PROBE_TEXT"); typed && *typed &&
        !type_text(window, typed)) {
      gui->destroy(plugin); plugin->destroy(plugin); finish();
      return fail("text input probe");
    }
    // Format: PULP_GUI_PROBE_WHEELS="x,y,delta;x,y,delta" (positive moves
    // down the Browser list). Dispatch through the Cocoa host window so the
    // browser's normal wheel hit path is tested.
    if (const char* wheels = std::getenv("PULP_GUI_PROBE_WHEELS"); wheels && *wheels) {
      std::string text(wheels);
      std::size_t begin = 0;
      while (begin < text.size()) {
        const auto end = text.find(';', begin);
        const auto token = text.substr(begin, end == std::string::npos ? end : end - begin);
        const auto comma1 = token.find(',');
        const auto comma2 = comma1 == std::string::npos
                                ? std::string::npos : token.find(',', comma1 + 1);
        if (comma1 != std::string::npos && comma2 != std::string::npos &&
            !wheel_design_point(window,
                std::atof(token.substr(0, comma1).c_str()),
                std::atof(token.substr(comma1 + 1, comma2 - comma1 - 1).c_str()),
                std::atoi(token.substr(comma2 + 1).c_str()))) {
          gui->destroy(plugin); plugin->destroy(plugin); finish();
          return fail("wheel probe");
        }
        if (end == std::string::npos) break;
        begin = end + 1;
      }
    }
    // Optional range probes use source-design coordinates. Format:
    // "x0,y,x1;x0,y,x1". Each entry emits four intermediate drag points.
    if (const char* drags = std::getenv("PULP_GUI_PROBE_DRAGS"); drags && *drags) {
      std::string text(drags);
      std::size_t begin = 0;
      while (begin < text.size()) {
        const auto end = text.find(';', begin);
        const auto token = text.substr(begin, end == std::string::npos ? end : end - begin);
        const auto comma1 = token.find(',');
        const auto comma2 = comma1 == std::string::npos
                                ? std::string::npos
                                : token.find(',', comma1 + 1);
        if (comma1 != std::string::npos && comma2 != std::string::npos) {
          const CGFloat x0 = std::atof(token.substr(0, comma1).c_str());
          const CGFloat y = std::atof(token.substr(comma1 + 1,
                                                   comma2 - comma1 - 1).c_str());
          const CGFloat x1 = std::atof(token.substr(comma2 + 1).c_str());
          if (!drag_design_range(window, x0, y, x1)) {
            gui->destroy(plugin); plugin->destroy(plugin); finish();
            return fail("range drag probe");
          }
        }
        if (end == std::string::npos) break;
        begin = end + 1;
      }
    }
    // Vertical knob gestures with one event per display tick. The earlier
    // range probe moves horizontally and cannot exercise knob rotation.
    // Format: PULP_GUI_PROBE_KNOB_DRAGS="x,y0,y1;x,y0,y1".
    if (const char* drags = std::getenv("PULP_GUI_PROBE_KNOB_DRAGS"); drags && *drags) {
      std::string text(drags);
      std::size_t begin = 0;
      while (begin < text.size()) {
        const auto end = text.find(';', begin);
        const auto token = text.substr(begin, end == std::string::npos ? end : end - begin);
        const auto comma1 = token.find(',');
        const auto comma2 = comma1 == std::string::npos
                                ? std::string::npos : token.find(',', comma1 + 1);
        if (comma1 != std::string::npos && comma2 != std::string::npos &&
            !drag_design_knob(window,
                              std::atof(token.substr(0, comma1).c_str()),
                              std::atof(token.substr(comma1 + 1, comma2 - comma1 - 1).c_str()),
                              std::atof(token.substr(comma2 + 1).c_str()))) {
          gui->destroy(plugin); plugin->destroy(plugin); finish();
          return fail("knob drag probe");
        }
        if (end == std::string::npos) break;
        begin = end + 1;
      }
    }
    [[NSRunLoop currentRunLoop]
        runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    if (processing) {
      bool ok = process_blocks(plugin, 512, warm_blocks);
      if (ok) {
        if (const char* row = std::getenv("PULP_GUI_PROBE_POST_ROW");
            row && *row && requested_page == 1)
          ok = select_browser_row(window, std::clamp(std::atoi(row), 0, 4));
        if (const char* clicks = std::getenv("PULP_GUI_PROBE_POST_CLICKS"); clicks && *clicks) {
          std::string text(clicks);
          std::size_t begin = 0;
          while (begin < text.size()) {
            const auto end = text.find(';', begin);
            const auto token = text.substr(begin, end == std::string::npos ? end : end - begin);
            const auto comma = token.find(',');
            if (comma != std::string::npos)
              ok = click_design_point(window,
                  std::atof(token.substr(0, comma).c_str()),
                  std::atof(token.substr(comma + 1).c_str())) && ok;
            if (end == std::string::npos) break;
            begin = end + 1;
          }
        }
      }
      if (ok) {
        const char* post_blocks_env = std::getenv("PULP_GUI_PROBE_POST_BLOCKS");
        const int post_blocks = post_blocks_env ? std::max(512, std::atoi(post_blocks_env)) : 512;
        ok = process_blocks(plugin, post_blocks, warm_blocks + post_blocks) &&
                   save_state(plugin, state_path);
      }
      if (const char* post_wait = std::getenv("PULP_GUI_PROBE_POST_WAIT_MS");
          post_wait && *post_wait) {
        const auto milliseconds = std::max(0, std::atoi(post_wait));
        std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
      }
      if (ok && isolate_patch) {
        ok = process_blocks(peer, 512, warm_blocks + 512);
        const auto peer_after = snapshot_state(peer);
        const auto primary_after = snapshot_state(plugin);
        ok = ok && (!require_primary_change && requested_row < 0
                        ? true : primary_after != primary_before) &&
             peer_after == peer_before;
      }
      plugin->stop_processing(plugin);
      plugin->deactivate(plugin);
      if (peer) {
        peer->stop_processing(peer);
        peer->deactivate(peer);
        peer->destroy(peer);
      }
      if (!ok) {
        gui->destroy(plugin); plugin->destroy(plugin); finish();
        return fail(isolate_patch ? "Browser patch changed another plugin instance" :
                                    "process and save state");
      }
    }
    [[NSRunLoop currentRunLoop]
        runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
    if (argc == 3 && !capture_window(window, argv[2])) {
      gui->destroy(plugin); plugin->destroy(plugin); finish();
      return fail("window capture");
    }
    gui->hide(plugin);
    gui->destroy(plugin);
    [window close];
    plugin->destroy(plugin);
    finish();
    std::printf("native Nodal GUI probe: PASS (create, size=%ux%u, Cocoa attach, show, page=%d, row=%d, hide, destroy%s)\n",
                width, height, requested_page, requested_row, argc == 3 ? ", capture" : "");
    return 0;
  }
}
