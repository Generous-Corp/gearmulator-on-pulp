#include "../../../framework/pulp/pulpUiLib/testWindowOffscreen.h"  // GM_PULP_TEST_WINDOWS_OFFSCREEN=1 places every window beyond the displays
#import <AudioUnit/AUCocoaUIView.h>
#import <AudioToolbox/AudioToolbox.h>
#import <Cocoa/Cocoa.h>

#include <dlfcn.h>
#include "probe_window_capture.h"
#include "nodal_ui_manifest.hpp"
#include "nodal_midi_state.hpp"
#include "nodal_performance_manifest.hpp"
#include "nodal_probe_parameters.hpp"
#if defined(NODAL_PM_REGISTER)
#include "nodal_pm_register.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Real AU v2 Browser proof. This deliberately loads an explicitly supplied
// executable and never replaces an installed component. ROM bytes remain an
// operator supplied environment input (PULP_NODAL_ROM).
// What AppKit hands a drop target while files are dragged over it: where, and the pasteboard with the
// files' URLs. The view's NSDraggingDestination methods read only these.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wprotocol"
@interface ProbeDraggingInfo : NSObject <NSDraggingInfo>
@property(nonatomic) NSPoint location;
@property(nonatomic, retain) NSPasteboard* board;
@end
@implementation ProbeDraggingInfo
- (NSPoint)draggingLocation { return self.location; }
- (NSPasteboard*)draggingPasteboard { return self.board; }
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationCopy; }
- (NSInteger)draggingSequenceNumber { return 1; }
- (id)draggingSource { return nil; }
- (NSWindow*)draggingDestinationWindow { return nil; }
@end
#pragma clang diagnostic pop

namespace {
using Bytes = std::vector<uint8_t>;
bool ok(OSStatus s, const char* step) {
  if (s == noErr) return true;
  std::fprintf(stderr, "FAIL %s status=%d\n", step, static_cast<int>(s));
  return false;
}
int fail(const char* text) { std::fprintf(stderr, "AU_BROWSER_RESULT FAIL reason=%s\n", text); return 1; }

struct AutomationReceiptEvent {
  AudioUnitEventType type = kAudioUnitEvent_PropertyChange;
  AudioUnitParameterID parameter_id = 0;
  AudioUnitScope scope = kAudioUnitScope_Global;
  AudioUnitElement element = 0;
  AudioUnitParameterValue value = 0.0f;
  UInt64 host_time = 0;
};

const char* automation_event_name(AudioUnitEventType type) {
  switch (type) {
    case kAudioUnitEvent_BeginParameterChangeGesture: return "begin";
    case kAudioUnitEvent_ParameterValueChange: return "value";
    case kAudioUnitEvent_EndParameterChangeGesture: return "end";
    case kAudioUnitEvent_PropertyChange: return "property";
  }
  return "unknown";
}

void automation_event_proc(void* user_data, void* /*object*/,
                           const AudioUnitEvent* event, UInt64 host_time,
                           AudioUnitParameterValue value);

// AU v2 has no AUParameterTree automation observer. Its host-visible receipt
// surface is AUEventListenerNotify/AUEventListener, so this listener records
// the exact event type and parameter address delivered by the adapter.
class AutomationEventListener {
 public:
  explicit AutomationEventListener(AudioUnit unit) : unit_(unit) {}
  ~AutomationEventListener() { dispose(); }

  AutomationEventListener(const AutomationEventListener&) = delete;
  AutomationEventListener& operator=(const AutomationEventListener&) = delete;

  bool attach(const std::vector<AudioUnitParameterID>& ids) {
    if (listener_) return false;
    if (AUEventListenerCreate(automation_event_proc, this, CFRunLoopGetCurrent(),
                              kCFRunLoopDefaultMode, 0.0f, 0.0f,
                              &listener_) != noErr)
      return false;
    for (const auto id : ids) {
      for (const auto type : {kAudioUnitEvent_BeginParameterChangeGesture,
                              kAudioUnitEvent_ParameterValueChange,
                              kAudioUnitEvent_EndParameterChangeGesture}) {
        AudioUnitEvent event{};
        event.mEventType = type;
        event.mArgument.mParameter.mAudioUnit = unit_;
        event.mArgument.mParameter.mParameterID = id;
        event.mArgument.mParameter.mScope = kAudioUnitScope_Global;
        event.mArgument.mParameter.mElement = 0;
        const auto status = AUEventListenerAddEventType(listener_, unit_, &event);
        if (status != noErr) {
          std::fprintf(stderr, "automation_listener_add type=%u id=%u status=%d\n",
                       static_cast<unsigned>(type), static_cast<unsigned>(id),
                       static_cast<int>(status));
          dispose();
          return false;
        }
      }
      ids_.push_back(id);
    }
    return true;
  }

  void clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    events_.clear();
  }

  std::vector<AutomationReceiptEvent> snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return events_;
  }

  void dispose() {
    if (!listener_) return;
    for (const auto id : ids_) {
      for (const auto type : {kAudioUnitEvent_BeginParameterChangeGesture,
                              kAudioUnitEvent_ParameterValueChange,
                              kAudioUnitEvent_EndParameterChangeGesture}) {
        AudioUnitEvent event{};
        event.mEventType = type;
        event.mArgument.mParameter.mAudioUnit = unit_;
        event.mArgument.mParameter.mParameterID = id;
        event.mArgument.mParameter.mScope = kAudioUnitScope_Global;
        event.mArgument.mParameter.mElement = 0;
        AUEventListenerRemoveEventType(listener_, unit_, &event);
      }
    }
    ids_.clear();
    AUListenerDispose(listener_);
    listener_ = nullptr;
  }

 private:
  friend void automation_event_proc(void*, void*, const AudioUnitEvent*, UInt64,
                                    AudioUnitParameterValue);
  AudioUnit unit_ = nullptr;
  AUEventListenerRef listener_ = nullptr;
  std::vector<AudioUnitParameterID> ids_;
  mutable std::mutex mutex_;
  std::vector<AutomationReceiptEvent> events_;
};

void automation_event_proc(void* user_data, void* /*object*/,
                           const AudioUnitEvent* event, UInt64 host_time,
                           AudioUnitParameterValue value) {
  if (!user_data || !event || event->mEventType == kAudioUnitEvent_PropertyChange)
    return;
  auto* listener = static_cast<AutomationEventListener*>(user_data);
  AutomationReceiptEvent receipt;
  receipt.type = event->mEventType;
  receipt.parameter_id = event->mArgument.mParameter.mParameterID;
  receipt.scope = event->mArgument.mParameter.mScope;
  receipt.element = event->mArgument.mParameter.mElement;
  receipt.value = value;
  receipt.host_time = host_time;
  std::lock_guard<std::mutex> lock(listener->mutex_);
  listener->events_.push_back(receipt);
}

using pulp_importer_native_nodal::nodal_probe_get;
using pulp_importer_native_nodal::nodal_probe_host_id;
using pulp_importer_native_nodal::nodal_probe_host_parameter;

bool ordered_automation_receipt(const std::vector<AutomationReceiptEvent>& events,
                                AudioUnitParameterID expected_id,
                                std::size_t& value_count) {
  bool saw_begin = false, saw_end = false;
  value_count = 0;
  for (const auto& event : events) {
    if (event.parameter_id != expected_id || event.scope != kAudioUnitScope_Global ||
        event.element != 0)
      return false;
    switch (event.type) {
      case kAudioUnitEvent_BeginParameterChangeGesture:
        if (saw_begin || saw_end) return false;
        saw_begin = true;
        break;
      case kAudioUnitEvent_ParameterValueChange:
        if (!saw_begin || saw_end) return false;
        ++value_count;
        break;
      case kAudioUnitEvent_EndParameterChangeGesture:
        if (!saw_begin || saw_end || value_count == 0) return false;
        saw_end = true;
        break;
      default:
        return false;
    }
  }
  return saw_begin && value_count > 0 && saw_end;
}

CGFloat authored_scale(NSWindow* window);

// The editor as it renders, as a bitmap (device pixels), read in-process (probe_window_capture.h).
NSBitmapImageRep* window_bitmap(NSWindow* window) {
  CGImageRef image = probe_capture::window_image(window);
  if (!image) return nil;
  NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc] initWithCGImage:image];
  CGImageRelease(image);
  return bitmap;
}

// 8-bit R, G, B of a pixel in the bitmap's own colour space (no conversion, so
// a flat fill keeps its exact value), whatever the component order.
std::array<int, 3> pixel_rgb(NSBitmapImageRep* bitmap, NSInteger x, NSInteger y) {
  NSUInteger raw[5] = {};
  [bitmap getPixel:raw atX:x y:y];
  const bool alpha_first = (bitmap.bitmapFormat & NSBitmapFormatAlphaFirst) != 0 && bitmap.hasAlpha;
  const NSUInteger* rgb = alpha_first ? raw + 1 : raw;
  return {static_cast<int>(rgb[0]), static_cast<int>(rgb[1]), static_cast<int>(rgb[2])};
}

// Device pixels of `bitmap` inside an authored-document rect.
struct DeviceRect { NSInteger x0, y0, x1, y1; };
DeviceRect device_rect(NSWindow* window, NSBitmapImageRep* bitmap, CGFloat x, CGFloat y,
                       CGFloat w, CGFloat h) {
  const CGFloat scale = authored_scale(window) * bitmap.pixelsWide / window.contentView.bounds.size.width;
  return {static_cast<NSInteger>(x * scale), static_cast<NSInteger>(y * scale),
          static_cast<NSInteger>((x + w) * scale), static_cast<NSInteger>((y + h) * scale)};
}

// LCD glyph pixels (pure red: the chrome red has green and blue in it) in an
// authored rect. The status bar's focused-parameter readout draws its text
// this way on a near-black box, so an empty readout has none.
int lcd_text_pixels(NSWindow* window, CGFloat x, CGFloat y, CGFloat w, CGFloat h) {
  NSBitmapImageRep* bitmap = window_bitmap(window);
  if (!bitmap) return -1;
  const auto r = device_rect(window, bitmap, x, y, w, h);
  int count = 0;
  for (NSInteger py = r.y0; py < r.y1 && py < bitmap.pixelsHigh; ++py)
    for (NSInteger px = r.x0; px < r.x1 && px < bitmap.pixelsWide; ++px) {
      const auto rgb = pixel_rgb(bitmap, px, py);
      if (rgb[0] > 150 && rgb[1] < 16 && rgb[2] < 16) ++count;  // LCD glyph red, not the chrome
    }
  return count;
}

bool capture_window(NSWindow* window, const char* path) {
  if (!path || !*path) return true;
  CGImageRef image = probe_capture::window_image(window);
  if (!image) return false;
  NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc] initWithCGImage:image];
  // A capture can succeed while returning a flat frame when the editor has not
  // drawn yet. Reject a visually flat window before preserving
  // it as UX evidence.
  double minimum = 1.0, maximum = 0.0;
  if (bitmap && bitmap.pixelsWide > 0 && bitmap.pixelsHigh > 0) {
    for (NSInteger row = 0; row < 16; ++row) {
      for (NSInteger column = 0; column < 16; ++column) {
        NSColor* color = [[bitmap colorAtX:(column * bitmap.pixelsWide / 16)
                                      y:(row * bitmap.pixelsHigh / 16)]
            colorUsingColorSpace:[NSColorSpace deviceRGBColorSpace]];
        if (!color) continue;
        const double brightness = (color.redComponent + color.greenComponent +
                                   color.blueComponent) / 3.0;
        minimum = std::min(minimum, brightness);
        maximum = std::max(maximum, brightness);
      }
    }
  }
  NSData* png = maximum - minimum > 0.05 ?
      [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}] : nil;
  const bool saved = png && [png writeToFile:[NSString stringWithUTF8String:path] atomically:YES];
  [bitmap release];
  CGImageRelease(image);
  return saved;
}

// FNV-1a over the RGBA pixels of an authored-document rectangle in a capture
// of the (borderless) probe window. Lets a receipt prove a control's pixels
// changed, not merely its parameter. Returns 0 when the capture fails.
uint64_t region_hash(NSWindow* window, CGFloat left, CGFloat top,
                     CGFloat width, CGFloat height) {
  CGImageRef image = probe_capture::window_image(window);
  if (!image) return 0;
  const auto content = window.contentView.bounds.size;
  const double pixels_per_point = CGImageGetWidth(image) / content.width;
  const double fit = std::min(content.width / 2275.0, content.height / 1197.0);
  const CGRect crop = CGRectIntegral(CGRectMake(left * fit * pixels_per_point,
      top * fit * pixels_per_point, width * fit * pixels_per_point,
      height * fit * pixels_per_point));
  CGImageRef cropped = CGImageCreateWithImageInRect(image, crop);
  CGImageRelease(image);
  if (!cropped) return 0;
  NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc] initWithCGImage:cropped];
  CGImageRelease(cropped);
  uint64_t hash = 14695981039346656037ull;
  const auto* bytes = bitmap.bitmapData;
  const auto length = static_cast<std::size_t>(bitmap.bytesPerRow) * bitmap.pixelsHigh;
  for (std::size_t i = 0; bytes && i < length; ++i) {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
  [bitmap release];
  return hash;
}

// How many pixels of an authored-document rectangle, in a capture of the probe
// window, are within `tolerance` of a colour on every channel. Counts what a
// control draws, so a receipt can show a mark appeared and went again.
std::size_t region_color_count(NSWindow* window, CGFloat left, CGFloat top, CGFloat width,
                               CGFloat height, int red, int green, int blue, int tolerance) {
  CGImageRef image = probe_capture::window_image(window);
  if (!image) return 0;
  const auto content = window.contentView.bounds.size;
  const double pixels_per_point = CGImageGetWidth(image) / content.width;
  const double fit = std::min(content.width / 2275.0, content.height / 1197.0);
  const CGRect crop = CGRectIntegral(CGRectMake(left * fit * pixels_per_point,
      top * fit * pixels_per_point, width * fit * pixels_per_point,
      height * fit * pixels_per_point));
  CGImageRef cropped = CGImageCreateWithImageInRect(image, crop);
  CGImageRelease(image);
  if (!cropped) return 0;
  NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc] initWithCGImage:cropped];
  CGImageRelease(cropped);
  std::size_t count = 0;
  for (NSInteger y = 0; y < bitmap.pixelsHigh; ++y) {
    for (NSInteger x = 0; x < bitmap.pixelsWide; ++x) {
      NSColor* color = [[bitmap colorAtX:x y:y] colorUsingColorSpace:[NSColorSpace deviceRGBColorSpace]];
      if (!color) continue;
      if (std::abs(static_cast<int>(color.redComponent * 255.0 + 0.5) - red) <= tolerance &&
          std::abs(static_cast<int>(color.greenComponent * 255.0 + 0.5) - green) <= tolerance &&
          std::abs(static_cast<int>(color.blueComponent * 255.0 + 0.5) - blue) <= tolerance)
        ++count;
    }
  }
  [bitmap release];
  return count;
}

// The mean of (r + g + b) / 3 over an authored-document rectangle of a capture of
// the probe window; -1 when the capture fails.
double region_mean_luma(NSWindow* window, CGFloat left, CGFloat top, CGFloat width, CGFloat height) {
  CGImageRef image = probe_capture::window_image(window);
  if (!image) return -1;
  const auto content = window.contentView.bounds.size;
  const double pixels_per_point = CGImageGetWidth(image) / content.width;
  const double fit = std::min(content.width / 2275.0, content.height / 1197.0);
  const CGRect crop = CGRectIntegral(CGRectMake(left * fit * pixels_per_point,
      top * fit * pixels_per_point, width * fit * pixels_per_point,
      height * fit * pixels_per_point));
  CGImageRef cropped = CGImageCreateWithImageInRect(image, crop);
  CGImageRelease(image);
  if (!cropped) return -1;
  NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc] initWithCGImage:cropped];
  CGImageRelease(cropped);
  double sum = 0;
  std::size_t count = 0;
  for (NSInteger y = 0; y < bitmap.pixelsHigh; ++y) {
    for (NSInteger x = 0; x < bitmap.pixelsWide; ++x) {
      NSColor* color = [[bitmap colorAtX:x y:y] colorUsingColorSpace:[NSColorSpace deviceRGBColorSpace]];
      if (!color) continue;
      sum += (color.redComponent + color.greenComponent + color.blueComponent) * 255.0 / 3.0;
      ++count;
    }
  }
  [bitmap release];
  return count ? sum / count : -1;
}

// How many pixels of a region of the editor (in authored points from the top
// left, like region_color_count) satisfy `matches(red, green, blue)`.
template <class Matches>
std::size_t region_count_if(NSWindow* window, CGFloat left, CGFloat top, CGFloat width,
                            CGFloat height, Matches&& matches) {
  CGImageRef image = probe_capture::window_image(window);
  if (!image) return 0;
  const auto content = window.contentView.bounds.size;
  const double pixels_per_point = CGImageGetWidth(image) / content.width;
  const double fit = std::min(content.width / 2275.0, content.height / 1197.0);
  const CGRect crop = CGRectIntegral(CGRectMake(left * fit * pixels_per_point,
      top * fit * pixels_per_point, width * fit * pixels_per_point,
      height * fit * pixels_per_point));
  CGImageRef cropped = CGImageCreateWithImageInRect(image, crop);
  CGImageRelease(image);
  if (!cropped) return 0;
  NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc] initWithCGImage:cropped];
  CGImageRelease(cropped);
  std::size_t count = 0;
  for (NSInteger y = 0; y < bitmap.pixelsHigh; ++y) {
    for (NSInteger x = 0; x < bitmap.pixelsWide; ++x) {
      NSColor* color = [[bitmap colorAtX:x y:y] colorUsingColorSpace:[NSColorSpace deviceRGBColorSpace]];
      if (!color) continue;
      if (matches(static_cast<int>(color.redComponent * 255.0 + 0.5),
                  static_cast<int>(color.greenComponent * 255.0 + 0.5),
                  static_cast<int>(color.blueComponent * 255.0 + 0.5)))
        ++count;
    }
  }
  [bitmap release];
  return count;
}

bool uses_rml_editor() {
  const auto* subtype = std::getenv("PULP_AU_SUBTYPE");
  return subtype && std::strcmp(subtype, "Nnrl") == 0;
}
CGFloat authored_scale(NSWindow* window) {
  const auto size = window.contentView.bounds.size;
  // Production fits the authored root exactly to the editor viewport (the
  // RmlUi body transform and the input router share this scale, with no
  // margin). A stale extra factor here shifts every probe point toward the
  // origin, which large knobs tolerate but 40dp range tracks do not.
  return std::min(size.width / 2275.0, size.height / 1197.0);
}

// AppKit synthetic events need the same time base and sequencing metadata as
// events produced by the window server. Zero timestamps/event numbers can be
// constructed successfully but are ignored by hosted controls during hit
// testing and gesture capture.
NSInteger next_synthetic_event_number() {
  static NSInteger number = 0;
  return ++number;
}
NSTimeInterval next_synthetic_timestamp() {
  static NSTimeInterval previous = 0.0;
  const NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
  previous = std::max(now, previous + 1.0e-6);
  return previous;
}

bool mouse_click(NSWindow* window, CGFloat x, CGFloat y_top,
                 const char* pressed_capture = nullptr) {
  if (!window) return false;
  const CGFloat scale = authored_scale(window);
  const NSPoint p = NSMakePoint(x * scale,
      window.contentView.bounds.size.height - y_top * scale);
  NSEvent* down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:p modifierFlags:0 timestamp:next_synthetic_timestamp()
      windowNumber:window.windowNumber context:nil
      eventNumber:next_synthetic_event_number() clickCount:1 pressure:1.0];
  if (!down) return false;
  [window sendEvent:down];
  bool captured = true;
  if (pressed_capture) {
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.2]];
    captured = capture_window(window, pressed_capture);
  }
  NSEvent* up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:p modifierFlags:0 timestamp:next_synthetic_timestamp()
      windowNumber:window.windowNumber context:nil
      eventNumber:next_synthetic_event_number() clickCount:1 pressure:0.0];
  if (!up) return false;
  [window sendEvent:up];
  return captured;
}

NSView* find_drop_view(NSView* view) {
  if ([view respondsToSelector:@selector(performDragOperation:)]) return view;
  for (NSView* child in view.subviews)
    if (NSView* found = find_drop_view(child)) return found;
  return nil;
}

// Files dragged over the editor and dropped at authored document coordinates, through the editor view's
// NSDraggingDestination methods as AppKit calls them: entered, updated on the way, perform.
bool drop_files(NSWindow* window, NSView* editor, const std::vector<std::string>& files, CGFloat x, CGFloat y_top) {
  NSView* target = find_drop_view(editor);
  std::printf("AU_BROWSER_FILE_DROP_DEBUG drop_view=%s\n", target ? [NSStringFromClass([target class]) UTF8String] : "<none>");
  if (!target) return false;
  NSPasteboard* board = [NSPasteboard pasteboardWithUniqueName];
  NSMutableArray* urls = [NSMutableArray array];
  for (const auto& f : files) [urls addObject:[NSURL fileURLWithPath:[NSString stringWithUTF8String:f.c_str()]]];
  [board clearContents];
  if (![board writeObjects:urls]) return false;
  const CGFloat scale = authored_scale(window);
  const CGFloat h = window.contentView.bounds.size.height;
  ProbeDraggingInfo* info = [[[ProbeDraggingInfo alloc] init] autorelease];
  info.board = board;
  info.location = NSMakePoint(x * scale + 40, h - y_top * scale - 30);  // entering away from the target
  const NSDragOperation entered = [target draggingEntered:info];
  std::printf("AU_BROWSER_FILE_DROP_DEBUG entered=%lu\n", static_cast<unsigned long>(entered));
  if (entered == NSDragOperationNone) { [board releaseGlobally]; return false; }
  for (int step = 1; step <= 6; ++step) {
    info.location = NSMakePoint(x * scale + 40 * (6 - step) / 6.0, h - y_top * scale - 30 * (6 - step) / 6.0);
    [target draggingUpdated:info];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1.0 / 60.0]];
  }
  const BOOL dropped = [target prepareForDragOperation:info] && [target performDragOperation:info];
  std::printf("AU_BROWSER_FILE_DROP_DEBUG performed=%d\n", dropped ? 1 : 0);
  [board releaseGlobally];
  return dropped;
}

// Files dragged over the editor and away again, without a drop: entered, updated, exited.
bool hover_files_and_leave(NSWindow* window, NSView* editor, const std::vector<std::string>& files, CGFloat x, CGFloat y_top) {
  NSView* target = find_drop_view(editor);
  if (!target) return false;
  NSPasteboard* board = [NSPasteboard pasteboardWithUniqueName];
  NSMutableArray* urls = [NSMutableArray array];
  for (const auto& f : files) [urls addObject:[NSURL fileURLWithPath:[NSString stringWithUTF8String:f.c_str()]]];
  [board clearContents];
  if (![board writeObjects:urls]) return false;
  const CGFloat scale = authored_scale(window);
  ProbeDraggingInfo* info = [[[ProbeDraggingInfo alloc] init] autorelease];
  info.board = board;
  info.location = NSMakePoint(x * scale, window.contentView.bounds.size.height - y_top * scale);
  const bool entered = [target draggingEntered:info] != NSDragOperationNone;
  [target draggingUpdated:info];
  [target draggingExited:info];
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.2]];
  [board releaseGlobally];
  return entered;
}

// A drag as AppKit delivers it: press, dragged moves with the run loop turning between them, release,
// from and to authored document coordinates, with modifier keys held throughout.
bool mouse_drag_with(NSWindow* window, CGFloat x0, CGFloat y0_top, CGFloat x1, CGFloat y1_top, NSEventModifierFlags flags) {
  if (!window) return false;
  const CGFloat scale = authored_scale(window);
  const CGFloat h = window.contentView.bounds.size.height;
  const auto at = [&](CGFloat x, CGFloat y) { return NSMakePoint(x * scale, h - y * scale); };
  const auto event = [&](NSEventType type, NSPoint p, float pressure) {
    return [NSEvent mouseEventWithType:type location:p modifierFlags:flags timestamp:next_synthetic_timestamp()
        windowNumber:window.windowNumber context:nil eventNumber:next_synthetic_event_number() clickCount:1 pressure:pressure];
  };
  NSEvent* down = event(NSEventTypeLeftMouseDown, at(x0, y0_top), 1.0f);
  if (!down) return false;
  [window sendEvent:down];
  constexpr int kSteps = 12;
  for (int step = 1; step <= kSteps; ++step) {
    NSEvent* drag = event(NSEventTypeLeftMouseDragged, at(x0 + (x1 - x0) * step / kSteps, y0_top + (y1_top - y0_top) * step / kSteps), 1.0f);
    if (!drag) return false;
    [window sendEvent:drag];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1.0 / 60.0]];
  }
  NSEvent* up = event(NSEventTypeLeftMouseUp, at(x1, y1_top), 0.0f);
  if (!up) return false;
  [window sendEvent:up];
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
  return true;
}

// One click as some event sources deliver it to the window: the same
// mouse-down twice and then the same mouse-up twice, each copy carrying the
// identical timestamp and event number. cmux-cua's CGEvent delivery does this
// for every click (observed in a plain AppKit window and in REAPER). AppKit
// controls and framework buttons act once on such a click; the editor must too.
bool mouse_click_duplicated(NSWindow* window, CGFloat x, CGFloat y_top) {
  if (!window) return false;
  const CGFloat scale = authored_scale(window);
  const NSPoint p = NSMakePoint(x * scale, window.contentView.bounds.size.height - y_top * scale);
  const auto down_time = next_synthetic_timestamp();
  const auto down_number = next_synthetic_event_number();
  NSEvent* down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:p modifierFlags:0 timestamp:down_time windowNumber:window.windowNumber
      context:nil eventNumber:down_number clickCount:1 pressure:1.0];
  const auto up_time = next_synthetic_timestamp();
  const auto up_number = next_synthetic_event_number();
  NSEvent* up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:p modifierFlags:0 timestamp:up_time windowNumber:window.windowNumber
      context:nil eventNumber:up_number clickCount:1 pressure:0.0];
  if (!down || !up) return false;
  [window sendEvent:down];
  [window sendEvent:down];
  [window sendEvent:up];
  [window sendEvent:up];
  return true;
}

// A click as AppKit delivers it, with modifier keys held or with the right button
// (a context click), at authored document coordinates.
bool mouse_click_with(NSWindow* window, CGFloat x, CGFloat y_top, NSEventModifierFlags flags, bool right) {
  if (!window) return false;
  const CGFloat scale = authored_scale(window);
  const NSPoint p = NSMakePoint(x * scale, window.contentView.bounds.size.height - y_top * scale);
  NSEvent* down = [NSEvent mouseEventWithType:right ? NSEventTypeRightMouseDown : NSEventTypeLeftMouseDown
      location:p modifierFlags:flags timestamp:next_synthetic_timestamp()
      windowNumber:window.windowNumber context:nil
      eventNumber:next_synthetic_event_number() clickCount:1 pressure:1.0];
  NSEvent* up = [NSEvent mouseEventWithType:right ? NSEventTypeRightMouseUp : NSEventTypeLeftMouseUp
      location:p modifierFlags:flags timestamp:next_synthetic_timestamp()
      windowNumber:window.windowNumber context:nil
      eventNumber:next_synthetic_event_number() clickCount:1 pressure:0.0];
  if (!down || !up) return false;
  [window sendEvent:down];
  [window sendEvent:up];
  return true;
}

bool drag_main_knob(NSWindow* window, CGFloat source_x, CGFloat source_y, bool decrease) {
  if (!window) return false;
  // Source RML page_1_main is offset (60,60); knobs are 113dp square.
  const CGFloat scale = authored_scale(window);
  const CGFloat x0 = (60.0 + source_x + 56.5) * scale;
  const CGFloat y0 = window.contentView.bounds.size.height -
                     (60.0 + source_y + 56.5) * scale;
  const CGFloat travel = (decrease ? -120.0 : 120.0) * scale;
  NSEvent* down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:NSMakePoint(x0, y0) modifierFlags:0 timestamp:next_synthetic_timestamp()
      windowNumber:window.windowNumber context:nil
      eventNumber:next_synthetic_event_number() clickCount:1 pressure:1.0];
  if (!down) return false;
  [window sendEvent:down];
  for (int step = 1; step <= 24; ++step) {
    NSEvent* drag = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDragged
        location:NSMakePoint(x0 + travel * step / 24.0, y0) modifierFlags:0
        timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil
        eventNumber:next_synthetic_event_number() clickCount:1 pressure:1.0];
    if (!drag) return false;
    [window sendEvent:drag];
    [[NSRunLoop currentRunLoop] runUntilDate:
        [NSDate dateWithTimeIntervalSinceNow:1.0 / 120.0]];
  }
  NSEvent* up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:NSMakePoint(x0 + travel, y0) modifierFlags:0 timestamp:next_synthetic_timestamp()
      windowNumber:window.windowNumber context:nil
      eventNumber:next_synthetic_event_number() clickCount:1 pressure:0.0];
  if (!up) return false;
  [window sendEvent:up];
  return true;
}

// Drag a horizontal range control across its authored track in document
// coordinates (page offsets already applied). After every drag event the
// parameter is read back from the AU so the caller can prove the thumb moved
// monotonically, not merely that the final value differs.
bool drag_range_track(NSWindow* window, AudioUnit unit, AudioUnitParameterID id,
                      CGFloat left, CGFloat top, CGFloat width, CGFloat height,
                      bool increase, std::vector<Float32>& samples) {
  if (!window) return false;
  const CGFloat scale = authored_scale(window);
  // Press inside the track, clear of neighbours authored above it (ArpEnabled's
  // LED overlaps the last 7dp of the LFO2 Sync track and correctly wins that
  // hit), then overshoot the far edge so the value clamps at the extreme.
  const CGFloat start = increase ? left + 8.0 : left + width - 12.0;
  const CGFloat end = increase ? left + width + 10.0 : left - 10.0;
  const CGFloat y = window.contentView.bounds.size.height -
                    (top + height * 0.5) * scale;
  constexpr int kSteps = 16;
  NSEvent* down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:NSMakePoint(start * scale, y) modifierFlags:0
      timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber
      context:nil eventNumber:next_synthetic_event_number() clickCount:1 pressure:1.0];
  if (!down) return false;
  [window sendEvent:down];
  for (int step = 1; step <= kSteps; ++step) {
    const CGFloat x = start + (end - start) * step / kSteps;
    NSEvent* drag = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDragged
        location:NSMakePoint(x * scale, y) modifierFlags:0
        timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber
        context:nil eventNumber:next_synthetic_event_number() clickCount:1 pressure:1.0];
    if (!drag) return false;
    [window sendEvent:drag];
    [[NSRunLoop currentRunLoop] runUntilDate:
        [NSDate dateWithTimeIntervalSinceNow:1.0 / 120.0]];
    Float32 value = 0.0f;
    if (AudioUnitGetParameter(unit, id, kAudioUnitScope_Global, 0, &value) != noErr)
      return false;
    samples.push_back(value);
  }
  NSEvent* up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:NSMakePoint(end * scale, y) modifierFlags:0
      timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber
      context:nil eventNumber:next_synthetic_event_number() clickCount:1 pressure:0.0];
  if (!up) return false;
  [window sendEvent:up];
  return true;
}

bool monotonic_samples(const std::vector<Float32>& samples, bool increase) {
  for (std::size_t i = 1; i < samples.size(); ++i) {
    if (increase ? samples[i] < samples[i - 1] : samples[i] > samples[i - 1])
      return false;
  }
  return !samples.empty() && samples.front() != samples.back();
}

bool drag_footer_knob(NSWindow* window, CGFloat design_x) {
  if (!window) return false;
  const CGFloat scale = authored_scale(window);
  const CGFloat x = design_x * scale;
  const CGFloat y0 = window.contentView.bounds.size.height - 1016.0 * scale;
  const CGFloat travel = 180.0 * scale;
  NSEvent* down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
      location:NSMakePoint(x, y0) modifierFlags:0 timestamp:next_synthetic_timestamp()
      windowNumber:window.windowNumber context:nil
      eventNumber:next_synthetic_event_number() clickCount:1 pressure:1.0];
  if (!down) return false;
  [window sendEvent:down];
  for (int step = 1; step <= 24; ++step) {
    NSEvent* drag = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDragged
        location:NSMakePoint(x, y0 + travel * step / 24.0) modifierFlags:0
        timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil
        eventNumber:next_synthetic_event_number() clickCount:1 pressure:1.0];
    if (!drag) return false;
    [window sendEvent:drag];
    [[NSRunLoop currentRunLoop] runUntilDate:
        [NSDate dateWithTimeIntervalSinceNow:1.0 / 120.0]];
  }
  NSEvent* up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp
      location:NSMakePoint(x, y0 + travel) modifierFlags:0 timestamp:next_synthetic_timestamp()
      windowNumber:window.windowNumber context:nil
      eventNumber:next_synthetic_event_number() clickCount:1 pressure:0.0];
  if (!up) return false;
  [window sendEvent:up];
  return true;
}

// The patch-manager browser (production RmlUi build). Its rows come from the
// patch database, so the probe reads what the browser shows from the plug-in's
// probe snapshot (PULP_GUI_PROBE_PM/dom.json: tree nodes, list rows with their
// border boxes in document coordinates, the info model, and whether the device
// holds the patch the browser selected) and clicks those boxes in this window.
namespace pm_probe {
std::string g_dir;
bool g_active = false;  // the plug-in published a snapshot: its browser is the patch manager

// Before any instance exists: a scratch database (never the user's, which the
// original plug-in shares), the snapshot folder, and the preset folder as a
// data source of that database.
bool setup() {
  std::string scratch;
  const auto make_scratch = [&] {
    if (!scratch.empty()) return true;
    char templ[] = "/tmp/nodal-au-browser-probe-XXXXXX";
    if (!mkdtemp(templ)) return false;
    scratch = templ;
    return true;
  };
  if (!std::getenv("TUS_DATA_FOLDER")) {
    if (!make_scratch()) return false;
    setenv("TUS_DATA_FOLDER", (scratch + "/user/").c_str(), 1);
    if (!std::getenv("PULP_NODAL_PM_CONFIG_PATH"))
      setenv("PULP_NODAL_PM_CONFIG_PATH", (scratch + "/patchmanager-ui.v1").c_str(), 1);
  }
  if (const auto* dir = std::getenv("PULP_GUI_PROBE_PM"); dir && *dir) {
    g_dir = dir;
  } else {
    if (!make_scratch()) return false;
    g_dir = scratch + "/probe";
    setenv("PULP_GUI_PROBE_PM", g_dir.c_str(), 1);
  }
  std::error_code ec;
  std::filesystem::create_directories(g_dir, ec);
  std::filesystem::remove(std::filesystem::path(g_dir) / "dom.json", ec);
  std::ofstream(std::filesystem::path(g_dir) / "commands", std::ios::trunc);
#if defined(NODAL_PM_REGISTER)
  if (const auto* presets = std::getenv("PULP_NODAL_PRESET_DIR"); presets && *presets &&
      std::filesystem::is_directory(presets, ec)) {
    std::optional<uint32_t> midi_bank;
    if (const auto* bank = std::getenv("PULP_AU_PM_MIDI_BANK"); bank && *bank)
      midi_bank = static_cast<uint32_t>(std::strtoul(bank, nullptr, 10));
    const auto r = pulp_importer_native_nodal::nodal_pm_register_folder(
        pulp_importer_native_nodal::nodal_pm_data_folder(), presets, midi_bank);
    std::printf("AU_BROWSER_PM_REGISTER ok=%d added=%d patches=%zu\n", r.ok, r.added, r.patches);
    if (!r.ok) return false;
  }
#endif
  return true;
}

NSDictionary* dom() {
  NSData* data = [NSData dataWithContentsOfFile:
      [NSString stringWithUTF8String:(g_dir + "/dom.json").c_str()]];
  if (!data) return nil;
  id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  return [parsed isKindOfClass:[NSDictionary class]] ? parsed : nil;
}

template <typename Pred>
NSDictionary* wait(Pred&& pred, double seconds) {
  const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::milliseconds(static_cast<int>(seconds * 1000));
  while (std::chrono::steady_clock::now() < deadline) {
    if (NSDictionary* d = dom(); d && pred(d)) return d;
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
  }
  return nil;
}

// A command for the editor's probe (one line of its commands file); waits until the probe has run it.
int g_commands = 0;
NSDictionary* command(const std::string& line) {
  std::ofstream(std::filesystem::path(g_dir) / "commands", std::ios::app) << line << "\n";
  const int done = ++g_commands;
  return wait([&](NSDictionary* s) { return [s[@"commands_done"] intValue] >= done; }, 5.0);
}

// The border box of the element with this id, in document coordinates (the probe's boxes command).
bool element_box(const std::string& id, double box[4]) {
  NSDictionary* d = command("boxes #" + id);
  NSArray* boxes = d ? ((NSDictionary*)d[@"boxes"])[@"boxes"] : nil;
  if (![boxes isKindOfClass:[NSArray class]] || boxes.count == 0) return false;
  NSArray* b = boxes[0];
  for (int i = 0; i < 4; ++i) box[i] = [b[i] doubleValue];
  return box[2] > 0 && box[3] > 0;
}

// Waits until the browser stops changing (its snapshot is rewritten only on a change): the database
// restores each part's patch after it loads, which selects it in the trees and the list a moment later,
// and a pointer gesture made during that moves under the pointer. True once settled.
bool settle(double seconds = 10.0) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000));
  NSData* last = nil;
  int same = 0;
  while (std::chrono::steady_clock::now() < deadline) {
    NSData* now = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:(g_dir + "/dom.json").c_str()]];
    same = (now && last && [now isEqualToData:last]) ? same + 1 : 0;
    last = now;
    if (same >= 3) return true;
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
  }
  return false;
}

// Is the browser the patch manager? Its snapshot appears once the editor is up.
bool detect() {
  g_active = wait([](NSDictionary*) { return true; }, 3.0) != nil;
  return g_active;
}

bool has_box(NSDictionary* node) {
  NSArray* box = node[@"box"];
  return box.count == 4 && [box[2] doubleValue] > 0 && [box[3] doubleValue] > 0;
}

bool click_node(NSWindow* window, NSDictionary* node) {
  NSArray* box = node[@"box"];
  return has_box(node) &&
         mouse_click(window, [box[0] doubleValue] + [box[2] doubleValue] * 0.5,
                     [box[1] doubleValue] + [box[3] doubleValue] * 0.5);
}

std::string text(NSDictionary* node) {
  NSString* t = node[@"text"];
  return t ? std::string(t.UTF8String) : std::string();
}

std::string model(NSDictionary* d, NSString* field) {
  NSString* v = d[@"model"][field];
  return v ? std::string(v.UTF8String) : std::string();
}

// The entries of the open menu `menu` (0 is the first; a submenu follows it).
std::vector<std::string> menu_texts(NSUInteger menu) {
  std::vector<std::string> texts;
  NSDictionary* d = dom();
  NSArray* menus = d[@"menus"];
  if (menus.count > menu)
    for (NSDictionary* item in (NSArray*)menus[menu]) texts.push_back(text(item));
  return texts;
}

NSUInteger open_menu_count() { return [(NSArray*)dom()[@"menus"] count]; }

bool wait_menu(NSUInteger menu, const char* label) {
  return wait([&](NSDictionary* d) {
    NSArray* menus = d[@"menus"];
    if (menus.count <= menu) return false;
    for (NSDictionary* item in (NSArray*)menus[menu])
      if (text(item) == label && has_box(item)) return true;
    return false;
  }, 3.0) != nil;
}

bool click_menu_item(NSWindow* window, NSUInteger menu, const std::string& label) {
  NSArray* menus = dom()[@"menus"];
  if (menus.count <= menu) return false;
  for (NSDictionary* item in (NSArray*)menus[menu])
    if (text(item) == label) return click_node(window, item);
  return false;
}

// The first entry of the menu that starts with `prefix`, or empty.
std::string menu_entry_with_prefix(NSUInteger menu, const std::string& prefix) {
  for (const auto& entry : menu_texts(menu))
    if (entry.rfind(prefix, 0) == 0) return entry;
  return {};
}

// The data source of PULP_NODAL_PRESET_DIR in the data source tree: its node
// text ends with the folder name and the patch count.
bool select_source(NSWindow* window) {
  const char* presets = std::getenv("PULP_NODAL_PRESET_DIR");
  if (!presets || !*presets) {
    std::fprintf(stderr, "AU_BROWSER_PM no PULP_NODAL_PRESET_DIR: the database has no patches to list\n");
    return false;
  }
  const auto name = std::filesystem::path(presets).lexically_normal().filename().string();
  const auto is_source = [&](NSDictionary* node) {
    const auto t = text(node);
    const auto at = t.rfind("/" + name);
    // A source with a MIDI bank assigned carries "[Bank n]" between its name and the count.
    const auto after = at == std::string::npos ? std::string::npos : at + 1 + name.size();
    return after != std::string::npos && after < t.size() && (t[after] == '(' || t[after] == ' ') &&
           t.back() == ')';
  };
  NSDictionary* d = wait([&](NSDictionary* s) {
    if (![s[@"page_shown"] boolValue]) return false;
    for (NSDictionary* n in (NSArray*)s[@"ds"]) if (is_source(n) && has_box(n)) return true;
    return false;
  }, 20.0);
  if (!d) {
    NSDictionary* last = dom();
    for (NSDictionary* n in (NSArray*)last[@"ds"]) std::fprintf(stderr, "AU_BROWSER_PM ds node: %s\n", text(n).c_str());
    return false;
  }
  for (NSDictionary* n in (NSArray*)d[@"ds"]) {
    if (!is_source(n)) continue;
    if (!click_node(window, n)) return false;
    return wait([&](NSDictionary* s) {
      NSArray* rows = s[@"rows"];
      return rows.count > 0 && has_box(rows[0]);
    }, 10.0) != nil;
  }
  return false;
}

// Clicks list row `row` and waits until the info panel shows its patch.
// require_name: the editor shows the clicked row's name. A patch without a
// name (a bare single from a test bank) shows none; callers then confirm the
// recall from the device instead (device_holds_selection).
bool click_row(NSWindow* window, int row, std::string* clicked = nullptr, bool require_name = true) {
  NSDictionary* d = wait([&](NSDictionary* s) {
    NSArray* rows = s[@"rows"];
    return static_cast<int>(rows.count) > row && has_box(rows[row]);
  }, 10.0);
  if (!d) return false;
  NSDictionary* node = ((NSArray*)d[@"rows"])[row];
  const auto name = text(node);
  if (clicked) *clicked = name;
  if (!click_node(window, node)) return false;
  if (!require_name) return true;
  const bool named = wait([&](NSDictionary* s) { return model(s, @"patchName") == name; }, 5.0) != nil;
  if (!named) std::fprintf(stderr, "AU_BROWSER_PM row %d: clicked \"%s\", the editor shows \"%s\"\n", row, name.c_str(), model(dom(), @"patchName").c_str());
  return named;
}

// The device holds the patch the browser selected for the current part.
bool device_holds_in(NSDictionary* d) {
  NSString* selected = d[@"device"][@"selected_hash"];
  NSString* part = d[@"device"][@"part_hash"];
  if (!selected.length || !part) return false;
  return [[part componentsSeparatedByString:@" "] containsObject:selected];
}

// Waits for the editor's next snapshots: the device state reaches it at a frame.
bool device_holds_selection(double seconds = 2.0) {
  return wait([](NSDictionary* d) { return device_holds_in(d); }, seconds) != nil;
}

std::vector<std::string> row_texts() {
  std::vector<std::string> out;
  for (NSDictionary* n in (NSArray*)dom()[@"rows"]) out.push_back(text(n));
  return out;
}
}  // namespace pm_probe

bool click_browser(NSWindow* window, int row) {
  if (pm_probe::g_active) return pm_probe::click_row(window, row);
  if (uses_rml_editor()) {
    // Actual source template: page at y=105, inherited font 28dp,
    // .listentry font-size=.75em, height=1.2em and two 2px borders.
    // Use the real list row, not the native fallback browser's 44dp grid.
    constexpr CGFloat row_height = 28.0 * 0.75 * 1.2 + 4.0;
    return mouse_click(window, 1250.0, 105.0 + (row + 0.5) * row_height);
  }
  // Browser rows are the same source design coordinates used by the CLAP GUI
  // probe: page tab, then the visible User Bank list row.
  // mouse_click() owns the single source-to-host transform. Passing already
  // scaled values here applies the fit twice and moves the row above the
  // patch list on the compact 840x442 editor used by the RmlUi production target.
  const CGFloat x = 75.0 + 2128.0 * 0.48 + 20.0;
  // Keep this in authored document coordinates. The browser panel starts at
  // (75,105), and its patch list starts 100dp below that origin. The old
  // helper passed a partially fitted y coordinate, which placed every click
  // above the list on the compact AU editor and made a no-op look successful.
  const CGFloat y_from_top = 105.0 + 100.0 + static_cast<CGFloat>(row) * 44.0;
  return mouse_click(window, x, y_from_top);
}

bool click_browser_page(NSWindow* window) {
  static const bool detected = pm_probe::detect();
  (void)detected;
  if (!mouse_click(window, 1658.0 + (1.5 * 184.0), 897.0 + 33.75)) return false;
  // A production tab replaces the document at the next host paint. Deliver
  // that frame before clicking a row; back-to-back synthetic events otherwise
  // target the previous page's DOM and masquerade as a failed first recall.
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.2]];
  return true;
}

bool click_main_page(NSWindow* window) {
  return mouse_click(window, 1658.0 + (0.5 * 184.0), 897.0 + 33.75);
}

bool click_performance_page(NSWindow* window) {
  return mouse_click(window, 1658.0 + (2.5 * 184.0), 897.0 + 33.75);
}

bool select_browser_source(NSWindow* window) {
  if (pm_probe::g_active) return pm_probe::select_source(window);
  // Use the same single transform as every other gesture. The previous
  // version scaled the panel origin and then added unscaled offsets, so the
  // source tree click also missed its target at fitted sizes.
  const CGFloat x = 75.0 + 100.0;
  const CGFloat y_from_top = 105.0 + 68.0 + 2.0 * 30.0;
  return mouse_click(window, x, y_from_top);
}

Bytes class_info(AudioUnit unit) {
  CFPropertyListRef plist = nullptr;
  UInt32 size = sizeof(plist);
  if (AudioUnitGetProperty(unit, kAudioUnitProperty_ClassInfo,
                           kAudioUnitScope_Global, 0, &plist, &size) != noErr || !plist)
    return {};
  CFErrorRef error = nullptr;
  CFDataRef data = CFPropertyListCreateData(kCFAllocatorDefault, plist,
      kCFPropertyListBinaryFormat_v1_0, 0, &error);
  if (error) CFRelease(error);
  Bytes bytes;
  if (data) {
    const auto n = CFDataGetLength(data);
    bytes.assign(CFDataGetBytePtr(data), CFDataGetBytePtr(data) + n);
    CFRelease(data);
  }
  CFRelease(plist);
  return bytes;
}

Bytes class_info_device_bytes(const Bytes& plist_bytes) {
  CFDataRef plist_data = CFDataCreate(kCFAllocatorDefault, plist_bytes.data(), plist_bytes.size());
  if (!plist_data) return {};
  CFPropertyListRef plist = CFPropertyListCreateWithData(kCFAllocatorDefault, plist_data,
      kCFPropertyListImmutable, nullptr, nullptr);
  CFRelease(plist_data);
  if (!plist || CFGetTypeID(plist) != CFDictionaryGetTypeID()) {
    if (plist) CFRelease(plist);
    return {};
  }
  auto* state = static_cast<CFDataRef>(CFDictionaryGetValue(static_cast<CFDictionaryRef>(plist),
      CFSTR("pulp-state")));
  Bytes device;
  if (state && CFGetTypeID(state) == CFDataGetTypeID()) {
    const auto* bytes = CFDataGetBytePtr(state);
    const auto length = static_cast<std::size_t>(CFDataGetLength(state));
    const auto read_u32 = [&](std::size_t offset) {
      return static_cast<std::size_t>(bytes[offset]) |
             (static_cast<std::size_t>(bytes[offset + 1]) << 8) |
             (static_cast<std::size_t>(bytes[offset + 2]) << 16) |
             (static_cast<std::size_t>(bytes[offset + 3]) << 24);
    };
    if (length >= 16 && std::memcmp(bytes, "PLST", 4) == 0) {
      const auto store_size = read_u32(8), plugin_size = read_u32(12);
      const auto offset = std::size_t{16} + store_size;
      if (offset <= length && plugin_size <= length - offset)
        device.assign(bytes + offset, bytes + offset + plugin_size);
    }
  }
  CFRelease(plist);
  // PLST contains a product envelope, not necessarily raw emulator SysEx.
  // Decode once so every payload comparison and fixture uses the same bytes.
  const auto decoded = pulp_importer_native_nodal::nodal_decode_midi_state(device);
  if (decoded.error != pulp_importer_native_nodal::NodalMidiStateError::None)
    return {};
  return Bytes(decoded.dsp.begin(), decoded.dsp.end());
}

bool preset_matches_device_payload(const Bytes& sysex, const Bytes& device,
                                   unsigned part = 0) {
  // A Program stores part A's 132 bytes; a Performance stores all 708 bytes.
  // The six-byte header changes for bank/program identity, so compare payload.
  constexpr std::size_t header_size = 6;
  if ((sysex.size() != 139 && sysex.size() != 715) ||
      sysex.front() != 0xf0 || sysex.back() != 0xf7 ||
      part >= 4 || device.size() < 715) return false;
  const auto offset = header_size + (sysex.size() == 139 ? part * 132 : 0);
  return std::equal(sysex.begin() + header_size, sysex.end() - 1,
                    device.begin() + offset);
}

bool selected_program_matches_class_info(const Bytes& plist_bytes, const char* sysex_path) {
  if (!sysex_path || !*sysex_path) return true;
  std::ifstream input(sysex_path, std::ios::binary);
  const Bytes sysex{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
  const auto device = class_info_device_bytes(plist_bytes);
  const bool matched = preset_matches_device_payload(sysex, device);
  if (!matched && std::getenv("PULP_AU_BROWSER_DEBUG") && sysex.size() == 715 &&
      device.size() >= 715) {
    constexpr std::size_t header_size = 6;
    const auto payload = sysex.begin() + header_size;
    const auto target = device.begin() + header_size;
    const auto mismatch = std::mismatch(payload, sysex.end() - 1, target);
    if (mismatch.first != sysex.end() - 1)
      std::fprintf(stderr, "AU_BROWSER_DEBUG multi_payload_mismatch path=%s offset=%zu expected=%02x actual=%02x device=%zu\n",
                   sysex_path, static_cast<std::size_t>(mismatch.first - payload),
                   static_cast<unsigned>(*mismatch.first), static_cast<unsigned>(*mismatch.second), device.size());
  }
  if (!matched && std::getenv("PULP_AU_BROWSER_DEBUG") && sysex.size() == 139 &&
      device.size() >= 715) {
    constexpr std::size_t header_size = 6;
    const auto payload = sysex.begin() + header_size;
    const auto target = device.begin() + header_size;
    const auto mismatch = std::mismatch(payload, sysex.end() - 1, target);
    if (mismatch.first != sysex.end() - 1)
      std::fprintf(stderr, "AU_BROWSER_DEBUG payload_mismatch path=%s offset=%zu expected=%02x actual=%02x\n",
                   sysex_path, static_cast<std::size_t>(mismatch.first - payload),
                   static_cast<unsigned>(*mismatch.first), static_cast<unsigned>(*mismatch.second));
  }
  return matched;
}

bool selected_program_matches_class_info(const Bytes& plist_bytes,
                                         const std::vector<uint8_t>& sysex) {
  return preset_matches_device_payload(sysex, class_info_device_bytes(plist_bytes));
}

// `any_file`: every file of the folder, as the patch database reads it (it
// also lists dumps from files that are not named *.syx).
std::vector<Bytes> probe_scan_preset_dumps(const std::filesystem::path& directory,
                                           bool any_file = false) {
  std::vector<Bytes> result;
  std::vector<std::filesystem::path> paths;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(directory))
    if (entry.is_regular_file() && (any_file || entry.path().extension() == ".syx"))
      paths.push_back(entry.path());
  std::sort(paths.begin(), paths.end(), [](const auto& a, const auto& b) {
    auto left = a.generic_string(), right = b.generic_string();
    std::transform(left.begin(), left.end(), left.begin(), [](unsigned char c) { return std::tolower(c); });
    std::transform(right.begin(), right.end(), right.begin(), [](unsigned char c) { return std::tolower(c); });
    return left < right;
  });
  for (const auto& path : paths) {
    std::ifstream input(path, std::ios::binary);
    Bytes bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    for (std::size_t i = 0; i < bytes.size();) {
      auto begin = std::find(bytes.begin() + i, bytes.end(), uint8_t{0xf0});
      if (begin == bytes.end()) break;
      auto end = std::find(begin + 1, bytes.end(), uint8_t{0xf7});
      if (end == bytes.end()) break;
      result.emplace_back(begin, end + 1);
      i = static_cast<std::size_t>(end - bytes.begin()) + 1;
    }
  }
  return result;
}

// Every host-visible parameter, in listing order and source units. Query the
// AU host surface directly; a changed serialized emulator blob alone cannot
// prove that knobs and automation reflect a recalled patch.
double now_seconds_for_settle() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::vector<float> host_parameters(AudioUnit unit) {
  std::vector<float> values;
  for (const auto& spec : pulp_importer_native_nodal::kNodalHostSurface) {
    Float32 value = 0.0f;
    if (!pulp_importer_native_nodal::nodal_probe_get(unit, &spec, value)) return {};
    values.push_back(value);
  }
  return values;
}

// Index of a host parameter in host_parameters() order.
std::size_t host_parameter_index(const char* name) {
  const auto id = pulp_importer_native_nodal::nodal_probe_host_id(name);
  const auto index = pulp_importer_native_nodal::nodal_host_parameter_index(id);
  return index ? *index : pulp_importer_native_nodal::kNodalHostSurface.size();
}
void dump_bytes(const char* name, const Bytes& bytes) {
  const char* dir = std::getenv("PULP_AU_BROWSER_DUMP_DIR");
  if (!dir || !*dir || bytes.empty()) return;
  std::string path = std::string(dir) + "/" + name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

bool restore_class_info(AudioUnit unit, const Bytes& bytes) {
  if (bytes.empty()) return false;
  CFDataRef data = CFDataCreate(kCFAllocatorDefault, bytes.data(), bytes.size());
  if (!data) return false;
  CFErrorRef error = nullptr;
  CFPropertyListRef plist = CFPropertyListCreateWithData(kCFAllocatorDefault, data,
      kCFPropertyListImmutable, nullptr, &error);
  if (error) CFRelease(error);
  CFRelease(data);
  if (!plist) return false;
  const OSStatus status = AudioUnitSetProperty(unit, kAudioUnitProperty_ClassInfo,
      kAudioUnitScope_Global, 0, &plist, sizeof(plist));
  if (status != noErr) std::fprintf(stderr, "restore_class_info status=%d\n", static_cast<int>(status));
  CFRelease(plist);
  return status == noErr;
}

bool configure(AudioUnit unit) {
  constexpr UInt32 frames = 512;
  if (!ok(AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice,
      kAudioUnitScope_Global, 0, &frames, sizeof(frames)), "max_frames")) return false;
  AudioStreamBasicDescription fmt{};
  fmt.mSampleRate = 44100.0; fmt.mFormatID = kAudioFormatLinearPCM;
  fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked |
                     kAudioFormatFlagIsNonInterleaved;
  fmt.mBytesPerPacket = sizeof(float); fmt.mFramesPerPacket = 1;
  fmt.mBytesPerFrame = sizeof(float); fmt.mChannelsPerFrame = 2; fmt.mBitsPerChannel = 32;
  return ok(AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat,
      kAudioUnitScope_Output, 0, &fmt, sizeof(fmt)), "stream_format") &&
         ok(AudioUnitInitialize(unit), "initialize");
}

Float64 next_render_time(AudioUnit unit, UInt32 frames) {
  // AU adapters may return cached audio for duplicate timestamps. Keep each
  // instance monotonic across helper calls, including one-block race probes.
  static std::map<AudioUnit, Float64> times;
  auto& time = times[unit];
  const auto current = time;
  time += frames;
  return current;
}

double render_note(AudioUnit unit, unsigned channel = 0) {
  constexpr UInt32 frames = 512;
  float left[frames]{}, right[frames]{};
  struct { UInt32 count; AudioBuffer buffers[2]; } list{2, {{1, sizeof(left), left}, {1, sizeof(right), right}}};
  AudioTimeStamp ts{}; ts.mFlags = kAudioTimeStampSampleTimeValid;
  MusicDeviceMIDIEvent(unit, 0x90 | channel, 60, 100, 0);
  double energy = 0.0;
  for (int block = 0; block < 220; ++block) {
    std::fill(std::begin(left), std::end(left), 0.0f);
    std::fill(std::begin(right), std::end(right), 0.0f);
    list.buffers[0].mDataByteSize = sizeof(left); list.buffers[1].mDataByteSize = sizeof(right);
    ts.mSampleTime = next_render_time(unit, frames);
    AudioUnitRenderActionFlags flags = 0;
    if (AudioUnitRender(unit, &flags, &ts, 0, frames,
        reinterpret_cast<AudioBufferList*>(&list)) != noErr) return 0.0;
    for (UInt32 i = 0; i < frames; ++i) energy += std::abs(left[i]) + std::abs(right[i]);
    std::this_thread::sleep_for(std::chrono::milliseconds(11));
  }
  MusicDeviceMIDIEvent(unit, 0x80 | channel, 60, 0, 0);
  return energy;
}

bool pump_silent(AudioUnit unit, int blocks) {
  constexpr UInt32 frames = 512;
  float left[frames]{}, right[frames]{};
  struct { UInt32 count; AudioBuffer buffers[2]; } list{2, {{1, sizeof(left), left}, {1, sizeof(right), right}}};
  AudioTimeStamp ts{}; ts.mFlags = kAudioTimeStampSampleTimeValid;
  for (int block = 0; block < blocks; ++block) {
    std::fill(std::begin(left), std::end(left), 0.0f); std::fill(std::begin(right), std::end(right), 0.0f);
    AudioUnitRenderActionFlags flags = 0; ts.mSampleTime = next_render_time(unit, frames);
    if (!ok(AudioUnitRender(unit, &flags, &ts, 0, frames,
        reinterpret_cast<AudioBufferList*>(&list)), "silent_render")) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(11));
  }
  return true;
}
}

#include "au_store_idle_probe.hpp"
#include "au_store_recall_probe.hpp"
#include "au_editor_reopen_probe.hpp"
#include "au_vm_map_probe.hpp"

int main(int argc, char** argv) {
  if (argc < 2 || argc > 4) return fail("usage: native_nodal_au_browser_probe <AU executable> [row] [--no-click|--nav-only|--perf-only|--perf-dropdown|--knob-drag|--automation-events|--footer-browser|--footer-performance|--reported-knobs|--store-idle|--store-recall|--ab-rows|--recall-order|--part-change-readout|--browser-splitter|--editor-reopen|--editor-orphan|--vm-map|--editor-dealloc-after-dispose|--editor-dealloc-before-dispose]");
  @autoreleasepool {
    [NSApplication sharedApplication];
    if (!pm_probe::setup()) return fail("patch_manager_scratch_setup");
    void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!handle) return fail(dlerror());
    probe_capture::set_library(handle);
    const char* factory_name = std::getenv("PULP_AU_FACTORY");
    if (!factory_name || !*factory_name) factory_name = "NativeNodalProofAUFactory";
    const char* subtype_name = std::getenv("PULP_AU_SUBTYPE");
    if (!subtype_name || std::strlen(subtype_name) != 4) subtype_name = "Nnpr";
    auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(handle, factory_name));
    if (!factory) return fail("factory_missing");
    AudioComponentDescription desc{ kAudioUnitType_MusicDevice,
                                    static_cast<OSType>(subtype_name[0] << 24 |
                                                        subtype_name[1] << 16 |
                                                        subtype_name[2] << 8 |
                                                        subtype_name[3]),
                                    'PImp', 0, 0 };
    AudioComponent comp = AudioComponentRegister(&desc, CFSTR("AU Browser Probe"), 0, factory);
    if (!comp) return fail("component_register");
    AudioUnit unit = nullptr;
    if (!ok(AudioComponentInstanceNew(comp, &unit), "instance")) return 1;
    if (!configure(unit)) return 1;
    std::this_thread::sleep_for(std::chrono::seconds(2));
    // Warm both instances through identical real-time blocks before taking
    // the baseline. The emulator publishes DSP state lazily on its first
    // blocks; comparing a cold peer against a warm primary would masquerade
    // startup drift as cross-instance Browser routing.
    AudioUnit peer = nullptr;
    bool peer_unchanged = false;
    if (!ok(AudioComponentInstanceNew(comp, &peer), "peer_instance") || !configure(peer)) return 1;
    pump_silent(unit, 16);
    pump_silent(peer, 16);
    // Both devices boot and load their initial patch asynchronously; on a busy host that takes longer than 16 blocks, and a baseline
    // taken earlier reads the pre-load values, which then "change" with no gesture at all. Wait until the host parameters of both
    // instances stop moving (two equal reads in a row, with the main run loop turning, up to 30 s).
    {
      auto before_settle = std::make_pair(host_parameters(unit), host_parameters(peer));
      int stable = 0;
      const double settle_begin = now_seconds_for_settle();
      while (stable < 2 && now_seconds_for_settle() - settle_begin < 30.0) {
        // the devices move their initial patch to the host parameters on the main run loop, so it has to turn here
        for (int i = 0; i < 20; ++i) {
          pump_silent(unit, 16); pump_silent(peer, 16);
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
        auto current = std::make_pair(host_parameters(unit), host_parameters(peer));
        stable = current == before_settle ? stable + 1 : 0;
        before_settle = std::move(current);
      }
      std::printf("AU_BROWSER_SETTLE stable=%d after_s=%.2f\n", stable >= 2 ? 1 : 0, now_seconds_for_settle() - settle_begin);
    }
    Bytes before = class_info(unit);
    const auto params_before = host_parameters(unit);
    dump_bytes("primary-before.plist", before);
    Bytes peer_before = class_info(peer);
    const auto peer_params_before = host_parameters(peer);
    dump_bytes("peer-before.plist", peer_before);
    if (before.empty()) return fail("class_info_before");
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--program-change") == 0) {
      // MIDI-bank program changes with no editor, as a host sends them: bank
      // select MSB/LSB and a program change. A bank with a data source loads the
      // patch with that program number from it into the channel's part; any
      // other bank reaches the device. No editor is ever created here.
      const char* preset_dir = std::getenv("PULP_NODAL_PRESET_DIR");
      const char* bank_text = std::getenv("PULP_AU_PM_MIDI_BANK");
      if (!preset_dir || !*preset_dir || !bank_text || !*bank_text)
        return fail("program_change_requires_preset_dir_and_midi_bank");
      const auto bank = static_cast<uint32_t>(std::strtoul(bank_text, nullptr, 10));
      const auto dumps = probe_scan_preset_dumps(preset_dir, true);
      const auto single_for = [&](uint8_t program) -> const Bytes* {
        for (const auto& d : dumps)
          if (d.size() == 139 && d[5] == program) return &d;
        return nullptr;
      };
      // the main thread runs the patch manager (no editor): let it load the database
      const auto run_main = [&](double seconds) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000));
        while (std::chrono::steady_clock::now() < until) {
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
          pump_silent(unit, 1);
        }
      };
      const auto send = [&](uint8_t channel, uint32_t midi_bank, uint8_t program) {
        MusicDeviceMIDIEvent(unit, 0xb0 | channel, 0, (midi_bank >> 7) & 0x7f, 0);
        MusicDeviceMIDIEvent(unit, 0xb0 | channel, 32, midi_bank & 0x7f, 0);
        MusicDeviceMIDIEvent(unit, 0xc0 | channel, program, 0, 0);
      };
      const auto part_holds = [&](unsigned part, const Bytes* sysex) {
        return sysex && preset_matches_device_payload(*sysex, class_info_device_bytes(class_info(unit)), part);
      };
      struct Case { const char* name; uint8_t channel; uint32_t bank; uint8_t program; bool loads; };
      const Case cases[] = {
          {"part_a", 0, bank, 3, true},
          {"part_b", 1, bank, 7, true},
          {"part_a_again", 0, bank, 5, true},
          // control: a bank without a data source is the device's own program change
          {"unassigned_bank", 0, bank + 1, 2, false},
      };
      run_main(3.0);
      bool passed = true;
      for (const auto& c : cases) {
        const auto* expected = single_for(c.program);
        if (!expected) return fail("program_change_fixture_lacks_program");
        const bool before_holds = part_holds(c.channel, expected);
        send(c.channel, c.bank, c.program);
        run_main(1.0);
        const bool holds = part_holds(c.channel, expected);
        const bool ok = !before_holds && holds == c.loads;
        std::printf("AU_PROGRAM_CHANGE case=%s channel=%u bank=%u program=%u held_before=%d device_holds_file_patch=%d expected=%d ok=%d\n",
                    c.name, c.channel, c.bank, c.program, before_holds, holds, c.loads, ok);
        passed &= ok;
      }
      // part B keeps what its own program change loaded
      const bool b_kept = part_holds(1, single_for(7));
      std::printf("AU_PROGRAM_CHANGE PASS=%d editor=none part_b_kept=%d\n", passed && b_kept, b_kept);
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      dlclose(handle);
      return passed && b_kept ? 0 : 1;
    }
    const bool store_recall = (argc >= 3 && std::strcmp(argv[argc - 1], "--store-recall") == 0);
    pulp_importer_native_nodal::AuProbeBytes synthetic_program;
    if (store_recall) {
      const auto* directory = std::getenv("PULP_NODAL_PRESET_DIR");
      if (!directory || !*directory) return fail("recall_requires_preset_dir");
      if (!pulp_importer_native_nodal::au_probe_write_synthetic_recall_bank(
              std::filesystem::path(directory), class_info_device_bytes(before), 0, 91, synthetic_program))
        return fail("recall_synthetic_bank");
    }
    AudioUnitCocoaViewInfo info{}; UInt32 info_size = sizeof(info);
    if (!ok(AudioUnitGetProperty(unit, kAudioUnitProperty_CocoaUI,
        kAudioUnitScope_Global, 0, &info, &info_size), "cocoa_info")) return 1;
    NSString* class_name = (__bridge NSString*)info.mCocoaAUViewClass[0];
    Class cls = NSClassFromString(class_name);
    if (!cls) return fail("cocoa_class_missing");
    id<AUCocoaUIBase> view_factory = [[cls alloc] init];
    NSView* editor = [view_factory uiViewForAudioUnit:unit withSize:NSMakeSize(840, 442)];
    if (!editor) return fail("editor_missing");
    const bool no_click = (argc >= 3 && std::strcmp(argv[argc - 1], "--no-click") == 0);
    const bool nav_only = (argc >= 3 && std::strcmp(argv[argc - 1], "--nav-only") == 0);
    const bool perf_only = (argc >= 3 && std::strcmp(argv[argc - 1], "--perf-only") == 0);
    const bool perf_dropdown = (argc >= 3 && std::strcmp(argv[argc - 1], "--perf-dropdown") == 0);
    const bool reported_knobs = (argc >= 3 && std::strcmp(argv[argc - 1], "--reported-knobs") == 0);
    const bool knob_drag = (argc >= 3 && std::strcmp(argv[argc - 1], "--knob-drag") == 0);
    const bool automation_events = (argc >= 3 && std::strcmp(argv[argc - 1], "--automation-events") == 0);
    const bool footer_browser = (argc >= 3 && std::strcmp(argv[argc - 1], "--footer-browser") == 0);
    const bool footer_performance = (argc >= 3 && std::strcmp(argv[argc - 1], "--footer-performance") == 0);
    const bool ab_rows = (argc >= 3 && std::strcmp(argv[argc - 1], "--ab-rows") == 0);
    const bool recall_order = (argc >= 3 && std::strcmp(argv[argc - 1], "--recall-order") == 0);
    const bool part_change_readout =
        (argc >= 3 && std::strcmp(argv[argc - 1], "--part-change-readout") == 0);
    const bool browser_splitter = (argc >= 3 && std::strcmp(argv[argc - 1], "--browser-splitter") == 0);
    if (part_change_readout || browser_splitter) {
      const char* rom = std::getenv("PULP_NODAL_ROM");
      if (!rom || !*rom) {
        std::printf("%s SKIP reason=PULP_NODAL_ROM_unset\n",
                    part_change_readout ? "AU_PART_CHANGE_READOUT" : "AU_BROWSER_SPLITTER");
        return 77;
      }
    }
    const bool footer_knobs = footer_browser || footer_performance;
    const int selected_row = (argc >= 3 && argv[2][0] != '-') ?
        std::clamp(std::atoi(argv[2]), 0, 3) : 2;
    const NSRect editor_frame = [editor frame];
    if (std::getenv("PULP_AU_BROWSER_DIAG")) {
      // before the window is ordered in: does real time alone (no window, no gesture) move the parameters?
      for (int k = 0; k < 4; ++k) {
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1.0]];
        pump_silent(unit, 16);
        const auto now = host_parameters(unit); std::size_t n = 0;
        for (std::size_t i = 0; i < now.size() && i < params_before.size(); ++i) n += now[i] != params_before[i];
        std::printf("AU_BROWSER_STAGE no_window_%ds changed_params=%zu\n", k + 1, n);
      }
    }
    std::fprintf(stderr, "editor_frame=%.0fx%.0f\n", editor_frame.size.width, editor_frame.size.height);
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, editor_frame.size.width, editor_frame.size.height)
      styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    [window.contentView addSubview:editor]; [window makeKeyAndOrderFront:nil]; [window orderFront:nil];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.4]];
    auto diag_changed = [&](const char* stage) {
      if (!std::getenv("PULP_AU_BROWSER_DIAG")) return;
      const auto now = host_parameters(unit); std::size_t n = 0;
      for (std::size_t i = 0; i < now.size() && i < params_before.size(); ++i) n += now[i] != params_before[i];
      std::printf("AU_BROWSER_STAGE %s changed_params=%zu\n", stage, n);
    };
    diag_changed("editor_shown");
    std::unique_ptr<AutomationEventListener> event_listener;
    if (automation_events) {
      event_listener = std::make_unique<AutomationEventListener>(unit);
      // Subscribe to the complete host-visible AU surface up front, exactly
      // as listed by kAudioUnitProperty_ParameterList. The gesture cases
      // below intentionally remain small and coordinate-driven, but
      // registration must cover every listed parameter so a missing or
      // duplicate ID cannot hide behind a passing sample.
      std::vector<AudioUnitParameterID> ids;
      UInt32 list_size = 0;
      Boolean list_writable = false;
      if (AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0,
                                   &list_size, &list_writable) == noErr) {
        ids.resize(list_size / sizeof(AudioUnitParameterID));
        if (!ids.empty() &&
            AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0,
                                 ids.data(), &list_size) != noErr)
          ids.clear();
      }
      if (ids.size() != pulp_importer_native_nodal::kNodalHostSurface.size())
        return fail("automation_parameter_list");
      if (std::find(ids.begin(), ids.end(), AudioUnitParameterID{0}) != ids.end() ||
          !event_listener->attach(ids))
        return fail("automation_listener_attach");
      std::printf("AU_AUTOMATION_MANIFEST_ATTACHED count=%zu first=%u last=%u\n",
                  ids.size(), static_cast<unsigned>(ids.front()),
                  static_cast<unsigned>(ids.back()));
      event_listener->clear();
    }
    if (const auto* pressed = std::getenv("PULP_AU_PANIC_CAPTURE_PRESSED_PATH")) {
      if (!mouse_click(window, 2149.5, 1010.0, pressed))
        return fail("panic_pressed_capture");
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.2]];
    }
    if (!capture_window(window, std::getenv("PULP_AU_BROWSER_CAPTURE_PATH")))
      return fail("window_capture");
    if (argc >= 3 && (std::strcmp(argv[argc - 1], "--editor-dealloc-after-dispose") == 0 ||
                      std::strcmp(argv[argc - 1], "--editor-dealloc-before-dispose") == 0)) {
      const char* rom = std::getenv("PULP_NODAL_ROM");
      if (!rom || !*rom) {
        std::printf("AU_EDITOR_DEALLOC SKIP reason=PULP_NODAL_ROM_unset\n");
        return 77;
      }
      const bool dispose_first =
          std::strcmp(argv[argc - 1], "--editor-dealloc-after-dispose") == 0;
      // The first editor (autoreleased into this pool) leaves first, so the
      // probe's own view is the only one of this instance.
      [window setContentView:[[[NSView alloc] initWithFrame:[window.contentView frame]] autorelease]];
      [window close];
      const bool passed = run_editor_dealloc_probe(cls, unit, editor_frame.size, dispose_first);
      [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--editor-orphan") == 0) {
      const char* rom = std::getenv("PULP_NODAL_ROM");
      if (!rom || !*rom) {
        std::printf("AU_EDITOR_ORPHAN SKIP reason=PULP_NODAL_ROM_unset\n");
        return 77;
      }
      const bool passed = run_editor_orphan_probe(window, unit);  // disposes `unit`
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--editor-reopen") == 0) {
      const char* rom = std::getenv("PULP_NODAL_ROM");
      if (!rom || !*rom) {
        std::printf("AU_EDITOR_REOPEN SKIP reason=PULP_NODAL_ROM_unset\n");
        return 77;
      }
      const char* deadline_text = std::getenv("PULP_AU_EDITOR_REOPEN_DEADLINE_S");
      const double deadline_s = deadline_text && *deadline_text ? std::atof(deadline_text) : 3.0;
      const bool passed = run_editor_reopen_probe(window, cls, unit, peer, deadline_s);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--vm-map") == 0) {
      const char* rom = std::getenv("PULP_NODAL_ROM");
      if (!rom || !*rom) {
        std::printf("AU_VM_MAP SKIP reason=PULP_NODAL_ROM_unset\n");
        return 77;
      }
      const bool passed = run_vm_map_probe(window, unit);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--store-idle") == 0) {
      const bool passed = run_store_idle_probe(window, unit, peer);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--editor-scale") == 0) {
      // A right-click on a parameter control opens that parameter's menu and not
      // the editor scale menu; one on an empty area opens the general menu, whose
      // GUI Scale entries are chosen with clicks on the document's menu. The pick
      // persists and is the size the next editor opens at. A live resize needs a
      // host that lets the plug-in resize its editor (Logic's AU v2 container).
      // The pick is kept in the product's shared settings file (scratch TUS_DATA_FOLDER), under the
      // original's "scale" key; PULP_NODAL_EDITOR_SCALE_PATH names the old preference file, which
      // the run starts without, so nothing is migrated into the shared file.
      const char* scale_path = std::getenv("PULP_NODAL_EDITOR_SCALE_PATH");
      if (!scale_path || !*scale_path) return fail("editor_scale_needs_preference_path");
      if (!pm_probe::detect()) return fail("editor_scale_needs_document_probe");
      // the scale entry of the shared file, or empty
      const auto stored = [&]() -> std::string {
        const char* data = std::getenv("TUS_DATA_FOLDER");
        std::ifstream in(std::string(data ? data : "") + "/The Usual Suspects/NodalRed2x/config/NodalRed2x.xml");
        std::stringstream text;
        text << in.rdbuf();
        const auto all = text.str();
        const auto at = all.find("<VALUE name=\"scale\"");
        return at == std::string::npos ? std::string() : all.substr(at, all.find("/>", at) + 2 - at);
      };
      const auto settle = [] { [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.4]]; };
      using pm_probe::menu_texts;
      const auto wait_menu = [&](NSUInteger menu, const char* label) { return pm_probe::wait_menu(menu, label); };
      const auto click_item = [&](NSUInteger menu, const char* label) {
        return pm_probe::click_menu_item(window, menu, label);
      };
      const NSSize before = [editor frame].size;
      const bool absent_at_start = stored().empty();
      // A right-click on the LFO 1 level knob (page offset 60, authored 508,88, 113 square)
      // opens that parameter's menu, not the scale menu, and leaves the scale alone.
      const bool knob_clicked = mouse_click_with(window, 60.0 + 508.0 + 56.5, 60.0 + 88.0 + 56.5, 0, true);
      const bool knob_menu = wait_menu(0, "Lock region 'LFO 1'");
      const auto knob_entries = menu_texts(0);
      const bool knob_no_scale = std::find(knob_entries.begin(), knob_entries.end(), "GUI Scale") == knob_entries.end() &&
                                 stored().empty() && NSEqualSizes([editor frame].size, before);
      // a click outside dismisses it
      (void)mouse_click_with(window, 30.0, 30.0, 0, false);
      settle();
      // The master volume is not a parameter in the source (it is bound by element id), so a
      // right-click on it opens the general menu too. Its knob is at authored 74,961 (113 square).
      const bool master_clicked = mouse_click_with(window, 60.0 + 74.0 + 56.5, 60.0 + 961.0 + 56.5, 0, true);
      const bool master_menu = wait_menu(0, "GUI Scale");
      const auto master_entries = menu_texts(0);
      const bool master_is_general = master_menu && std::find(master_entries.begin(), master_entries.end(), "Lock Regions") != master_entries.end();
      (void)mouse_click_with(window, 30.0, 30.0, 0, false);
      settle();
      // A right-click on an empty area opens the general menu; GUI Scale cascades the choices.
      const bool empty_clicked = mouse_click_with(window, 30.0, 30.0, 0, true);
      const bool general_menu = wait_menu(0, "GUI Scale");
      {
        std::string text;
        for (const auto& entry : menu_texts(0)) text += (text.empty() ? "" : "|") + entry;
        std::printf("AU_EDITOR_SCALE_MENU general=%s\n", text.c_str());
      }
      const bool scale_open = click_item(0, "GUI Scale") && wait_menu(1, "150%");
      // Eleven entries, 50% to 300%, as the source lists them (400% is only a stored value).
      const auto scale_entries = menu_texts(1);
      const bool scale_list = scale_entries.size() == 11 && scale_entries.front() == "50%" &&
                              scale_entries.back() == "300%" &&
                              std::find(scale_entries.begin(), scale_entries.end(), "400%") == scale_entries.end();
      const bool picked = scale_open && click_item(1, "150%");
      settle();
      const std::string after_pick = stored();
      const NSSize resized = [editor frame].size;
      const bool persisted = after_pick == "<VALUE name=\"scale\" val=\"150.0\"/>" && !std::filesystem::exists(scale_path);
      NSView* reopened = [view_factory uiViewForAudioUnit:unit withSize:NSMakeSize(840, 442)];
      const NSSize reopened_size = reopened ? [reopened frame].size : NSZeroSize;
      std::printf("AU_EDITOR_SCALE_MENU master_event=%d master_general_menu=%d scale_entries=%zu scale_list=%d\n",
                  master_clicked, master_is_general, scale_entries.size(), scale_list);
      const bool pass = absent_at_start && knob_clicked && knob_menu && knob_no_scale && empty_clicked &&
                        master_clicked && master_is_general && scale_list &&
                        general_menu && scale_open && picked && persisted &&
                        reopened_size.width == 1706 && reopened_size.height == 897;
      std::printf("AU_EDITOR_SCALE PASS=%d absent_at_start=%d knob_event=%d knob_param_menu=%d knob_no_scale_menu=%d "
                  "empty_event=%d general_menu=%d scale_submenu=%d picked=%d persisted=%d before=%.0fx%.0f resized=%.0fx%.0f "
                  "reopened=%.0fx%.0f knob_entries=\"%s\" stored=\"%s\"\n",
                  pass, absent_at_start, knob_clicked, knob_menu, knob_no_scale, empty_clicked, general_menu, scale_open,
                  picked, persisted, before.width, before.height, resized.width, resized.height, reopened_size.width,
                  reopened_size.height,
                  knob_entries.empty() ? "<none>" : knob_entries.front().c_str(), after_pick.c_str());
      return pass ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--midi-learn") == 0) {
      // MIDI Learn as a user does it: the knob's menu, the overlays that follow, a click that
      // learns instead of turning, a controller that is then the knob's, a right click that
      // clears or cancels, and Escape. Watched on the pixels of the knob, the host parameter and
      // the file the mappings are kept in.
      if (!pm_probe::detect()) return fail("midi_learn_needs_document_probe");
      // LFO 1 level. The overlay is the strip across the top of the knob; the body below it is
      // still the knob's own.
      constexpr CGFloat knob_x = 60.0 + 508.0 + 56.5, knob_y = 60.0 + 88.0 + 17.0, knob_body_y = 60.0 + 88.0 + 70.0;
      struct Knob { const char* name; CGFloat left, top; };
      const Knob level_knob{"lfo1_level", 508.0, 88.0}, rate_knob{"lfo1_rate", 36.0, 88.0};
      const auto settle = [] { [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.4]]; };
      const auto level = [&] {
        Float32 value = -1.0f;
        (void)pulp_importer_native_nodal::nodal_probe_get(unit, "lfo1_level", value, 0);
        return static_cast<int>(std::lround(value));
      };
      const auto set_level = [&](int value) {
        (void)pulp_importer_native_nodal::nodal_probe_set(unit, "lfo1_level", static_cast<Float32>(value), 0);
      };
      const auto apply = [&] { (void)pump_silent(unit, 60); settle(); (void)pump_silent(unit, 60); };
      const auto midi = [&](uint8_t status, uint8_t d1, uint8_t d2) {
        MusicDeviceMIDIEvent(unit, status, d1, d2, 0);
        (void)pump_silent(unit, 30);
      };
      // The overlay is a translucent tint over the knob: unbound red, bound teal, listening
      // amber. The skin is red already, so the reading is the knob box's mean colour against its
      // mean without an overlay.
      struct Mean { double r, g, b; };
      const auto mean = [&](const Knob& knob) {
        double r = 0, g = 0, b = 0;
        const auto n = region_count_if(window, 60.0 + knob.left + 14.0, 60.0 + knob.top + 8.0, 85.0, 20.0,
                                       [&](int pr, int pg, int pb) { r += pr; g += pg; b += pb; return true; });
        return n ? Mean{r / n, g / n, b / n} : Mean{0, 0, 0};
      };
      const auto shot = [&](const char* name) {
        if (const char* dir = std::getenv("PULP_REGIONS_SHOT_DIR")) {
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1.0]];
          (void)capture_window(window, (std::string(dir) + "/" + name + ".png").c_str());
        }
      };
      const auto join = [](const std::vector<std::string>& entries) {
        std::string text;
        for (const auto& entry : entries) text += (text.empty() ? "" : "|") + entry;
        return text;
      };
      const auto read_default = [&]() -> std::string {
        const char* folder = std::getenv("TUS_DATA_FOLDER");
        if (!folder) return {};
        std::ifstream in(std::string(folder) + "/The Usual Suspects/NodalRed2x/config/midilearn/__default.json");
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
      };
      const auto dismiss = [&] { (void)mouse_click_with(window, 30.0, 30.0, 0, false); settle(); };
      const auto escape_key = [&] {
        unichar character = 0x1b;
        NSString* text = [NSString stringWithCharacters:&character length:1];
        for (const bool down : {true, false}) {
          NSEvent* event = [NSEvent keyEventWithType:down ? NSEventTypeKeyDown : NSEventTypeKeyUp location:NSZeroPoint
              modifierFlags:0 timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil
              characters:text charactersIgnoringModifiers:text isARepeat:NO keyCode:53];
          if (!event) return false;
          if (down) {
            if (![window performKeyEquivalent:event]) [window sendEvent:event];
          } else {
            [window sendEvent:event];
          }
        }
        settle();
        return true;
      };

      // Which overlay a box shows: the nearest of the four colours it can have, given the box's
      // mean without one. 0 none, 1 unbound, 2 bound, 3 listening.
      // How each overlay moves the mean of the strip across the top of a knob, as measured on
      // this skin with the overlays' translucent colours drawn as authored (un-premultiplied):
      // unbound raises red and lowers blue (a red tint), listening raises red and green and lowers
      // blue (amber), bound raises green and blue (teal).
      const auto distance = [](Mean x, Mean y) {
        return std::abs(x.r - y.r) + std::abs(x.g - y.g) + std::abs(x.b - y.b);
      };
      const auto kind = [&](const Knob& knob, Mean base) {
        const auto now = mean(knob);
        const Mean shift[4] = {{0, 0, 0}, {50, 1, -17}, {22, 50, 39}, {71, 48, -18}};
        int best = 0;
        double best_distance = 1e9;
        for (int k = 0; k < 4; ++k) {
          const double d = distance(Mean{now.r - base.r, now.g - base.g, now.b - base.b}, shift[k]);
          if (d < best_distance) { best_distance = d; best = k; }
        }
        std::printf("AU_MIDI_LEARN_MEAN now=%.0f/%.0f/%.0f base=%.0f/%.0f/%.0f best=%d\n", now.r, now.g, now.b, base.r,
                    base.g, base.b, best);
        return best;
      };
      const char* const names[4] = {"none", "unbound", "bound", "listening"};

      set_level(40);
      apply();
      settle();
      const auto plain_level = mean(level_knob);
      const auto plain_rate = mean(rate_knob);
      std::printf("AU_MIDI_LEARN_PLAIN level=%.0f/%.0f/%.0f\n", plain_level.r, plain_level.g, plain_level.b);

      // The knob's menu offers the mode, and no mapping to clear yet.
      bool menu_ok = false;
      std::string menu_text;
      if (mouse_click_with(window, knob_x, knob_y, 0, true) && pm_probe::wait_menu(0, "Parameter Links")) {
        const auto entries = pm_probe::menu_texts(0);
        menu_text = join(entries);
        std::printf("AU_MIDI_LEARN_MENU level0=%s\n", menu_text.c_str());
        const auto learn = std::find(entries.begin(), entries.end(), "MIDI Learn Mode");
        const auto links = std::find(entries.begin(), entries.end(), "Parameter Links");
        menu_ok = learn != entries.end() && links < learn &&
                  std::find(entries.begin(), entries.end(), "Clear MIDI Mapping") == entries.end() &&
                  std::find(entries.begin(), entries.end(), "Exit MIDI Learn Mode") == entries.end();
        if (menu_ok) menu_ok = pm_probe::click_menu_item(window, 0, "MIDI Learn Mode");
        else dismiss();
      }
      settle();
      apply();
      shot("midi-learn-unbound");
      const int k_unbound = kind(level_knob, plain_level), k_unbound_rate = kind(rate_knob, plain_rate);
      const bool unbound_ok = menu_ok && k_unbound == 1 && k_unbound_rate == 1;
      std::printf("AU_MIDI_LEARN_OVERLAY menu=%d level=%s rate=%s ok=%d\n", menu_ok, names[k_unbound],
                  names[k_unbound_rate], unbound_ok);

      // A click learns; it does not turn the knob.
      (void)mouse_click_with(window, knob_x, knob_y, 0, false);
      settle();
      apply();
      shot("midi-learn-listening");
      const int k_listening = kind(level_knob, plain_level);
      const bool listening_ok = k_listening == 3 && level() == 40 && kind(rate_knob, plain_rate) == 1;
      std::printf("AU_MIDI_LEARN_LISTENING level=%s level_value=%d ok=%d\n", names[k_listening], level(), listening_ok);
      // Below the strip the knob is still the knob's: a drag turns it.
      const bool dragged = drag_main_knob(window, level_knob.left, level_knob.top, false);
      apply();
      const bool drag_blocked = dragged && level() != 40;

      // Two values of one controller: the knob has it.
      midi(0xb0, 21, 10);
      midi(0xb0, 21, 100);
      apply();
      settle();
      apply();
      shot("midi-learn-bound");
      const int k_bound = kind(level_knob, plain_level);
      const auto file_text = read_default();
      const bool file_ok = file_text.find("\"paramName\": \"Lfo1Level\"") != std::string::npos &&
                           file_text.find("\"controller\": 21") != std::string::npos;
      const bool bound_ok = k_bound == 2 && file_ok && drag_blocked;
      std::printf("AU_MIDI_LEARN_BOUND level=%s file=%d body_turns=%d ok=%d\n", names[k_bound], file_ok,
                  drag_blocked, bound_ok);

      {
        std::string flat = file_text;
        for (auto& c : flat) if (c == '\n' || c == '\r') c = ' ';
        std::printf("AU_MIDI_LEARN_FILE %s\n", flat.c_str());
      }
      // It moves the knob.
      midi(0xb0, 21, 90);
      apply();
      const int followed = level();
      const Bytes saved_state = class_info(unit);
      const bool follow_ok = followed >= 89 && followed <= 90;
      std::printf("AU_MIDI_LEARN_FOLLOW level=%d ok=%d\n", followed, follow_ok);

      // Clear by right click on the overlay: unmapped again, in view and in the file.
      (void)mouse_click_with(window, knob_x, knob_y, 0, true);
      settle();
      apply();
      const int k_cleared = kind(level_knob, plain_level);
      const auto cleared_text = read_default();
      midi(0xb0, 21, 20);
      apply();
      const bool unmoved = level() == followed;
      const bool clear_ok = k_cleared == 1 && cleared_text.find("Lfo1Level") == std::string::npos && unmoved;
      std::printf("AU_MIDI_LEARN_CLEAR level=%s file_has_mapping=%d level_unmoved=%d ok=%d\n", names[k_cleared],
                  cleared_text.find("Lfo1Level") != std::string::npos, unmoved, clear_ok);

      // The saved state brings the mapping back: restored, the controller moves the knob again and
      // the knob shows it as mapped; cleared once more for what follows.
      const bool restored = restore_class_info(unit, saved_state);
      apply();
      settle();
      apply();
      const int k_restored = kind(level_knob, plain_level);
      midi(0xb0, 21, 60);
      apply();
      const int after_restore = level();
      const bool state_ok = restored && k_restored == 2 && after_restore >= 59 && after_restore <= 60;
      std::printf("AU_MIDI_LEARN_STATE restored=%d level=%s level_value=%d ok=%d\n", restored, names[k_restored],
                  after_restore, state_ok);
      (void)mouse_click_with(window, knob_x, knob_y, 0, true);
      settle();
      apply();

      // Cancel by right click on the listening overlay.
      (void)mouse_click_with(window, knob_x, knob_y, 0, false);
      settle();
      apply();
      const int k_listening_again = kind(level_knob, plain_level);
      (void)mouse_click_with(window, knob_x, knob_y, 0, true);
      settle();
      apply();
      const int k_cancelled = kind(level_knob, plain_level);
      const bool cancel_ok = k_listening_again == 3 && k_cancelled == 1;
      std::printf("AU_MIDI_LEARN_CANCEL listening=%s cancelled=%s ok=%d\n", names[k_listening_again],
                  names[k_cancelled], cancel_ok);

      // Escape leaves the mode: the overlays go. (Mapped again first, so the mapping stays.)
      (void)mouse_click_with(window, knob_x, knob_y, 0, false);
      midi(0xb0, 22, 10);
      midi(0xb0, 22, 100);
      apply();
      const bool escaped = escape_key();
      apply();
      const int k_left = kind(level_knob, plain_level);
      const bool escape_ok = escaped && k_left == 0;
      std::printf("AU_MIDI_LEARN_ESCAPE left=%s ok=%d\n", names[k_left], escape_ok);

      // The menu now offers Clear MIDI Mapping (the knob is mapped), and the mode again; the knob
      // turns again by hand.
      bool second_menu = false;
      if (mouse_click_with(window, knob_x, knob_y, 0, true) && pm_probe::wait_menu(0, "Parameter Links")) {
        const auto entries = pm_probe::menu_texts(0);
        std::printf("AU_MIDI_LEARN_MENU mapped level0=%s\n", join(entries).c_str());
        const auto learn = std::find(entries.begin(), entries.end(), "MIDI Learn Mode");
        const auto clear = std::find(entries.begin(), entries.end(), "Clear MIDI Mapping");
        second_menu = learn != entries.end() && clear != entries.end() && clear == learn + 1;
        if (second_menu) second_menu = pm_probe::click_menu_item(window, 0, "Clear MIDI Mapping");
        else dismiss();
      }
      settle();
      apply();
      const bool really_cleared = read_default().find("Lfo1Level") == std::string::npos;
      const bool menu_clear_ok = second_menu && really_cleared;
      std::printf("AU_MIDI_LEARN_MENU_CLEAR offered_and_cleared=%d ok=%d\n", second_menu && really_cleared, menu_clear_ok);

      const bool pass = unbound_ok && listening_ok && drag_blocked && bound_ok && follow_ok && clear_ok && unmoved &&
                        state_ok && cancel_ok && escape_ok && menu_clear_ok;
      std::printf("AU_MIDI_LEARN PASS=%d\n", pass);
      return pass ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--settings") == 0) {
      // The Settings window as a user works it, all with real events in this window: the general
      // menu's "Settings...", the category buttons, the GUI page's scale and renderer choices, the
      // advanced-options confirmation, Esc and the X button; watched on what the window shows
      // (PULP_GUI_PROBE_PM/settings.json), on the shared settings file and on the next editor's size.
      if (!pm_probe::detect()) return fail("settings_needs_document_probe");
      const auto settle = [] { [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.4]]; };
      const auto settings = []() -> NSDictionary* {
        NSData* data = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:(pm_probe::g_dir + "/settings.json").c_str()]];
        id parsed = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
        return [parsed isKindOfClass:[NSDictionary class]] ? parsed : nil;
      };
      // Waits for `pred`, then until the snapshot stops changing: a window that just opened or a page
      // just shown reports its boxes from the layout that follows, a frame later.
      const auto wait_settings = [&](auto&& pred, double seconds = 3.0) -> NSDictionary* {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000));
        while (std::chrono::steady_clock::now() < deadline) {
          if (NSDictionary* d = settings(); d && pred(d)) {
            NSData* last = nil;
            for (int same = 0; same < 3 && std::chrono::steady_clock::now() < deadline + std::chrono::seconds(2);) {
              NSData* now = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:(pm_probe::g_dir + "/settings.json").c_str()]];
              same = (now && last && [now isEqualToData:last]) ? same + 1 : 0;
              last = now;
              [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.15]];
            }
            NSDictionary* settled = settings();
            return settled && pred(settled) ? settled : nil;
          }
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
        return nil;
      };
      const auto is_open = [](NSDictionary* d) { return [d[@"open"] boolValue]; };
      const auto category = [](NSDictionary* d, NSString* name) -> NSDictionary* {
        for (NSDictionary* c in (NSArray*)d[@"categories"])
          if ([c[@"name"] isEqualToString:name]) return c;
        return nil;
      };
      const auto control = [](NSDictionary* c, NSString* control_id) -> NSDictionary* {
        for (NSDictionary* e in (NSArray*)c[@"controls"])
          if ([e[@"id"] isEqualToString:control_id]) return e;
        return nil;
      };
      const auto click_box = [&](NSArray* box) {
        return box.count == 4 && mouse_click(window, [box[0] doubleValue] + [box[2] doubleValue] * 0.5,
                                             [box[1] doubleValue] + [box[3] doubleValue] * 0.5);
      };
      const auto config_text = [] {
        const char* data = std::getenv("TUS_DATA_FOLDER");
        std::ifstream in(std::string(data ? data : "") + "/The Usual Suspects/NodalRed2x/config/NodalRed2x.xml");
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
      };
      const auto config_has = [&](const char* name, const char* value) {
        return config_text().find(std::string("<VALUE name=\"") + name + "\" val=\"" + value + "\"/>") != std::string::npos;
      };
      const auto escape_key = [&] {
        unichar character = 0x1b;
        NSString* text = [NSString stringWithCharacters:&character length:1];
        for (const bool down : {true, false}) {
          NSEvent* event = [NSEvent keyEventWithType:down ? NSEventTypeKeyDown : NSEventTypeKeyUp location:NSZeroPoint
              modifierFlags:0 timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil
              characters:text charactersIgnoringModifiers:text isARepeat:NO keyCode:53];
          if (!event) return false;
          if (down) {
            if (![window performKeyEquivalent:event]) [window sendEvent:event];
          } else {
            [window sendEvent:event];
          }
        }
        settle();
        return true;
      };
      // Opens the window from the general menu (a right-click on an empty area).
      std::string general_entries;
      const auto open_settings = [&]() -> NSDictionary* {
        if (!mouse_click_with(window, 30.0, 30.0, 0, true) || !pm_probe::wait_menu(0, "Settings...")) return nil;
        general_entries.clear();
        for (const auto& entry : pm_probe::menu_texts(0)) general_entries += (general_entries.empty() ? "" : "|") + entry;
        if (!pm_probe::click_menu_item(window, 0, "Settings...")) return nil;
        return wait_settings([&](NSDictionary* d) { return is_open(d); });
      };
      const auto select_category = [&](NSString* name) -> NSDictionary* {
        NSDictionary* d = wait_settings([&](NSDictionary* now) { return is_open(now); });
        NSDictionary* c = d ? category(d, name) : nil;
        if (!c || !click_box(c[@"button"])) return nil;
        return wait_settings([&](NSDictionary* now) { return [category(now, name)[@"selected"] boolValue]; });
      };
      const auto checked_ids = [&](NSDictionary* c, const char* prefix) {
        std::string ids;
        for (NSDictionary* e in (NSArray*)c[@"controls"]) {
          const std::string id = [e[@"id"] UTF8String];
          if (id.rfind(prefix, 0) == 0 && [e[@"checked"] boolValue]) ids += (ids.empty() ? "" : ",") + id;
        }
        return ids;
      };
      const auto gaps = [&](NSDictionary* c) {
        std::string list;
        for (NSDictionary* e in (NSArray*)c[@"controls"])
          if ([e[@"gap"] length] > 0) list += (list.empty() ? "" : ",") + std::string([e[@"id"] UTF8String]);
        return list;
      };
      // headless dialogs (as the original's MCP set_headless_dialogs): answered by command
      const auto open_dialog = [](NSDictionary* dom) -> NSDictionary* {
        for (NSDictionary* dialog in (NSArray*)dom[@"dialogs"])
          if ([dialog[@"open"] boolValue]) return dialog;
        return nil;
      };
      const auto answer_dialog = [&](bool yes) {
        NSDictionary* d = pm_probe::wait([&](NSDictionary* dom) { return open_dialog(dom) != nil; }, 3.0);
        if (!d) return std::string();
        NSDictionary* dialog = open_dialog(d);
        const std::string text = dialog[@"message"] ? [dialog[@"message"] UTF8String] : "";
        std::ofstream(pm_probe::g_dir + "/commands", std::ios::app)
            << "answer " << [dialog[@"id"] intValue] << "|" << (yes ? "yes" : "no") << "\n";
        (void)pm_probe::wait([&](NSDictionary* dom) { return open_dialog(dom) == nil; }, 3.0);
        return text;
      };

      // Clicks on the window belong to it: no host parameter of the skin underneath may move.
      const auto parameters_before = host_parameters(unit);
      // Open: the general menu ends with "Settings...", the window opens on its first category.
      NSDictionary* opened = open_settings();
      std::string names;
      for (NSDictionary* c in (NSArray*)opened[@"categories"]) names += (names.empty() ? "" : "|") + std::string([c[@"name"] UTF8String]);
      const bool menu_last = general_entries.size() >= 11 &&
                             general_entries.compare(general_entries.size() - 11, 11, "Settings...") == 0;
      const bool first_selected = opened && [category(opened, @"Skin")[@"selected"] boolValue];
      std::printf("AU_SETTINGS_OPEN open=%d menu=\"%s\" categories=\"%s\" first_selected=%d\n", opened != nil,
                  general_entries.c_str(), names.c_str(), first_selected);

      // Every page as the window shows it right after opening (for the side-by-side with the
      // original): select each category and print its controls.
      // Each page must draw at the editor's scale like the first: its heading's white text sits in
      // the band at the top of the window, right of the categories. A page drawn without the
      // document's fit transform puts it far below and right of there.
      bool pages_scaled = opened != nil;
      double entry_luma = -1, below_luma = -1;
      std::size_t check_green = 0;
      std::string unscaled;
      NSArray* root_box = opened ? (NSArray*)opened[@"root"] : nil;
      if (root_box.count == 4) {
        NSData* data = [NSJSONSerialization dataWithJSONObject:root_box options:0 error:nil];
        std::printf("AU_SETTINGS_ROOT %s\n", std::string((const char*)data.bytes, data.length).c_str());
      }
      const auto heading_white = [&] {
        if (root_box.count != 4) return std::size_t{0};
        const double x = [root_box[0] doubleValue], y = [root_box[1] doubleValue];
        const double w = [root_box[2] doubleValue], h = [root_box[3] doubleValue];
        return region_color_count(window, x + 0.25 * w, y + 0.025 * h, 0.7 * w, 0.065 * h, 255, 255, 255, 40);
      };
      if (opened) {
        for (NSDictionary* c in (NSArray*)opened[@"categories"]) {
          NSDictionary* shown_now = select_category(c[@"name"]);
          NSDictionary* page = shown_now ? category(shown_now, c[@"name"]) : nil;
          NSData* data = page ? [NSJSONSerialization dataWithJSONObject:page options:0 error:nil] : nil;
          std::printf("AU_SETTINGS_PAGE %s\n", data ? std::string((const char*)data.bytes, data.length).c_str() : "{}");
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.5]];
          const std::size_t white = heading_white();
          if (white < 50) {
            pages_scaled = false;
            unscaled += (unscaled.empty() ? "" : "|") + std::string([c[@"name"] UTF8String]);
          }
          std::printf("AU_SETTINGS_SCALED page=\"%s\" heading_white=%zu\n", [c[@"name"] UTF8String], white);
          // The original's colours: the current skin's row is lit (`#fff3` over the window), and a
          // checked box shows its mark in the template's green (`image-color: #0f8`).
          for (NSDictionary* e in (NSArray*)page[@"controls"]) {
            NSArray* box = e[@"box"];
            if (box.count != 4) continue;
            const CGFloat x = [box[0] doubleValue], y = [box[1] doubleValue], w = [box[2] doubleValue], h = [box[3] doubleValue];
            if ([e[@"id"] isEqualToString:@"entry"]) {
              // between the Type text and the Action column, and the window just below the table
              entry_luma = region_mean_luma(window, x + 0.5 * w, y + 0.3 * h, 0.1 * w, 0.4 * h);
              below_luma = region_mean_luma(window, x + 0.5 * w, y + 1.6 * h, 0.1 * w, 0.4 * h);
            }
            if ([e[@"checked"] boolValue] && ![e[@"disabled"] boolValue] && check_green == 0)
              check_green = region_color_count(window, x, y, h, h, 0, 255, 136, 90);
          }
          // PULP_SETTINGS_SHOT_DIR keeps a capture of each page for the side-by-side
          if (const char* dir = std::getenv("PULP_SETTINGS_SHOT_DIR"); dir && *dir) {
            std::string file = std::string(dir) + "/port-" + [c[@"name"] UTF8String] + ".png";
            for (auto& ch : file) if (ch == ' ' || ch == '&') ch = '_';
            (void)capture_window(window, file.c_str());
          }
        }
        (void)select_category(@"Skin");
        // the first page again, after the others (a page shown a second time must draw as the first time)
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.5]];
        const std::size_t white = heading_white();
        if (white < 50) {
          pages_scaled = false;
          unscaled += (unscaled.empty() ? "" : "|") + std::string("Skin again");
        }
        std::printf("AU_SETTINGS_SCALED page=\"Skin again\" heading_white=%zu\n", white);
        if (const char* dir = std::getenv("PULP_SETTINGS_SHOT_DIR"); dir && *dir)
          (void)capture_window(window, (std::string(dir) + "/port-Skin-again.png").c_str());
      }
      std::printf("AU_SETTINGS_PAGES_SCALED pages_scaled=%d unscaled=\"%s\"\n", pages_scaled, unscaled.c_str());
      const bool colours_ok = entry_luma >= 0 && below_luma >= 0 && entry_luma > below_luma + 20 && check_green >= 5;
      std::printf("AU_SETTINGS_COLOURS colours_ok=%d entry_luma=%.0f below_luma=%.0f check_green=%zu\n", colours_ok,
                  entry_luma, below_luma, check_green);
      // The category buttons draw as the original's dark bevelled buttons with white titles. A
      // renderer that cannot draw their box-shadow fills them white instead.
      bool buttons_dark = opened != nil;
      std::string button_white;
      for (NSDictionary* c in opened ? (NSArray*)opened[@"categories"] : @[]) {
        NSArray* b = c[@"button"];
        if (b.count != 4) { buttons_dark = false; continue; }
        const CGFloat x = [b[0] doubleValue], y = [b[1] doubleValue], w = [b[2] doubleValue], h = [b[3] doubleValue];
        const std::size_t white = region_color_count(window, x, y, w, h, 255, 255, 255, 40);
        const std::size_t all = region_color_count(window, x, y, w, h, 0, 0, 0, 255);
        if (!all || white * 4 > all) buttons_dark = false;
        button_white += (button_white.empty() ? "" : ",") + std::to_string(white) + "/" + std::to_string(all);
      }
      std::printf("AU_SETTINGS_BUTTONS buttons_dark=%d white=\"%s\"\n", buttons_dark, button_white.c_str());

      // Skin: the embedded skin, current; the rest visible and greyed as gaps.
      NSDictionary* skin = opened ? category(opened, @"Skin") : nil;
      NSDictionary* entry = skin ? control(skin, @"entry") : nil;
      const std::string skin_text = entry ? [entry[@"text"] UTF8String] : "";
      std::printf("AU_SETTINGS_SKIN entry=\"%s\" gaps=\"%s\"\n", skin_text.c_str(), skin ? gaps(skin).c_str() : "");
      const bool skin_ok = skin_text.find("n2xTrancy") != std::string::npos &&
                           skin_text.find("Embedded") != std::string::npos &&
                           ![control(skin, @"btActivate")[@"shown"] boolValue];

      // GUI: twelve scales up to 400 %, the current one checked; a click applies and stores it.
      NSDictionary* gui = select_category(@"GUI");
      NSDictionary* gui_page = gui ? category(gui, @"GUI") : nil;
      int scale_count = 0;
      for (NSDictionary* e in (NSArray*)gui_page[@"controls"])
        if ([e[@"id"] hasPrefix:@"btScale"]) ++scale_count;
      const std::string checked_before = gui_page ? checked_ids(gui_page, "btScale") : "";
      const auto pick_scale = [&](NSString* id_text, const char* stored) {
        NSDictionary* page = category(settings(), @"GUI");
        NSDictionary* c = page ? control(page, id_text) : nil;
        if (!c || !click_box(c[@"box"])) return false;
        settle();
        NSDictionary* after = wait_settings([&](NSDictionary* d) {
          return checked_ids(category(d, @"GUI"), "btScale") == std::string([id_text UTF8String]);
        });
        return after && config_has("scale", stored);
      };
      const bool scale_125 = pick_scale(@"btScale125", "125.0");
      const bool still_open = is_open(settings());
      const bool scale_400 = pick_scale(@"btScale400", "400.0");
      const bool scale_150 = pick_scale(@"btScale150", "150.0");
      std::printf("AU_SETTINGS_GUI scales=%d checked_before=%s scale125=%d open_after_scale=%d scale400=%d scale150=%d\n",
                  scale_count, checked_before.c_str(), scale_125, still_open, scale_400, scale_150);

      // Advanced options: turning them on asks first; Cancel keeps them off, OK turns them on,
      // and turning them off asks nothing.
      const auto click_advanced = [&] {
        NSDictionary* d = settings();
        return d && click_box(d[@"advanced"][@"box"]);
      };
      const bool adv_click1 = click_advanced();
      const std::string warning = answer_dialog(false);
      settle();
      const bool cancelled = ![settings()[@"advanced"][@"checked"] boolValue] && !config_has("allow_advanced_options", "1");
      const bool adv_click2 = click_advanced();
      (void)answer_dialog(true);
      const bool confirmed = wait_settings([](NSDictionary* d) { return [d[@"advanced"][@"checked"] boolValue]; }) &&
                             config_has("allow_advanced_options", "1");
      const bool adv_click3 = click_advanced();
      settle();
      const bool turned_off = ![settings()[@"advanced"][@"checked"] boolValue] && config_has("allow_advanced_options", "0") &&
                              open_dialog(pm_probe::dom()) == nil;
      std::printf("AU_SETTINGS_ADVANCED clicks=%d%d%d warning=\"%s\" cancel_keeps_off=%d ok_turns_on=%d off_without_asking=%d\n",
                  adv_click1, adv_click2, adv_click3, warning.substr(0, warning.find('\n')).c_str(), cancelled, confirmed,
                  turned_off);
      const bool advanced_ok = adv_click1 && adv_click2 && adv_click3 && cancelled && confirmed && turned_off &&
                               warning.rfind("Changing these settings may cause instability", 0) == 0;

      // MIDI and DSP & Audio: every control present; engine-backed ones greyed as gaps.
      NSDictionary* midi = select_category(@"MIDI");
      NSDictionary* midi_page = midi ? category(midi, @"MIDI") : nil;
      int cells = 0;
      for (NSDictionary* e in (NSArray*)midi_page[@"controls"])
        if ([e[@"id"] isEqualToString:@"cell"]) ++cells;
      const bool ports = [control(midi_page, @"midiInput")[@"shown"] boolValue] &&
                         [control(midi_page, @"midiOutput")[@"shown"] boolValue] &&
                         [control(midi_page, @"midiInput")[@"gap"] length] == 0;
      // The port combos show their current port ("<none>") as the original does: white text in the box.
      std::size_t port_text = 0;
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
      if (NSArray* box = control(midi_page, @"midiInput")[@"box"]; box.count == 4)
        // inside the border (light grey, not counted at this tolerance), where the text is
        port_text = region_color_count(window, [box[0] doubleValue] + 0.02 * [box[2] doubleValue],
                                       [box[1] doubleValue] + 0.2 * [box[3] doubleValue], 0.5 * [box[2] doubleValue],
                                       0.6 * [box[3] doubleValue], 255, 255, 255, 60);
      const std::string port_name = midi_page ? [control(midi_page, @"midiInput")[@"text"] UTF8String] : "";
      std::printf("AU_SETTINGS_MIDI cells=%d ports=%d port_text=%zu port_name=\"%s\" gaps=\"%s\"\n", cells, ports,
                  port_text, port_name.c_str(), midi_page ? gaps(midi_page).c_str() : "");
      NSDictionary* dsp = select_category(@"DSP & Audio");
      NSDictionary* dsp_page = dsp ? category(dsp, @"DSP & Audio") : nil;
      std::printf("AU_SETTINGS_DSP latency_checked=%s resampler_checked=%s gain=%s gaps=\"%s\"\n",
                  dsp_page ? checked_ids(dsp_page, "btLatency").c_str() : "",
                  dsp_page ? checked_ids(dsp_page, "btResampler").c_str() : "",
                  dsp_page ? [control(dsp_page, @"sliderGain")[@"value"] UTF8String] : "",
                  dsp_page ? gaps(dsp_page).c_str() : "");
      const bool midi_ok = cells == 8 * 16 && ports && port_text >= 10;

      // DSP & Audio drives the engine. Latency: a click switches it, the AU reports the new
      // latency to the host, and the original's warning about hosts follows.
      const auto au_latency = [&] {
        Float64 seconds = -1;
        UInt32 size = sizeof(seconds);
        AudioUnitGetProperty(unit, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &seconds, &size);
        return seconds;
      };
      const auto dsp_now = [&] {
        NSDictionary* d = settings();
        return d ? category(d, @"DSP & Audio") : nil;
      };
      const auto click_dsp = [&](NSString* control_id) {
        NSDictionary* page = dsp_now();
        NSDictionary* c = page ? control(page, control_id) : nil;
        const bool clicked = c && click_box(c[@"box"]);
        settle();
        return clicked;
      };
      // closes the window with Esc and opens it again on a category
      const auto reopen_on = [&](NSString* name) {
        (void)escape_key();
        (void)wait_settings([&](NSDictionary* d) { return !is_open(d); });
        (void)open_settings();
        (void)select_category(name);
      };
      const Float64 latency_before = au_latency();
      const bool latency_clicked = click_dsp(@"btLatency2");
      const std::string latency_warning = answer_dialog(true);
      settle();
      const Float64 latency_after = au_latency();
      const std::string latency_checked = dsp_now() ? checked_ids(dsp_now(), "btLatency") : "";
      // Every latency change is also the default for new instances, in the shared file.
      const bool latency_stored = config_has("latencyBlocks", "2");
      (void)click_dsp(@"btLatency1");
      (void)answer_dialog(true);
      settle();
      const Float64 latency_back = au_latency();
      const bool latency_restored = config_has("latencyBlocks", "1");
      const bool latency_ok = latency_clicked && latency_checked == "btLatency2" && latency_after > latency_before &&
                              latency_back == latency_before && latency_stored && latency_restored &&
                              latency_warning.rfind("Most hosts cannot handle if a plugin changes its latency", 0) == 0;
      std::printf("AU_SETTINGS_DSP_LATENCY clicked=%d checked=%s au_latency_s=%.6f->%.6f->%.6f warning=\"%s\" "
                  "config=%d,%d ok=%d\n",
                  latency_clicked, latency_checked.c_str(), latency_before, latency_after, latency_back,
                  latency_warning.substr(0, latency_warning.find('\n')).c_str(), latency_stored, latency_restored,
                  latency_ok);

      // Resampler: one mode checked at a time; the choice holds when the window is built again.
      const bool lofi_clicked = click_dsp(@"btResamplerLofi");
      const std::string lofi_checked = dsp_now() ? checked_ids(dsp_now(), "btResampler") : "";
      // A click is the user's choice: it is also the default for new instances.
      const bool lofi_stored = config_has("resamplerMode", "2");

      // Output gain: dragging the slider's bar sets whole dB with the label following; a double
      // click returns it to 0 dB.
      NSDictionary* gain = dsp_now() ? control(dsp_now(), @"sliderGain") : nil;
      NSArray* gain_box = gain[@"box"];
      bool gain_dragged = false;
      if (gain_box.count == 4) {
        const CGFloat x = [gain_box[0] doubleValue], y = [gain_box[1] doubleValue] + [gain_box[3] doubleValue] * 0.5;
        const CGFloat w = [gain_box[2] doubleValue];
        gain_dragged = mouse_drag_with(window, x + w * 0.5, y, x + w * (30.0 / 48.0), y, 0);
      }
      settle();
      NSDictionary* after_drag = dsp_now();
      const double gain_db = after_drag ? [control(after_drag, @"sliderGain")[@"value"] doubleValue] : -99;
      NSDictionary* after_drag_window = settings();
      const std::string gain_label = after_drag_window[@"gain_label"] ? [after_drag_window[@"gain_label"] UTF8String] : "";
      // the window built again reads both back from the engine
      reopen_on(@"DSP & Audio");
      NSDictionary* rebuilt = dsp_now();
      const std::string lofi_rebuilt = rebuilt ? checked_ids(rebuilt, "btResampler") : "";
      const double gain_rebuilt = rebuilt ? [control(rebuilt, @"sliderGain")[@"value"] doubleValue] : -99;
      NSArray* rebuilt_box = rebuilt ? (NSArray*)control(rebuilt, @"sliderGain")[@"box"] : nil;
      bool reset_clicked = false;
      if (rebuilt_box.count == 4) {
        const CGFloat x = [rebuilt_box[0] doubleValue] + [rebuilt_box[2] doubleValue] * (gain_rebuilt + 24.0) / 48.0;
        const CGFloat y = [rebuilt_box[1] doubleValue] + [rebuilt_box[3] doubleValue] * 0.5;
        reset_clicked = mouse_click_with(window, x, y, 0, false) && mouse_click_with(window, x, y, 0, false);
      }
      settle();
      const double gain_reset = dsp_now() ? [control(dsp_now(), @"sliderGain")[@"value"] doubleValue] : -99;
      (void)click_dsp(@"btResamplerHq");
      const std::string hq_back = dsp_now() ? checked_ids(dsp_now(), "btResampler") : "";
      const bool hq_stored = config_has("resamplerMode", "1");
      const bool resampler_ok = lofi_clicked && lofi_checked == "btResamplerLofi" && lofi_rebuilt == "btResamplerLofi" &&
                                hq_back == "btResamplerHq" && lofi_stored && hq_stored;
      const bool gain_ok = gain_dragged && gain_db >= 3 && gain_db <= 9 && gain_db == std::round(gain_db) &&
                           gain_label == "+" + std::to_string(static_cast<int>(gain_db)) + " dB" &&
                           gain_rebuilt == gain_db && reset_clicked && gain_reset == 0;
      std::printf("AU_SETTINGS_DSP_RESAMPLER lofi=%s rebuilt=%s back=%s config=%d,%d ok=%d\n", lofi_checked.c_str(),
                  lofi_rebuilt.c_str(), hq_back.c_str(), lofi_stored, hq_stored, resampler_ok);
      std::printf("AU_SETTINGS_DSP_GAIN dragged=%d db=%.1f label=\"%s\" rebuilt=%.1f reset=%.1f ok=%d\n", gain_dragged,
                  gain_db, gain_label.c_str(), gain_rebuilt, gain_reset, gain_ok);
      const bool dsp_ok = dsp_page && latency_ok && resampler_ok && gain_ok;

      // MIDI Learn, from the files test_au_settings.py seeds: the default mappings (CC 21 on
      // Lfo1Level, pitch bend on channel 3 to Lfo1Rate) and a preset "Alt" (CC 74, part 2).
      const auto learn_file = [](const std::string& name) -> NSDictionary* {
        const char* data = std::getenv("TUS_DATA_FOLDER");
        NSString* path = [NSString stringWithUTF8String:(std::string(data ? data : "") +
            "/The Usual Suspects/NodalRed2x/config/midilearn/" + name + ".json").c_str()];
        NSData* bytes = [NSData dataWithContentsOfFile:path];
        return bytes ? [NSJSONSerialization JSONObjectWithData:bytes options:0 error:nil] : nil;
      };
      const auto learn_rows = [&]() -> NSArray* { return settings()[@"learn_rows"]; };
      const auto row_text = [&](NSUInteger row, NSString* field) -> std::string {
        NSArray* rows = learn_rows();
        if (row >= rows.count) return "";
        id v = rows[row][field];
        if ([v isKindOfClass:[NSNumber class]]) return [v boolValue] ? "true" : "false";
        return v ? [v UTF8String] : "";
      };
      const auto nth_control = [&](NSString* control_id, int n) -> NSDictionary* {
        NSDictionary* page = category(settings(), @"MIDI Learn");
        for (NSDictionary* e in (NSArray*)page[@"controls"])
          if ([e[@"id"] isEqualToString:control_id] && n-- == 0) return e;
        return nil;
      };
      const auto click_control = [&](NSString* control_id, int n) {
        NSDictionary* c = nth_control(control_id, n);
        const bool clicked = c && click_box(c[@"box"]);
        settle();
        return clicked;
      };
      // a combo: open its popup, pick the entry by its text
      const auto choose = [&](NSString* control_id, int n, NSString* text) {
        if (!click_control(control_id, n)) return false;
        NSDictionary* open = wait_settings([](NSDictionary* d) { return [(NSArray*)d[@"popup"] count] > 0; });
        for (NSDictionary* item in (NSArray*)open[@"popup"])
          if ([item[@"text"] isEqualToString:text]) {
            const bool clicked = click_box(item[@"box"]);
            settle();
            return clicked;
          }
        return false;
      };
      const auto type_keys = [&](const std::string& text) {
        for (const char ch : text) {
          unichar c = static_cast<unichar>(ch);
          NSString* s = [NSString stringWithCharacters:&c length:1];
          for (const bool down : {true, false}) {
            NSEvent* e = [NSEvent keyEventWithType:down ? NSEventTypeKeyDown : NSEventTypeKeyUp location:NSZeroPoint
                modifierFlags:0 timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil
                characters:s charactersIgnoringModifiers:s isARepeat:NO keyCode:ch == '\r' ? 36 : 0];
            if (!e) return false;
            [window sendEvent:e];
          }
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
        settle();
        return true;
      };
      const auto preset_shown = [&]() -> std::string {
        NSDictionary* c = nth_control(@"presetList", 0);
        return c ? [c[@"text"] UTF8String] : "";
      };
      const auto apply_shown = [&] { return [nth_control(@"btPresetApply", 0)[@"shown"] boolValue]; };
      const auto mapping0 = [&](NSDictionary* f, NSString* key) { return [(NSArray*)f[@"mappings"] count] ? f[@"mappings"][0][key] : nil; };

      const bool learn_selected = select_category(@"MIDI Learn") != nil;
      const bool learn_rows_ok = [learn_rows() count] == 2 && row_text(0, @"type") == "CC" &&
          row_text(0, @"channel") == "All" && row_text(0, @"part") == "Auto" && row_text(0, @"controller") == "21" &&
          row_text(0, @"mode") == "Absolute" && row_text(0, @"parameter") == "Lfo1Level" &&
          row_text(1, @"type") == "Pitch Bend" && row_text(1, @"channel") == "3" && row_text(1, @"controller") == "-" &&
          preset_shown() == "Current" && !apply_shown();
      std::printf("AU_SETTINGS_LEARN_ROWS selected=%d rows=%lu row0=%s/%s/%s/%s/%s/%s preset=\"%s\" apply_shown=%d ok=%d\n",
                  learn_selected, (unsigned long)[learn_rows() count], row_text(0, @"type").c_str(),
                  row_text(0, @"channel").c_str(), row_text(0, @"part").c_str(), row_text(0, @"controller").c_str(),
                  row_text(0, @"mode").c_str(), row_text(0, @"parameter").c_str(), preset_shown().c_str(),
                  apply_shown(), learn_rows_ok);

      // Edits of the mappings in force: each one shows and is written to the default file.
      const bool channel_chosen = choose(@"channelCombo", 0, @"5");
      const bool mode_chosen = choose(@"modeCombo", 0, @"Relative Signed");
      const bool part_chosen = choose(@"partCombo", 0, @"2");
      const bool invert_clicked = click_control(@"cbInvert", 0);
      NSDictionary* edited = learn_file("__default");
      const bool edits_ok = channel_chosen && mode_chosen && part_chosen && invert_clicked &&
          row_text(0, @"channel") == "5" && row_text(0, @"mode") == "Relative Signed" && row_text(0, @"part") == "2" &&
          row_text(0, @"invert") == "true" && [mapping0(edited, @"channel") intValue] == 4 &&
          [mapping0(edited, @"part") intValue] == 1 && [mapping0(edited, @"mode") isEqualToString:@"Relative Signed"] &&
          [mapping0(edited, @"invert") boolValue];
      std::printf("AU_SETTINGS_LEARN_EDIT channel=%s mode=%s part=%s invert=%s file=%d/%d/%s/%d ok=%d\n",
                  row_text(0, @"channel").c_str(), row_text(0, @"mode").c_str(), row_text(0, @"part").c_str(),
                  row_text(0, @"invert").c_str(), [mapping0(edited, @"channel") intValue], [mapping0(edited, @"part") intValue],
                  mapping0(edited, @"mode") ? [mapping0(edited, @"mode") UTF8String] : "", [mapping0(edited, @"invert") boolValue], edits_ok);

      // Feedback to the host: the preset's default (one bit per MIDI source, Host = 8) and every
      // mapping's target (Host = 4); input from the host off.
      const bool feedback_before = [nth_control(@"cbFeedbackHost", 0)[@"checked"] boolValue];
      const bool input_before = [nth_control(@"cbInputHost", 0)[@"checked"] boolValue];
      const bool feedback_clicked = click_control(@"cbFeedbackHost", 0);
      const bool input_clicked = click_control(@"cbInputHost", 0);
      NSDictionary* fed = learn_file("__default");
      const bool feedback_ok = !feedback_before && feedback_clicked && [nth_control(@"cbFeedbackHost", 0)[@"checked"] boolValue] &&
          [fed[@"defaultFeedbackTargets"] intValue] == 8 && [mapping0(fed, @"feedbackTargets") intValue] == 4 &&
          input_before && input_clicked && ![nth_control(@"cbInputHost", 0)[@"checked"] boolValue];
      std::printf("AU_SETTINGS_LEARN_FEEDBACK default=%d mapping=%d input_host=%d->%d ok=%d\n",
                  [fed[@"defaultFeedbackTargets"] intValue], [mapping0(fed, @"feedbackTargets") intValue], input_before,
                  [nth_control(@"cbInputHost", 0)[@"checked"] boolValue], feedback_ok);
      (void)click_control(@"cbInputHost", 0);

      // Remove the second mapping.
      const bool removed = click_control(@"btRemove", 1) &&
          wait_settings([&](NSDictionary* d) { return [(NSArray*)d[@"learn_rows"] count] == 1; }) != nil;
      const bool remove_ok = removed && [(NSArray*)learn_file("__default")[@"mappings"] count] == 1;

      // A preset previewed and not applied is undone when the window closes.
      const bool alt_chosen = choose(@"presetList", 0, @"Alt");
      const bool previewed = alt_chosen && row_text(0, @"parameter") == "Lfo1Rate" && row_text(0, @"controller") == "74" &&
                             apply_shown();
      reopen_on(@"MIDI Learn");
      const bool undone = row_text(0, @"parameter") == "Lfo1Level" && preset_shown() == "Current";
      // Applied (after its confirmation), it stays.
      (void)choose(@"presetList", 0, @"Alt");
      (void)click_control(@"btPresetApply", 0);
      const std::string apply_question = answer_dialog(true);
      reopen_on(@"MIDI Learn");
      const bool applied = row_text(0, @"parameter") == "Lfo1Rate" && preset_shown() == "Alt" &&
                           apply_question == "Apply preset 'Alt'?\n\nThis will overwrite the current mappings.";
      std::printf("AU_SETTINGS_LEARN_PRESET removed=%d previewed=%d undone_on_close=%d applied=%d question=\"%s\"\n",
                  remove_ok, previewed, undone, applied, apply_question.substr(0, apply_question.find('\n')).c_str());

      // Create: the name editor over the preset combo; Esc cancels it (the window stays), Return
      // creates the preset from the mappings in force.
      const bool create_clicked = click_control(@"btPresetCreate", 0);
      const bool editor_shown = [settings()[@"name_editor"] boolValue];
      (void)escape_key();
      const bool esc_cancelled = ![settings()[@"name_editor"] boolValue] && is_open(settings());
      (void)click_control(@"btPresetCreate", 0);
      const bool typed = type_keys("Mine\r");
      NSDictionary* mine = learn_file("Mine");
      const bool created = create_clicked && editor_shown && esc_cancelled && typed && mine &&
                           [mine[@"name"] isEqualToString:@"Mine"] && [mapping0(mine, @"paramName") isEqualToString:@"Lfo1Rate"] &&
                           preset_shown() == "Mine";
      // Delete, after its question.
      (void)click_control(@"btPresetDelete", 0);
      const std::string delete_question = answer_dialog(true);
      settle();
      const bool deleted = learn_file("Mine") == nil && delete_question == "Delete preset 'Mine'?" && preset_shown() == "Alt";
      std::printf("AU_SETTINGS_LEARN_FILES editor=%d esc_cancelled=%d created=%d deleted=%d shown_after=\"%s\"\n",
                  editor_shown, esc_cancelled, created, deleted, preset_shown().c_str());
      // MIDI: the routing matrix drives the engine, and its presets are .mmcfg files in the
      // config folder. One cell (Note, Host to Device) toggled, saved as a preset, the
      // "Default" preset restores the defaults, the saved one brings the cell back, Delete asks.
      const auto midi_nth = [&](NSString* control_id, int n) -> NSDictionary* {
        NSDictionary* page = category(settings(), @"MIDI");
        for (NSDictionary* e in (NSArray*)page[@"controls"])
          if ([e[@"id"] isEqualToString:control_id] && n-- == 0) return e;
        return nil;
      };
      const auto midi_click = [&](NSString* control_id, int n) {
        NSDictionary* c = midi_nth(control_id, n);
        const bool clicked = c && click_box(c[@"box"]);
        settle();
        return clicked;
      };
      const auto midi_choose = [&](NSString* text) {
        if (!midi_click(@"presetList", 0)) return false;
        NSDictionary* open = wait_settings([](NSDictionary* d) { return [(NSArray*)d[@"popup"] count] > 0; });
        for (NSDictionary* item in (NSArray*)open[@"popup"])
          if ([item[@"text"] isEqualToString:text]) {
            const bool clicked = click_box(item[@"box"]);
            settle();
            return clicked;
          }
        return false;
      };
      const auto checked_cells = [&] {
        int n = 0;
        for (NSDictionary* e in (NSArray*)category(settings(), @"MIDI")[@"controls"])
          if ([e[@"id"] isEqualToString:@"cell"] && [e[@"checked"] boolValue]) ++n;
        return n;
      };
      const auto mmcfg = [](const std::string& name) {
        const char* data = std::getenv("TUS_DATA_FOLDER");
        std::ifstream in(std::string(data ? data : "") + "/The Usual Suspects/NodalRed2x/config/" + name + ".mmcfg");
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
      };
      (void)select_category(@"MIDI");
      const int default_checked = checked_cells();
      const std::string midi_preset_before = midi_nth(@"presetList", 0) ? [midi_nth(@"presetList", 0)[@"text"] UTF8String] : "";
      const int host_to_device = 2 * 4 + 0;  // Note table: row Host, column Device
      const bool cell_before = [midi_nth(@"cell", host_to_device)[@"checked"] boolValue];
      const bool cell_clicked = midi_click(@"cell", host_to_device);
      const bool cell_after = [midi_nth(@"cell", host_to_device)[@"checked"] boolValue];
      const bool panic_live = midi_nth(@"btPanicAllNotesOff", 0) && ![midi_nth(@"btPanicAllNotesOff", 0)[@"disabled"] boolValue] &&
                              ![midi_nth(@"btPanicNoteOffEveryNote", 0)[@"disabled"] boolValue];
      (void)midi_click(@"btPresetSaveAs", 0);
      const bool mmcfg_typed = type_keys("Routed\r");
      const std::string routed = mmcfg("Routed");
      const std::string midi_preset_saved = midi_nth(@"presetList", 0) ? [midi_nth(@"presetList", 0)[@"text"] UTF8String] : "";
      const bool default_chosen = midi_choose(@"Default");
      const bool cell_default = [midi_nth(@"cell", host_to_device)[@"checked"] boolValue];
      const int checked_default_again = checked_cells();
      const bool routed_chosen = midi_choose(@"Routed");
      const bool cell_routed = [midi_nth(@"cell", host_to_device)[@"checked"] boolValue];
      (void)midi_click(@"btPresetDelete", 0);
      const std::string mmcfg_question = answer_dialog(true);
      settle();
      const bool mmcfg_deleted = mmcfg("Routed").empty();
      // back to the defaults for what follows
      (void)midi_choose(@"Default");
      const bool matrix_ok = default_checked > 0 && midi_preset_before == "Default" && cell_clicked &&
          cell_after != cell_before && panic_live && mmcfg_typed && routed.find("route_") != std::string::npos &&
          midi_preset_saved == "Routed" && default_chosen && cell_default == cell_before &&
          checked_default_again == default_checked && routed_chosen && cell_routed == cell_after &&
          mmcfg_question == "Delete preset 'Routed'?" && mmcfg_deleted;
      std::printf("AU_SETTINGS_MIDI_MATRIX default_checked=%d preset=\"%s\" cell=%d->%d panic_live=%d saved_as=\"%s\" "
                  "file_routes=%d default_restores=%d routed_restores=%d deleted=%d ok=%d\n",
                  default_checked, midi_preset_before.c_str(), cell_before, cell_after, panic_live,
                  midi_preset_saved.c_str(), routed.find("route_") != std::string::npos,
                  default_chosen && cell_default == cell_before && checked_default_again == default_checked,
                  routed_chosen && cell_routed == cell_after, mmcfg_deleted, matrix_ok);

      const bool learn_ok = learn_selected && learn_rows_ok && edits_ok && feedback_ok && remove_ok && previewed && undone &&
                            applied && created && deleted && matrix_ok;

      // Every click so far landed on the window (GUI scales, the advanced option, categories).
      const auto parameters_after = host_parameters(unit);
      std::size_t moved = 0;
      for (std::size_t i = 0; i < parameters_before.size() && i < parameters_after.size(); ++i)
        if (parameters_before[i] != parameters_after[i]) ++moved;
      std::printf("AU_SETTINGS_OVERLAY parameters=%zu moved=%zu\n", parameters_before.size(), moved);
      const bool overlay_ok = !parameters_before.empty() && moved == 0;

      // Esc closes the window; so does its X button.
      const bool esc_sent = escape_key();
      const bool esc_closed = wait_settings([&](NSDictionary* d) { return !is_open(d); }) != nil;
      NSDictionary* again = open_settings();
      const bool reopened_on_first = again && [category(again, @"Skin")[@"selected"] boolValue];
      const bool x_clicked = again && click_box(again[@"close"]);
      const bool x_closed = wait_settings([&](NSDictionary* d) { return !is_open(d); }) != nil;
      std::printf("AU_SETTINGS_CLOSE esc=%d esc_closed=%d reopened_on_first=%d x=%d x_closed=%d\n", esc_sent, esc_closed,
                  reopened_on_first, x_clicked, x_closed);

      // The renderer toggle is stored and reloads the document; Settings comes back rebuilt on its
      // first category, as the original's skin reload shows it again.
      NSDictionary* third = open_settings();
      (void)select_category(@"GUI");
      NSDictionary* renderer = control(category(settings(), @"GUI"), @"btForceSoftwareRendering");
      const bool renderer_clicked = renderer && click_box(renderer[@"box"]);
      const bool renderer_stored = renderer_clicked && config_has("forceSoftwareRenderer", "1");
      const bool reloaded = wait_settings([&](NSDictionary* d) {
        return is_open(d) && [category(d, @"Skin")[@"selected"] boolValue] && ![category(d, @"GUI")[@"selected"] boolValue];
      }, 5.0) != nil;
      std::printf("AU_SETTINGS_RENDERER clicked=%d stored=%d reopened_after_reload=%d\n", renderer_clicked, renderer_stored,
                  reloaded);

      // The next editor opens at the chosen scale (150 %: 1706x897).
      NSView* next = [view_factory uiViewForAudioUnit:unit withSize:NSMakeSize(840, 442)];
      const NSSize next_size = next ? [next frame].size : NSZeroSize;
      std::string config_line = config_text();
      for (auto& c : config_line) if (c == '\r' || c == '\n') c = ' ';
      std::printf("AU_SETTINGS_PERSIST next=%.0fx%.0f config=\"%s\"\n", next_size.width, next_size.height,
                  config_line.c_str());
      const bool persist_ok = next_size.width == 1706 && next_size.height == 897;

      const bool pass = opened && menu_last && first_selected && names == "Skin|GUI|MIDI|MIDI Learn|DSP & Audio" && skin_ok &&
                        scale_count == 12 && checked_before == "btScale100" && scale_125 && still_open && scale_400 &&
                        scale_150 && advanced_ok && midi_ok && dsp_ok && esc_closed && reopened_on_first && x_closed &&
                        third && renderer_stored && reloaded && persist_ok && overlay_ok && pages_scaled && buttons_dark && colours_ok && learn_ok;
      std::printf("AU_SETTINGS PASS=%d\n", pass);
      return pass ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--regions") == 0) {
      // Locks and links as a user sets them: with right-clicks on a knob and clicks on the
      // document's menus, then watched on the host-visible parameters. A linked part moves by
      // the same step as the source; a locked region keeps its values across a patch load, and
      // the same load without the lock changes them.
      if (!pm_probe::detect()) return fail("regions_needs_document_probe");
      constexpr CGFloat knob_x = 60.0 + 508.0 + 56.5, knob_y = 60.0 + 88.0 + 56.5;  // LFO 1 level
      const auto settle = [] { [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.4]]; };
      const auto level = [&](uint8_t part) {
        Float32 value = -1.0f;
        (void)pulp_importer_native_nodal::nodal_probe_get(unit, "lfo1_level", value, part);
        return static_cast<int>(std::lround(value));
      };
      const auto set_level = [&](uint8_t part, int value) {
        (void)pulp_importer_native_nodal::nodal_probe_set(unit, "lfo1_level", static_cast<Float32>(value), part);
      };
      const auto apply = [&] { (void)pump_silent(unit, 60); settle(); (void)pump_silent(unit, 60); };
      const auto dismiss = [&] { (void)mouse_click_with(window, 30.0, 30.0, 0, false); settle(); };
      // Opens the knob's menu; `path` names the entries to click, one per open menu level.
      const auto choose = [&](const std::vector<std::string>& path) {
        if (!mouse_click_with(window, knob_x, knob_y, 0, true) || !pm_probe::wait_menu(0, path.front().c_str()))
          return false;
        for (NSUInteger level_index = 0; level_index < path.size(); ++level_index) {
          if (!pm_probe::click_menu_item(window, level_index, path[level_index])) return false;
          if (level_index + 1 < path.size() && !pm_probe::wait_menu(level_index + 1, path[level_index + 1].c_str()))
            return false;
        }
        settle();
        return true;
      };
      // Whether the knob's menu offers `label` at its first level.
      const auto offers = [&](const std::string& label) {
        if (!mouse_click_with(window, knob_x, knob_y, 0, true) || !pm_probe::wait_menu(0, "Parameter Links")) {
          dismiss();
          return false;
        }
        const auto entries = pm_probe::menu_texts(0);
        const bool found = std::find(entries.begin(), entries.end(), label) != entries.end();
        dismiss();
        return found;
      };

      // The marks a control carries, as pixels of its authored box: the lock mark is the skin's
      // lock tint, the link mark its link tint. LFO 1 level and LFO 1 rate are knobs of one
      // region, LFO 2 rate belongs to another.
      struct Knob { const char* name; CGFloat left, top; };
      const Knob level_knob{"lfo1_level", 508.0, 88.0}, rate_knob{"lfo1_rate", 36.0, 88.0},
          other_knob{"lfo2_rate", 36.0, 350.0};
      const auto marks = [&](const Knob& knob, bool lock) {
        return lock ? region_color_count(window, 60.0 + knob.left, 60.0 + knob.top, 113.0, 113.0, 225, 81, 42, 45)
                    : region_color_count(window, 60.0 + knob.left, 60.0 + knob.top, 113.0, 113.0, 99, 234, 201, 45);
      };
      constexpr std::size_t kMarkPixels = 40;
      // PULP_REGIONS_SHOT_DIR keeps a capture of the editor with the marks showing.
      const auto shot = [&](const char* name) {
        if (const char* dir = std::getenv("PULP_REGIONS_SHOT_DIR")) {
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1.0]];
          (void)capture_window(window, (std::string(dir) + "/" + name + ".png").c_str());
        }
      };

      // Links.
      set_level(0, 20);
      set_level(1, 50);
      apply();
      const int before_source = level(0), before_other = level(1), before_third = level(2);
      const auto link_before = std::array<std::size_t, 3>{marks(level_knob, false), marks(rate_knob, false), marks(other_knob, false)};
      std::string parameter_entry;
      bool linked = false;
      // The entries of each level of the knob's menu, as the parity harness compares them with the original's.
      const auto join = [](const std::vector<std::string>& entries) {
        std::string text;
        for (const auto& entry : entries) text += (text.empty() ? "" : "|") + entry;
        return text;
      };
      if (mouse_click_with(window, knob_x, knob_y, 0, true) && pm_probe::wait_menu(0, "Parameter Links")) {
        std::printf("AU_REGIONS_MENU level0=%s\n", join(pm_probe::menu_texts(0)).c_str());
        if (pm_probe::click_menu_item(window, 0, "Parameter Links") && pm_probe::wait_menu(1, "Region 'LFO 1'")) {
          std::printf("AU_REGIONS_MENU level1=%s\n", join(pm_probe::menu_texts(1)).c_str());
          parameter_entry = pm_probe::menu_entry_with_prefix(1, "Parameter '");
          linked = !parameter_entry.empty() && pm_probe::click_menu_item(window, 1, parameter_entry) &&
                   pm_probe::wait_menu(2, "Link Part 2");
          if (linked) std::printf("AU_REGIONS_MENU level2=%s\n", join(pm_probe::menu_texts(2)).c_str());
          linked = linked && pm_probe::click_menu_item(window, 2, "Link Part 2");
        }
      }
      settle();
      apply();
      // Linking gives the destination the source's value.
      const int taken = level(1);
      set_level(1, 50);
      apply();
      set_level(0, 35);
      apply();
      const int source_after = level(0), mirrored = level(1), third_after = level(2);
      // The linked control shows the link mark; a control of the same region that is not linked
      // and a control of another region do not.
      settle();
      shot("link-on");
      const auto link_on = std::array<std::size_t, 3>{marks(level_knob, false), marks(rate_knob, false), marks(other_knob, false)};
      // Unlinking stops it: the destination stays where it was.
      const int before_unlink = level(1);
      const bool unlinked = choose({"Parameter Links", parameter_entry, "Link Part 2"});
      set_level(0, 45);
      apply();
      const int after_unlink = level(1);
      settle();
      const auto link_off = std::array<std::size_t, 3>{marks(level_knob, false), marks(rate_knob, false), marks(other_knob, false)};
      const bool link_mark = link_on[0] >= link_before[0] + kMarkPixels && link_on[1] == link_before[1] &&
                             link_on[2] == link_before[2] && link_off == link_before;
      std::printf("AU_REGIONS_LINK_MARK before=%zu/%zu/%zu linked=%zu/%zu/%zu unlinked=%zu/%zu/%zu ok=%d\n",
                  link_before[0], link_before[1], link_before[2], link_on[0], link_on[1], link_on[2],
                  link_off[0], link_off[1], link_off[2], link_mark);
      std::printf("AU_REGIONS_LINK linked=%d before=%d/%d/%d taken_from_source=%d step=%d->%d mirrored=%d third_untouched=%d unlinked=%d before_unlink=%d after_unlink=%d\n",
                  linked, before_source, before_other, before_third, taken, 20, source_after, mirrored,
                  third_after == before_third, unlinked, before_unlink, after_unlink);
      const bool link_ok = linked && taken == 20 && source_after == 35 && mirrored == 65 &&
                           third_after == before_third && unlinked && after_unlink == before_unlink && link_mark;

      // Locks.
      if (!click_browser_page(window)) return fail("regions_browser_page");
      if (!pm_probe::select_source(window)) return fail("regions_browser_source");
      // row 2, then 1, then 0 below: the database may have restored the part's patch to row 0, and a
      // click on the row that is selected already changes nothing (as in the original)
      if (!pm_probe::settle() || !pm_probe::click_row(window, 2)) return fail("regions_browser_row");
      apply();
      (void)click_main_page(window);
      settle();
      set_level(0, 100);
      apply();
      settle();
      const auto lock_before = std::array<std::size_t, 3>{marks(level_knob, true), marks(rate_knob, true), marks(other_knob, true)};
      const bool locked = choose({"Lock region 'LFO 1'"}) && offers("Unlock region 'LFO 1'");
      settle();
      shot("lock-on");
      const auto lock_on = std::array<std::size_t, 3>{marks(level_knob, true), marks(rate_knob, true), marks(other_knob, true)};
      (void)click_browser_page(window);
      settle();
      std::string locked_row, free_row;
      const bool load_locked = pm_probe::click_row(window, 1, &locked_row);
      apply();
      const int kept = level(0);
      const auto wave_now = [&] {
        Float32 value = -1.0f;
        (void)pulp_importer_native_nodal::nodal_probe_get(unit, "osc1_waveform", value, 0);
        return static_cast<int>(std::lround(value));
      };
      const int locked_wave_after = wave_now();
      (void)click_main_page(window);
      settle();
      const bool unlocked = choose({"Unlock region 'LFO 1'"}) && offers("Lock region 'LFO 1'");
      settle();
      const auto lock_off = std::array<std::size_t, 3>{marks(level_knob, true), marks(rate_knob, true), marks(other_knob, true)};
      (void)click_browser_page(window);
      settle();
      const bool load_free = pm_probe::click_row(window, 0, &free_row);
      apply();
      const int released = level(0);
      const int free_wave_after = wave_now();
      std::printf("AU_REGIONS_LOCK locked=%d load=%d value_before=100 kept=%d unlocked=%d load=%d value_after=%d\n",
                  locked, load_locked, kept, unlocked, load_free, released);
      std::printf("AU_REGIONS_LOCK_ROWS locked_row=\"%s\" locked_wave=%d free_row=\"%s\" free_wave=%d\n",
                  locked_row.c_str(), locked_wave_after, free_row.c_str(), free_wave_after);
      const bool lock_mark = lock_on[0] >= lock_before[0] + kMarkPixels && lock_on[1] >= lock_before[1] + kMarkPixels &&
                             lock_on[2] == lock_before[2] && lock_off == lock_before;
      std::printf("AU_REGIONS_LOCK_MARK before=%zu/%zu/%zu locked=%zu/%zu/%zu unlocked=%zu/%zu/%zu ok=%d\n",
                  lock_before[0], lock_before[1], lock_before[2], lock_on[0], lock_on[1], lock_on[2],
                  lock_off[0], lock_off[1], lock_off[2], lock_mark);
      const bool lock_ok = locked && load_locked && kept == 100 && unlocked && load_free && released != 100 && lock_mark;
      // A program change into a part with a locked region. A host sends it as bank select and
      // program change on the part's channel. It loads through the editor's activation, which keeps
      // the locked values and takes the patch's others; the same change after unlocking loads all.
      bool program_ok = false;
      if (const char* bank_text = std::getenv("PULP_AU_PM_MIDI_BANK"); bank_text && *bank_text) {
        const auto bank = static_cast<uint32_t>(std::strtoul(bank_text, nullptr, 10));
        const auto pump_main = [&](double seconds) {
          const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000));
          while (std::chrono::steady_clock::now() < until) {
            [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
            pump_silent(unit, 1);
          }
        };
        const auto program_change = [&](uint8_t program) {
          MusicDeviceMIDIEvent(unit, 0xb0, 0, (bank >> 7) & 0x7f, 0);
          MusicDeviceMIDIEvent(unit, 0xb0, 32, bank & 0x7f, 0);
          MusicDeviceMIDIEvent(unit, 0xc0, program, 0, 0);
          pump_main(1.5);
        };
        const auto wave = [&] {
          Float32 value = -1.0f;
          (void)pulp_importer_native_nodal::nodal_probe_get(unit, "osc1_waveform", value, 0);
          return static_cast<int>(std::lround(value));
        };
        pump_main(2.0);
        (void)click_main_page(window);
        settle();
        set_level(0, 100);
        apply();
        const bool relocked = choose({"Lock region 'LFO 1'"});
        program_change(7);   // the fixture's program 7 has oscillator 1 wave 3
        const int locked_level = level(0), locked_wave = wave();
        const bool reunlocked = choose({"Unlock region 'LFO 1'"});
        set_level(0, 100);
        apply();
        program_change(5);   // program 5 has oscillator 1 wave 1
        const int free_level = level(0), free_wave = wave();
        program_ok = relocked && reunlocked && locked_level == 100 && locked_wave == 3 && free_level != 100 &&
                     free_wave == 1;
        std::printf("AU_REGIONS_PROGRAM_CHANGE relocked=%d reunlocked=%d\n", relocked, reunlocked);
        std::printf("AU_REGIONS_PROGRAM_CHANGE locked: lfo1_level=%d (kept 100) osc1_wave=%d (loaded 3)  "
                    "unlocked: lfo1_level=%d (loaded) osc1_wave=%d (loaded 1) ok=%d\n",
                    locked_level, locked_wave, free_level, free_wave, program_ok);
      } else {
        std::printf("AU_REGIONS_PROGRAM_CHANGE SKIP no PULP_AU_PM_MIDI_BANK\n");
        program_ok = true;
      }
      // Find similar Patches: the exact match of the knob's value lists the fixture's patches that have it
      // (all twelve have LFO 1 level 0), and a value none has lists none.
      const auto find_similar_count = [&](int level_value) -> int {
        (void)click_main_page(window);
        settle();
        set_level(0, level_value);
        apply();
        if (!mouse_click_with(window, knob_x, knob_y, 0, true) || !pm_probe::wait_menu(0, "Parameter Links")) return -2;
        const auto parent = pm_probe::menu_entry_with_prefix(0, "Find similar Patches for parameter ");
        if (parent.empty() || !pm_probe::click_menu_item(window, 0, parent)) return -3;
        if (!pm_probe::wait_menu(1, "-/+ 24")) return -4;
        const auto exact = pm_probe::menu_entry_with_prefix(1, "Exact Match (Value ");
        if (exact.empty() || !pm_probe::click_menu_item(window, 1, exact)) return -5;
        settle();
        settle();
        const auto status = pm_probe::model(pm_probe::dom(), @"status");
        return std::atoi(status.c_str());
      };
      const int similar_found = find_similar_count(0);
      const int similar_none = find_similar_count(60);
      const bool similar_ok = similar_found == 12 && similar_none == 0;
      std::printf("AU_REGIONS_FIND_SIMILAR exact_value_0=%d patches, exact_value_60=%d patches ok=%d\n",
                  similar_found, similar_none, similar_ok);
      program_ok = program_ok && similar_ok;
      // Copy current Patch / Replace current Patch from Clipboard, by their keys and by the general
      // menu's entries. The pasteboard is the system's: its text is kept and put back.
      NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
      // Every item and every type of it is copied (images, files, rich text), and put back as it was.
      NSMutableArray<NSPasteboardItem*>* kept_items = [NSMutableArray array];
      for (NSPasteboardItem* item in [pasteboard pasteboardItems]) {
        NSPasteboardItem* copy = [[NSPasteboardItem alloc] init];
        for (NSPasteboardType type in [item types]) {
          NSData* data = [item dataForType:type];
          if (data) [copy setData:data forType:type];
        }
        [kept_items addObject:copy];
      }
      const auto set_pasteboard = [&](const std::string& text) {
        [pasteboard clearContents];
        [pasteboard setString:[NSString stringWithUTF8String:text.c_str()] forType:NSPasteboardTypeString];
      };
      const auto pasteboard_text = [&]() -> std::string {
        NSString* text = [pasteboard stringForType:NSPasteboardTypeString];
        return text ? std::string([text UTF8String]) : std::string();
      };
      const auto command_key = [&](unichar character, unsigned short code) {
        NSString* text = [NSString stringWithCharacters:&character length:1];
        for (const bool down : {true, false}) {
          NSEvent* event = [NSEvent keyEventWithType:down ? NSEventTypeKeyDown : NSEventTypeKeyUp location:NSZeroPoint
              modifierFlags:NSEventModifierFlagCommand timestamp:next_synthetic_timestamp()
              windowNumber:window.windowNumber context:nil characters:text charactersIgnoringModifiers:text
              isARepeat:NO keyCode:code];
          if (!event) return false;
          // As NSApplication delivers a command chord: to the key equivalents first.
          if (down) {
            if (![window performKeyEquivalent:event]) [window sendEvent:event];
          } else {
            [window sendEvent:event];
          }
        }
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
        return true;
      };
      const auto wave_of = [&](uint8_t part) {
        Float32 value = -1.0f;
        (void)pulp_importer_native_nodal::nodal_probe_get(unit, "osc1_waveform", value, part);
        return static_cast<int>(std::lround(value));
      };
      const auto general_menu_has = [&](const std::string& prefix) {
        if (!mouse_click_with(window, 30.0, 30.0, 0, true) || !pm_probe::wait_menu(0, "GUI Scale")) return false;
        const auto entries = pm_probe::menu_texts(0);
        bool found = false;
        for (const auto& entry : entries) found |= entry.rfind(prefix, 0) == 0;
        dismiss();
        return found;
      };
      (void)click_main_page(window);
      settle();
      // The general menu's entries. The copy is always offered; the replace entry only while the
      // clipboard holds a patch (control: it is absent with a text that is not one).
      set_pasteboard("not a patch");
      const bool copy_offered = general_menu_has("Copy current Patch to Clipboard (Cmd+C)");
      const bool replace_hidden = !general_menu_has("Replace current Patch from Clipboard");
      (void)pulp_importer_native_nodal::nodal_probe_set(unit, "osc1_waveform", 2.0f, 0);
      apply();
      const auto open_general = [&] { return mouse_click_with(window, 30.0, 30.0, 0, true) && pm_probe::wait_menu(0, "GUI Scale"); };
      const bool menu_copied = open_general() && pm_probe::click_menu_item(window, 0, "Copy current Patch to Clipboard (Cmd+C)");
      settle();
      const std::string menu_text = pasteboard_text();
      const auto has_patch_json = [](const std::string& text) {
        return text.find("\"plugin\": \"NodalRed2x\"") != std::string::npos &&
               text.find("\"sysex\": \"f0 ") != std::string::npos && text.find("\"parameters\"") == std::string::npos;
      };
      const bool menu_json = menu_copied && has_patch_json(menu_text);
      const bool replace_offered = general_menu_has("Replace current Patch from Clipboard (Cmd+V)");
      (void)pulp_importer_native_nodal::nodal_probe_set(unit, "osc1_waveform", 0.0f, 0);
      apply();
      const bool menu_pasted = open_general() && pm_probe::click_menu_item(window, 0, "Replace current Patch from Clipboard (Cmd+V)");
      settle();
      pump_silent(unit, 120);
      apply();
      settle();
      apply();
      const int wave_menu_paste = wave_of(0);

      // The keys. The editor lends the keyboard to the host unless something in its document holds
      // focus, so the browser page's data source tree is clicked first.
      bool keys_ok = false;
      std::string copied_by_port;
      int wave_junk = -1, wave_key_paste = -1;
      bool key_json = false;
      const auto click_first_row = [&] {
        NSDictionary* d = pm_probe::wait([&](NSDictionary* state) {
          NSArray* rows = state[@"rows"];
          return rows.count > 0 && pm_probe::has_box(rows[0]);
        }, 5.0);
        if (!d) return false;
        NSArray* box = ((NSArray*)d[@"rows"])[0][@"box"];
        return mouse_click_with(window, [box[0] doubleValue] + [box[2] doubleValue] * 0.5,
                                [box[1] doubleValue] + [box[3] doubleValue] * 0.5, 0, false);
      };
      if (click_browser_page(window) && pm_probe::select_source(window) && click_first_row()) {
        settle();
        apply();
        (void)pulp_importer_native_nodal::nodal_probe_set(unit, "osc1_waveform", 3.0f, 0);
        apply();
        set_pasteboard("not a patch");
        const bool copied = command_key('c', 8);
        const std::string key_text = pasteboard_text();
        key_json = copied && has_patch_json(key_text);
        copied_by_port = key_text;
        (void)pulp_importer_native_nodal::nodal_probe_set(unit, "osc1_waveform", 1.0f, 0);
        apply();
        set_pasteboard("not a patch");
        (void)command_key('v', 9);
        apply();
        wave_junk = wave_of(0);
        set_pasteboard(key_text);
        const bool pasted = command_key('v', 9);
        pump_silent(unit, 120);
        apply();
        wave_key_paste = wave_of(0);
        keys_ok = key_json && pasted && wave_junk == 1 && wave_key_paste == 3;
      }
      const bool clipboard_ok = copy_offered && replace_hidden && menu_json && replace_offered && wave_menu_paste == 2 && keys_ok;
      std::printf("AU_REGIONS_PATCH_CLIPBOARD menu: copy_entry=%d replace_hidden_without_patch=%d json=%d replace_entry=%d "
                  "paste_restored_wave=%d | keys: json=%d junk_paste_kept_wave=%d paste_restored_wave=%d ok=%d\n",
                  copy_offered, replace_hidden, menu_json, replace_offered, wave_menu_paste, key_json, wave_junk,
                  wave_key_paste, clipboard_ok);
      // The parity harness hands over what the original copied and takes what this copied.
      if (const char* from_original = std::getenv("PULP_PARITY_PASTE_FILE")) {
        std::ifstream in(from_original);
        std::stringstream text;
        text << in.rdbuf();
        (void)pulp_importer_native_nodal::nodal_probe_set(unit, "osc1_waveform", 0.0f, 0);
        apply();
        set_pasteboard(text.str());
        (void)command_key('v', 9);
        pump_silent(unit, 120);
        apply();
        std::printf("AU_REGIONS_PASTE_FROM_ORIGINAL wave=%d\n", wave_of(0));
      }
      if (const char* to_original = std::getenv("PULP_PARITY_COPY_FILE")) std::ofstream(to_original) << copied_by_port;
      [pasteboard clearContents];
      if (kept_items.count) [pasteboard writeObjects:kept_items];
      program_ok = program_ok && clipboard_ok;
      std::printf("AU_REGIONS PASS=%d link=%d lock=%d program_change=%d\n", link_ok && lock_ok && program_ok, link_ok, lock_ok, program_ok);
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      return link_ok && lock_ok && program_ok ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--browser-modifiers") == 0) {
      // Selections and context menus as AppKit delivers them to the editor: Cmd and
      // Shift held on clicks into the list, and a right-click, which must open the
      // list's menu in the document.
      if (!click_browser_page(window) || !pm_probe::g_active) return fail("modifiers_needs_patch_manager_browser");
      // row 1: the database may have restored the part's patch to row 0, and a click on the row that is
      // selected already changes nothing (as in the original)
      if (!pm_probe::select_source(window) || !pm_probe::settle() || !pm_probe::click_row(window, 1)) return fail("modifiers_row1");
      const auto row_click = [&](int row, NSEventModifierFlags flags, bool right) {
        NSDictionary* d = pm_probe::wait([&](NSDictionary* s) {
          NSArray* rows = s[@"rows"];
          return static_cast<int>(rows.count) > row && pm_probe::has_box(rows[row]);
        }, 5.0);
        if (!d) return false;
        NSArray* box = ((NSArray*)d[@"rows"])[row][@"box"];
        return mouse_click_with(window, [box[0] doubleValue] + [box[2] doubleValue] * 0.5,
                                [box[1] doubleValue] + [box[3] doubleValue] * 0.5, flags, right);
      };
      // "<N> Patches, 1 selected" after the first click: the counts below keep its N
      std::string total = pm_probe::model(pm_probe::dom(), @"status");
      total = total.substr(0, total.find(','));
      const auto status = [&](const char* selected) {
        const std::string want = total + ", " + selected;
        return pm_probe::wait([&](NSDictionary* s) { return pm_probe::model(s, @"status") == want; }, 3.0) != nil;
      };
      const bool cmd = row_click(2, NSEventModifierFlagCommand, false) && status("2 selected");
      // the range from the last click joins the Cmd selection: {1, 2, 3, 4}, as the original
      // (slice-2 side-by-side: rows 0, Cmd 2, Shift 5 give 5 selected on both)
      const bool shift = row_click(4, NSEventModifierFlagShift, false) && status("4 selected");
      const bool plain = row_click(1, 0, false) && status("1 selected");
      // keys as AppKit delivers them to the focused editor: Down moves the list selection (and
      // activates), F2 opens the rename editor, typed characters and Return rename the patch
      const auto key = [&](unichar character, unsigned short code) {
        NSString* text = [NSString stringWithCharacters:&character length:1];
        NSEvent* down = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0
            timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil characters:text
            charactersIgnoringModifiers:text isARepeat:NO keyCode:code];
        NSEvent* up = [NSEvent keyEventWithType:NSEventTypeKeyUp location:NSZeroPoint modifierFlags:0
            timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil characters:text
            charactersIgnoringModifiers:text isARepeat:NO keyCode:code];
        if (!down || !up) return false;
        [window sendEvent:down];
        [window sendEvent:up];
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        return true;
      };
      const auto rows_now = pm_probe::row_texts();
      const std::string next_row = rows_now.size() > 2 ? rows_now[2] : std::string();
      const bool arrow = key(NSDownArrowFunctionKey, 125) && pm_probe::wait([&](NSDictionary* d) {
        return pm_probe::model(d, @"patchName") == next_row; }, 3.0) != nil;
      const auto editor_open = [](NSDictionary* d) { return d[@"editor"] && d[@"editor"] != [NSNull null]; };
      // F2: Pulp's macOS key table (SDK 8f90c5d251) has no function keys, so this reports the
      // SDK gap until it maps them; the rename editor is then opened from the list menu instead
      const bool f2 = key(NSF2FunctionKey, 120) && pm_probe::wait(editor_open, 1.5) != nil;
      bool editor = f2;
      if (!editor) {
        const auto selected = pm_probe::row_texts();
        std::size_t row = 0;
        for (; row < selected.size() && selected[row] != next_row; ++row) {}
        editor = row < selected.size() && row_click(static_cast<int>(row), 0, true) &&
                 pm_probe::wait([](NSDictionary* d) { return [((NSArray*)d[@"menus"]) count] == 1; }, 3.0) != nil;
        if (editor) {
          // the menu entry, clicked as AppKit delivers it
          NSDictionary* item = nil;
          for (NSDictionary* m in (NSArray*)((NSArray*)pm_probe::dom()[@"menus"])[0])
            if ([m[@"text"] isEqualToString:@"Rename..."]) item = m;
          NSArray* box = item[@"box"];
          editor = box.count == 4 &&
                   mouse_click_with(window, [box[0] doubleValue] + [box[2] doubleValue] * 0.5,
                                    [box[1] doubleValue] + [box[3] doubleValue] * 0.5, 0, false) &&
                   pm_probe::wait(editor_open, 3.0) != nil;
        }
      }
      bool typed = editor;
      for (const char c : std::string("Typed")) typed = typed && key(static_cast<unichar>(c), 0);
      {
        NSDictionary* d = pm_probe::dom();
        id value = d[@"editor"];
        std::printf("AU_BROWSER_MODIFIERS editor_opened=%d editor_value=\"%s\"\n", editor ? 1 : 0,
                    [value isKindOfClass:[NSString class]] ? [(NSString*)value UTF8String] : "<none>");
      }
      const bool renamed = typed && key('\r', 36) && pm_probe::wait([](NSDictionary* d) {
        return pm_probe::model(d, @"patchName") == "Typed"; }, 3.0) != nil;
      const bool keys = arrow && renamed;
      const bool menu = row_click(1, 0, true) && pm_probe::wait([](NSDictionary* s) {
        NSArray* menus = s[@"menus"];
        return menus.count == 1 && [((NSArray*)menus[0]) count] > 0;
      }, 3.0) != nil;
      std::printf("AU_BROWSER_MODIFIERS PASS=%d cmd_adds=%d shift_extends=%d plain_replaces=%d arrow_key=%d f2_editor=%d(sdk_gap_if_0) typed_rename=%d right_click_menu=%d status=\"%s\"\n",
                  cmd && shift && plain && keys && menu, cmd, shift, plain, arrow, f2, renamed, menu,
                  pm_probe::model(pm_probe::dom(), @"status").c_str());
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      dlclose(handle);
      return cmd && shift && plain && keys && menu ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--browser-store") == 0) {
      // Store into the database's user banks, as n2x's Editor::onBtSave offers it: with no user bank the
      // menu creates one holding the edited Program; that patch recalled from the bank and edited again is
      // overwritten in place with Program and then with Performance. The bank file holds each newest edit,
      // made through the host parameters with no audio rendered in between, as in a stopped DAW.
      if (!click_browser_page(window) || !pm_probe::g_active) return fail("store_needs_patch_manager_browser");
      if (!pm_probe::settle()) return fail("store_settle");
      const char* data = std::getenv("TUS_DATA_FOLDER");
      if (!data || !*data) return fail("store_needs_scratch_data_folder");
      const auto bank_file = [&]() -> std::filesystem::path {
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(data, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
          if (it->path().filename() == "User_Bank.syx") return it->path();
        return {};
      };
      const auto await_bank = [&](auto&& pred) {
        for (int i = 0; i < 150; ++i) {
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
          if (const auto f = bank_file(); !f.empty() && pred(read_store_bank(f))) return true;
        }
        return false;
      };
      using pulp_importer_native_nodal::nodal_probe_get;
      using pulp_importer_native_nodal::nodal_probe_set;
      const auto* attack = pulp_importer_native_nodal::nodal_probe_host_parameter("filter_env_attack", 0);
      const auto* detune = pulp_importer_native_nodal::nodal_probe_host_parameter("perf_unison_detune");
      if (!attack || !detune) return fail("store_host_parameters");
      // nibble-packed after the six-byte header: SingleParam FilterEnvA is byte 8, MultiParam UnisonDetune 313
      constexpr std::size_t attack_offset = 6 + 8 * 2, detune_offset = 6 + 313 * 2;
      const auto byte_at = [](const Bytes& b, std::size_t o) { return o + 1 < b.size() ? (b[o] | (b[o + 1] << 4)) : -1; };
      const auto peer_before = class_info(peer);
      Float32 initial = 0;
      if (!nodal_probe_get(unit, attack, initial)) return fail("store_read_attack");
      const int first = initial < 64 ? 103 : 21, second = first == 103 ? 37 : 88;
      const auto store_menu = [&](const std::string& prefix, const std::string& suffix, std::string* chosen) {
        if (!pm_probe::command("click #button_store")) return false;
        std::string entry;
        pm_probe::wait([&](NSDictionary*) {
          for (const auto& e : pm_probe::menu_texts(0))
            if (e.rfind(prefix, 0) == 0 && e.size() >= suffix.size() && e.compare(e.size() - suffix.size(), suffix.size(), suffix) == 0) { entry = e; return true; }
          return false;
        }, 3.0);
        if (chosen) *chosen = entry;
        std::string all;
        for (const auto& e : pm_probe::menu_texts(0)) all += (all.empty() ? "" : "|") + e;
        std::printf("AU_BROWSER_STORE_MENU %s\n", all.c_str());
        return !entry.empty() && pm_probe::click_menu_item(window, 0, entry);
      };

      const auto device_attack = [&] { return byte_at(class_info_device_bytes(class_info(unit)), attack_offset); };
      // 1: no user bank: the edited Program goes into a new one
      const bool edited1 = nodal_probe_set(unit, attack, static_cast<Float32>(first));
      const bool created = edited1 && store_menu("Create new user bank and add Program", "", nullptr) &&
          await_bank([&](const Bytes& b) { return b.size() == 139 && byte_at(b, attack_offset) == first; });
      // 2: part A takes a patch of the preset folder (as in the original, a list click activates a patch
      // only when it changes the selection, and Store selected the new bank's patch), then the bank's row is
      // recalled onto it: the device holds the stored patch again, with its edit. Then a newer edit of the
      // single and of the performance.
      bool recalled = false;
      // The device takes the stored edit as a playing DAW renders it (--recall-order covers an edit and a
      // recall with no audio between them).
      const bool rendered = created && pump_silent(unit, 8) && device_attack() == first;
      const bool source = rendered && pm_probe::settle() && pm_probe::select_source(window) && pm_probe::settle();
      const bool folder_row = source && pm_probe::click_row(window, 0);
      const bool folder_held = folder_row &&
          [&] { for (int i = 0; i < 40; ++i) { pump_silent(unit, 4); if (pm_probe::device_holds_selection(0.1)) return true; } return false; }();
      const bool moved_off = folder_held && device_attack() != first;
      std::printf("AU_BROWSER_STORE_FOLDER rendered=%d source=%d row=%d held=%d attack=%d\n", rendered, source, folder_row, folder_held, device_attack());
      if (moved_off && pm_probe::settle()) {
        for (NSDictionary* n in (NSArray*)pm_probe::dom()[@"ds"]) {
          if (pm_probe::text(n).rfind("User Bank", 0) != 0) continue;
          if (!pm_probe::click_node(window, n) || !pm_probe::settle()) break;
          NSArray* rows = pm_probe::dom()[@"rows"];
          recalled = rows.count == 1 && pm_probe::click_node(window, rows[0]) &&
              [&] { for (int i = 0; i < 40; ++i) { pump_silent(unit, 4); if (device_attack() == first && pm_probe::device_holds_selection(0.1)) return true; } return false; }();
          break;
        }
      }
      std::printf("AU_BROWSER_STORE_RECALL moved_off=%d device_attack=%d\n", moved_off, device_attack());
      const bool edited2 = recalled && nodal_probe_set(unit, attack, static_cast<Float32>(second)) &&
          nodal_probe_set(unit, detune, 7.0f);
      // 3: overwritten in place with Program (the bank still holds one patch), then with Performance
      std::string overwrite;
      const bool program = edited2 && store_menu("Overwrite '", "' in user bank 'User Bank' with Program", &overwrite) &&
          await_bank([&](const Bytes& b) { return b.size() == 139 && byte_at(b, attack_offset) == second; });
      const bool performance = program && store_menu("Overwrite '", "' in user bank 'User Bank' with Performance", nullptr) &&
          await_bank([&](const Bytes& b) {
            return b.size() == 715 && byte_at(b, attack_offset) == second && byte_at(b, detune_offset) == 7;
          });
      const bool peer_isolated = peer_before == class_info(peer);
      const bool passed = created && recalled && program && performance && peer_isolated;
      const auto f = bank_file();
      std::printf("AU_BROWSER_STORE PASS=%d created=%d recalled=%d overwrite_program=%d overwrite_performance=%d "
                  "peer_isolated=%d entry=\"%s\" bank=%s bytes=%zu\n", passed, created, recalled, program, performance,
                  peer_isolated, overwrite.c_str(), f.empty() ? "<none>" : f.filename().c_str(), f.empty() ? 0 : read_store_bank(f).size());
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--browser-parts") == 0) {
      // The part buttons as AppKit delivers a drag and a right-click: part A dragged onto part B copies A's
      // patch onto B (B, once selected, holds it); a right-click on a part opens its Copy/Paste menu.
      if (!click_browser_page(window) || !pm_probe::g_active) return fail("parts_needs_patch_manager_browser");
      if (!pm_probe::select_source(window) || !pm_probe::settle()) return fail("parts_source");
      // the device takes a patch while it renders: render while waiting for it
      const auto rendering_wait = [&](auto&& pred) -> NSDictionary* {
        for (int i = 0; i < 40; ++i) {
          pump_silent(unit, 4);
          if (NSDictionary* d = pm_probe::wait(pred, 0.1)) return d;
        }
        return nil;
      };
      double a[4], b[4];
      if (!pm_probe::element_box("PerfSlotActiveA", a) || !pm_probe::element_box("PerfSlotActiveB", b)) return fail("parts_boxes");
      const auto select_part = [&](const double box[4], int part) {
        return mouse_click_with(window, box[0] + box[2] * 0.5, box[1] + box[3] * 0.5, 0, false) &&
               rendering_wait([&](NSDictionary* s) { return [s[@"device"][@"part"] intValue] == part; }) != nil && pm_probe::settle();
      };
      // the device's single of the selected part (part_hash is "<single> <multi>")
      const auto single_of = [](NSDictionary* d) -> std::string {
        NSArray* parts = [(NSString*)d[@"device"][@"part_hash"] componentsSeparatedByString:@" "];
        return parts.count ? std::string([(NSString*)parts[0] UTF8String]) : std::string();
      };
      // part B holds one single patch, part A another (a performance would load into every part's multi
      // and prove nothing): the first rows from `row` on whose patch the part takes as its single
      const auto loaded = [&](const double box[4], int part, int row, const std::string& other) -> std::string {
        if (!select_part(box, part)) return {};
        for (; row < 12; ++row) {
          if (!pm_probe::click_row(window, row)) continue;
          NSDictionary* d = rendering_wait([](NSDictionary* s) { return pm_probe::device_holds_in(s); });
          if (!d) continue;
          const std::string selected = [(NSString*)d[@"device"][@"selected_hash"] UTF8String];
          if (single_of(d) == selected && selected != other) return selected;
        }
        return {};
      };
      const std::string b_hash = loaded(b, 1, 4, {});
      const std::string a_hash = loaded(a, 0, 1, b_hash);
      if (a_hash.empty() || b_hash.empty() || a_hash == b_hash) return fail("parts_two_patches");
      const bool dragged = mouse_drag_with(window, a[0] + a[2] * 0.5, a[1] + a[3] * 0.5, b[0] + b[2] * 0.5, b[1] + b[3] * 0.5, 0);
      // part B selected: the device's part B then holds A's patch
      const bool copied = dragged && select_part(b, 1) &&
          rendering_wait([&](NSDictionary* d) { return single_of(d) == a_hash; }) != nil;
      const bool menu = mouse_click_with(window, b[0] + b[2] * 0.5, b[1] + b[3] * 0.5, 0, true) &&
          pm_probe::wait([](NSDictionary* d) {
            for (NSArray* box in (NSArray*)d[@"menus"])
              for (NSDictionary* item in box)
                if ([item[@"text"] isEqualToString:@"Copy Patch to Clipboard"]) return true;
            return false;
          }, 3.0) != nil;
      std::printf("AU_BROWSER_PARTS PASS=%d dragged=%d copied_onto_b=%d part_menu=%d a_hash=%s b_hash_before=%s\n", copied && menu, dragged, copied, menu, a_hash.c_str(), b_hash.c_str());
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      dlclose(handle);
      return copied && menu ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--browser-file-drop") == 0) {
      // A bank file dropped from the desktop onto the User group becomes a user bank named after it; onto
      // Data Sources it becomes a file source. As AppKit delivers a drop to the editor view.
      if (!click_browser_page(window) || !pm_probe::g_active) return fail("file_drop_needs_patch_manager_browser");
      const char* preset_dir = std::getenv("PULP_NODAL_PRESET_DIR");
      if (!preset_dir) return fail("file_drop_needs_preset_dir");
      const auto dropped_dir = std::filesystem::path(preset_dir).parent_path() / "dropped";
      std::error_code ec;
      std::filesystem::create_directories(dropped_dir, ec);
      const auto file = (dropped_dir / "Dropped Bank.syx").string();
      std::filesystem::copy_file(std::filesystem::path(preset_dir) / "bank.syx", file, std::filesystem::copy_options::overwrite_existing, ec);
      if (ec) return fail("file_drop_fixture_copy");
      const auto group = [](NSDictionary* s, NSString* prefix) -> NSDictionary* {
        for (NSDictionary* n in (NSArray*)s[@"ds"])
          if ([(NSString*)n[@"text"] hasPrefix:prefix] && pm_probe::has_box(n)) return n;
        return nil;
      };
      const auto named = [](NSDictionary* s) {
        int count = 0;
        for (NSDictionary* n in (NSArray*)s[@"ds"])
          if ([(NSString*)n[@"text"] hasSuffix:@"Dropped Bank.syx(12)"]) ++count;
        return count;
      };
      const auto drop_on = [&](NSString* prefix) {
        NSDictionary* d = pm_probe::wait([&](NSDictionary* s) { return group(s, prefix) != nil; }, 5.0);
        if (!d) return false;
        NSArray* b = group(d, prefix)[@"box"];
        return drop_files(window, editor, {file}, [b[0] doubleValue] + [b[2] doubleValue] * 0.5, [b[1] doubleValue] + [b[3] doubleValue] * 0.5);
      };
      // a drag that only passes over the editor leaves nothing behind: no source, and clicks still select
      bool left_clean = false;
      {
        NSDictionary* d = pm_probe::wait([&](NSDictionary* s) { return group(s, @"User(") != nil; }, 5.0);
        NSArray* b = d ? (NSArray*)group(d, @"User(")[@"box"] : nil;
        left_clean = b && hover_files_and_leave(window, editor, {file}, [b[0] doubleValue] + [b[2] doubleValue] * 0.5,
                                                 [b[1] doubleValue] + [b[3] doubleValue] * 0.5) &&
                     named(pm_probe::dom()) == 0 && pm_probe::select_source(window) &&
                     pm_probe::wait([](NSDictionary* s) { return [((NSArray*)s[@"rows"]) count] > 0; }, 5.0) != nil;
      }
      const bool bank = left_clean && drop_on(@"User(") && pm_probe::wait([&](NSDictionary* s) { return named(s) == 1; }, 5.0) != nil;
      const bool source = bank && drop_on(@"Data Sources(") && pm_probe::wait([&](NSDictionary* s) { return named(s) == 2; }, 5.0) != nil;
      std::string texts;
      for (NSDictionary* n in (NSArray*)pm_probe::dom()[@"ds"]) texts += std::string(texts.empty() ? "" : " | ") + [(NSString*)n[@"text"] UTF8String];
      std::printf("AU_BROWSER_FILE_DROP PASS=%d left_clean=%d user_bank=%d data_source=%d ds=\"%s\"\n", left_clean && bank && source, left_clean, bank, source, texts.c_str());
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      dlclose(handle);
      return left_clean && bank && source ? 0 : 1;
    }
    if (argc >= 3 && std::strcmp(argv[argc - 1], "--browser-drag") == 0) {
      // A row dragged onto the Favourites group gets the Favourites tag; dragged again with Shift
      // it loses it. As AppKit delivers a drag: the view must pass the dragged moves on.
      if (!click_browser_page(window) || !pm_probe::g_active) return fail("drag_needs_patch_manager_browser");
      if (!pm_probe::select_source(window) || !pm_probe::settle()) return fail("drag_select_source");
      const auto favourites = [](NSDictionary* s) -> NSDictionary* {
        for (NSDictionary* n in (NSArray*)s[@"ds"])
          if ([(NSString*)n[@"text"] hasPrefix:@"Favourites("] && pm_probe::has_box(n)) return n;
        return nil;
      };
      const auto drag_row0 = [&](NSEventModifierFlags flags) {
        pm_probe::settle();
        NSDictionary* d = pm_probe::wait([&](NSDictionary* s) {
          NSArray* rows = s[@"rows"];
          return rows.count > 0 && pm_probe::has_box(rows[0]) && favourites(s) != nil;
        }, 5.0);
        if (!d) return false;
        NSArray* a = ((NSArray*)d[@"rows"])[0][@"box"];
        NSArray* b = favourites(d)[@"box"];
        return mouse_drag_with(window, [a[0] doubleValue] + [a[2] doubleValue] * 0.5, [a[1] doubleValue] + [a[3] doubleValue] * 0.5,
                               [b[0] doubleValue] + [b[2] doubleValue] * 0.5, [b[1] doubleValue] + [b[3] doubleValue] * 0.5, flags);
      };
      const auto favourites_is = [&](NSString* text) {
        return pm_probe::wait([&](NSDictionary* s) { NSDictionary* f = favourites(s); return f && [(NSString*)f[@"text"] isEqualToString:text]; }, 3.0) != nil;
      };
      const bool before = favourites_is(@"Favourites(0)");
      const bool added = before && drag_row0(0) && favourites_is(@"Favourites(1)");
      const bool removed = added && drag_row0(NSEventModifierFlagShift) && favourites_is(@"Favourites(0)");
      // dragged out of the editor, a row leaves as a .mid named after the patch in the temporary folder (the
      // host's file drag takes it from there); the document's drag ends, so a click selects again
      bool out = false;
      std::string out_file;
      {
        NSDictionary* d = pm_probe::wait([](NSDictionary* s) { NSArray* rows = s[@"rows"]; return rows.count > 1 && pm_probe::has_box(rows[0]); }, 5.0);
        if (d) {
          std::string name = pm_probe::text(((NSArray*)d[@"rows"])[0]);
          while (!name.empty() && name.back() == ' ') name.pop_back();
          for (auto& c : name) if (std::string_view("\\/:?\"<>|").find(c) != std::string_view::npos) c = '_';
          std::error_code ec;
          out_file = (std::filesystem::temp_directory_path(ec) / ("NodalRed2x - " + name + ".mid")).string();
          std::filesystem::remove(out_file, ec);
          NSArray* a = ((NSArray*)d[@"rows"])[0][@"box"];
          const CGFloat ax = [a[0] doubleValue] + [a[2] doubleValue] * 0.5, ay = [a[1] doubleValue] + [a[3] doubleValue] * 0.5;
          char magic[4] = {};
          bool written = false;
          if (mouse_drag_with(window, ax, ay, -80.0, ay, 0)) {
            std::ifstream in(out_file, std::ios::binary);
            written = in.read(magic, 4) && std::string(magic, 4) == "MThd";
          }
          // a plain click on row 1 selects only it: no drag is left hanging in the document
          NSArray* r1 = ((NSArray*)pm_probe::dom()[@"rows"])[1][@"box"];
          const bool clicks = mouse_click_with(window, [r1[0] doubleValue] + [r1[2] doubleValue] * 0.5,
                                               [r1[1] doubleValue] + [r1[3] doubleValue] * 0.5, 0, false) &&
                              pm_probe::wait([](NSDictionary* s) { return pm_probe::model(s, @"status").find(", 1 selected") != std::string::npos; }, 3.0) != nil;
          out = written && clicks;
          std::printf("AU_BROWSER_DRAG_OUT file=\"%s\" mid=%d click_after=%d\n", out_file.c_str(), written ? 1 : 0, clicks ? 1 : 0);
        }
      }
      NSDictionary* f = favourites(pm_probe::dom());
      std::printf("AU_BROWSER_DRAG PASS=%d before=%d added=%d removed_with_shift=%d drag_out=%d favourites=\"%s\"\n",
                  added && removed && out, before, added, removed, out, f ? [(NSString*)f[@"text"] UTF8String] : "<none>");
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      dlclose(handle);
      return added && removed && out ? 0 : 1;
    }
    if (store_recall && pm_probe::detect()) {
      // With the patch manager, Store saves into the database's user banks, which
      // --browser-store covers; this mode covers the catalog browser only.
      std::printf("AU_STORE_RECALL SKIP reason=patch_manager_browser_store_is_covered_by_--browser-store\n");
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      dlclose(handle);
      return 77;
    }
    if (store_recall) {
      const bool passed = run_store_recall_probe(window, unit, peer, synthetic_program,
                                                 class_info_device_bytes(before));
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (part_change_readout) {
      // The status bar's focused-parameter readout (the LCD box inside
      // 36,1157 482x26) shows the parameter a control changed. Selecting
      // another part clears it in the original (the P0 A/B record's
      // part_slot_b captures), and a part change is not itself a parameter
      // edit, so nothing replaces it.
      constexpr CGFloat rx = 36, ry = 1157, rw = 482, rh = 26;
      const auto settle = [&](double seconds) {
        pump_silent(unit, 4);
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
      };
      if (!click_main_page(window)) return fail("readout_main_page");
      settle(0.5);
      const int idle = lcd_text_pixels(window, rx, ry, rw, rh);
      // Control: an edit shows the readout, so the detector can see it.
      if (!drag_main_knob(window, 1344.0, 619.0, false)) return fail("readout_edit");
      settle(0.2);
      const int edited = lcd_text_pixels(window, rx, ry, rw, rh);
      // Select part B (PerfSlotActiveB, the A/B record's part_slot_b click)
      // while that readout is showing.
      if (!mouse_click(window, 328.0, 1051.0)) return fail("readout_part_b");
      settle(0.3);
      const int after_short = lcd_text_pixels(window, rx, ry, rw, rh);
      (void)capture_window(window, std::getenv("PULP_AU_BROWSER_CAPTURE_AFTER_PATH"));
      settle(0.6);
      const int after_long = lcd_text_pixels(window, rx, ry, rw, rh);
      // Back to part A: also a part change.
      if (!mouse_click(window, 255.0, 1051.0)) return fail("readout_part_a");
      settle(0.6);
      const int after_back = lcd_text_pixels(window, rx, ry, rw, rh);
      const bool passed = idle == 0 && edited > 20 && after_short == 0 && after_long == 0 &&
                          after_back == 0;
      std::printf("AU_PART_CHANGE_READOUT PASS=%d idle=%d edited=%d after_part_b_0.3s=%d "
                  "after_part_b_0.9s=%d after_part_a=%d\n",
                  passed ? 1 : 0, idle, edited, after_short, after_long, after_back);
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (browser_splitter) {
      // The browser's splitter between the patch list and the info panel (a
      // solid dark rule, about x=1568..1576 dp) must cover whole device pixels
      // as in the original, which rasterises without anti-aliasing: no
      // partially covered pixel on either side of the rule. Measured on rows
      // through the info panel, below its text.
      if (!click_browser_page(window)) return fail("splitter_browser_page");
      pump_silent(unit, 4);
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.6]];
      (void)capture_window(window, std::getenv("PULP_AU_BROWSER_CAPTURE_AFTER_PATH"));
      NSBitmapImageRep* bitmap = window_bitmap(window);
      if (!bitmap) return fail("splitter_capture");
      const auto r = device_rect(window, bitmap, 1530.0, 400.0, 100.0, 300.0);
      int rows = 0, partial = 0, widths_min = 1 << 30, widths_max = 0;
      for (NSInteger py = r.y0; py < r.y1; py += 7, ++rows) {
        int dark = 0, mixed = 0;
        for (NSInteger px = r.x0; px < r.x1; ++px) {
          const auto rgb = pixel_rgb(bitmap, px, py);
          const double v = (rgb[0] + rgb[1] + rgb[2]) / (3.0 * 255.0);
          // The rule is black and the panel 0x20: anything between is a
          // partially covered (anti-aliased) pixel.
          if (v <= 1.0 / 255.0) ++dark;
          else if (v < 31.0 / 255.0) ++mixed;
        }
        partial += mixed;
        if (std::getenv("PULP_AU_SPLITTER_DEBUG") && rows == 0) {
          for (NSInteger px = r.x0; px < r.x1; ++px) {
            const auto rgb = pixel_rgb(bitmap, px, py);
            std::fprintf(stderr, "%d ", (rgb[0] + rgb[1] + rgb[2]) / 3);
          }
          std::fprintf(stderr, "\n");
        }
        widths_min = std::min(widths_min, dark);
        widths_max = std::max(widths_max, dark);
      }
      const bool passed = rows > 10 && widths_min > 0 && widths_min == widths_max && partial == 0;
      std::printf("AU_BROWSER_SPLITTER PASS=%d rows=%d rule_px=%d..%d partial_px=%d scale=%.4f\n",
                  passed ? 1 : 0, rows, widths_min, widths_max, partial,
                  authored_scale(window) * bitmap.pixelsWide / window.contentView.bounds.size.width);
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (recall_order) {
      // A knob edit and a patch-database recall with no audio between them,
      // as in a stopped DAW: the device takes the edit only when audio
      // renders, so both reach the same block. The recalled patch must win,
      // as in the original. Needs the patch manager and a preset folder whose
      // first two rows the browser lists.
      if (!pm_probe::g_active && !pm_probe::detect()) return fail("recall_order_requires_patch_manager");
      const char* preset_dir = std::getenv("PULP_NODAL_PRESET_DIR");
      if (!preset_dir || !*preset_dir) return fail("recall_order_requires_preset_dir");
      const auto cutoff = [&] {
        Float32 value = -1.0f;
        (void)nodal_probe_get(unit, "cutoff", value);
        return static_cast<int>(std::lround(value));
      };
      const auto settle = [&] {
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
        pump_silent(unit, 24);
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.2]];
      };
      // Filter Frequency: page_1_main (1344,619); drag_main_knob adds the page
      // offset and the knob centre.
      const auto drag_cutoff = [&](bool decrease) {
        return click_main_page(window) &&
               ([[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]], true) &&
               drag_main_knob(window, 1344.0, 619.0, decrease);
      };
      std::string first_name, second_name;
      if (!click_browser_page(window) || !pm_probe::select_source(window))
        return fail("recall_order_browser");
      // Prefer two single programs (a single replaces the selected part, where
      // the edit is).
      int first_row = -1, second_row = -1;
      const auto rows = pm_probe::row_texts();
      for (int i = 0; i < static_cast<int>(rows.size()) && second_row < 0; ++i) {
        if (rows[static_cast<std::size_t>(i)].rfind("Perf", 0) == 0) continue;
        (first_row < 0 ? first_row : second_row) = i;
      }
      // A folder that lists only performances (the official split banks start
      // with them) uses two performances: a performance replaces every part.
      const bool performances = first_row < 0 || second_row < 0;
      if (performances) {
        if (rows.size() < 2) return fail("recall_order_requires_two_rows");
        first_row = 0;
        second_row = 1;
      }
      // Control: each row recalls with audio between, and the second row's
      // cutoff is the oracle for the test below.
      if (!pm_probe::click_row(window, second_row, &second_name, false)) return fail("recall_order_row_1");
      settle();
      const int cutoff_b = cutoff();
      const bool b_held = pm_probe::device_holds_selection();
      if (!pm_probe::click_row(window, first_row, &first_name, false)) return fail("recall_order_row_0");
      settle();
      const int cutoff_a = cutoff();
      const bool a_held = pm_probe::device_holds_selection();
      if (!a_held || !b_held) return fail("recall_order_rows_did_not_reach_the_device");
      // Edit away from the second patch's cutoff, then recall the second
      // patch, with no audio block in between.
      const bool decrease = cutoff_b > 63;
      if (!drag_cutoff(decrease)) return fail("recall_order_edit");
      if (!click_browser_page(window) || !pm_probe::click_row(window, second_row, &second_name, false))
        return fail("recall_order_recall");
      settle();
      const int after_recall = cutoff();
      const bool holds = pm_probe::device_holds_selection();
      // Control: the same edit with audio after it reaches the device.
      if (!drag_cutoff(decrease)) return fail("recall_order_control_edit");
      settle();
      const int edited = cutoff();
      const bool edit_reaches_device = edited != cutoff_b;
      const bool recall_wins = after_recall == cutoff_b;
      const bool passed = recall_wins && holds && edit_reaches_device;
      std::printf("AU_RECALL_ORDER PASS=%d kind=%s patch_a=\"%s\" cutoff_a=%d patch_b=\"%s\" cutoff_b=%d "
                  "after_edit_then_recall=%d device_holds=%d control_edit=%d\n",
                  passed ? 1 : 0, performances ? "performance" : "program", first_name.c_str(), cutoff_a, second_name.c_str(), cutoff_b,
                  after_recall, holds ? 1 : 0, edited);
      std::fflush(stdout);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (ab_rows) {
      const char* preset_dir = std::getenv("PULP_NODAL_PRESET_DIR");
      if (!preset_dir || !*preset_dir) return fail("ab_rows_requires_preset_dir");
      const auto catalog = probe_scan_preset_dumps(preset_dir);
      if (catalog.size() < 2) return fail("ab_rows_requires_two_syx_files");
      if (!click_browser_page(window)) return fail("ab_rows_browser_page");
      if (pm_probe::g_active) {
        // Rows of the preset folder's data source, in the browser's order. Each
        // activation must put a patch of the folder on the device (the files on
        // disk are the oracle), the one the browser selected.
        const auto folder_dumps = probe_scan_preset_dumps(preset_dir, true);
        const auto in_catalog = [&](const Bytes& state) {
          for (const auto& preset : folder_dumps)
            if (selected_program_matches_class_info(state, preset)) return true;
          return false;
        };
        const auto activated = [&](const char* step, const std::string& expected) {
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
          pump_silent(unit, 16);
          const Bytes state = class_info(unit);
          if (std::getenv("PULP_AU_BROWSER_DEBUG")) dump_bytes((std::string("pm-") + step + "-" + expected + ".plist").c_str(), state);
          const bool holds = pm_probe::device_holds_selection();
          const bool shown = pm_probe::model(pm_probe::dom(), @"patchName") == expected;
          const bool payload = in_catalog(state);
          std::printf("AU_BROWSER_PM_STEP step=%s patch=\"%s\" shown=%d device_holds=%d payload_from_folder=%d\n",
                      step, expected.c_str(), shown, holds, payload);
          return std::make_pair(shown && holds && payload, state);
        };
        if (!pm_probe::select_source(window)) return fail("ab_rows_select_source");
        const auto rows = pm_probe::row_texts();
        std::string first_name, second_name;
        if (rows.size() < 2 || !pm_probe::click_row(window, 0, &first_name)) return fail("ab_rows_first_row");
        const auto [first_ok, first_state] = activated("row-0", first_name);
        const double first_energy = render_note(unit);
        if (!capture_window(window, std::getenv("PULP_AU_BROWSER_CAPTURE_AFTER_PATH")))
          return fail("ab_rows_capture");
        if (!pm_probe::click_row(window, 1, &second_name)) return fail("ab_rows_second_row");
        const auto [second_ok, second_state] = activated("row-1", second_name);
        const double second_energy = render_note(unit);
        bool arrows_pass = true;
        if (std::getenv("PULP_AU_VERIFY_PRESET_ARROWS")) {
          // PresetNext/PresetPrev walk the list the patch was activated from, wrapping.
          if (!click_main_page(window)) return fail("arrows_main");
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
          std::size_t position = 1;
          for (const bool forward : {true, true, true, true, false, false, false, false}) {
            if (!mouse_click(window, 274.5, forward ? 933.5 : 980.5)) return fail("arrow_click");
            position = forward ? (position + 1) % rows.size() : (position + rows.size() - 1) % rows.size();
            pm_probe::wait([&](NSDictionary* d) { return pm_probe::model(d, @"patchName") == rows[position]; }, 3.0);
            arrows_pass &= activated(forward ? "next" : "previous", rows[position]).first;
          }
        }
        const bool state_differs = first_state != second_state;
        const bool audio_differs = std::isfinite(first_energy) && std::isfinite(second_energy) &&
                                   std::abs(first_energy - second_energy) > 1.0e-3;
        const bool passed = first_ok && second_ok && state_differs && audio_differs && arrows_pass;
        std::printf("AU_BROWSER_AB_ROWS PASS=%d browser=patch_manager first_payload=%d second_payload=%d state_differs=%d audio_differs=%d first_energy=%.6f second_energy=%.6f\n",
            passed ? 1 : 0, first_ok ? 1 : 0, second_ok ? 1 : 0, state_differs ? 1 : 0,
            audio_differs ? 1 : 0, first_energy, second_energy);
        [window close]; [view_factory release];
        AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
        AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
        if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
        if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
        dlclose(handle);
        return passed ? 0 : 1;
      }
      if (!select_browser_source(window) ||
          !click_browser(window, 5)) return fail("ab_rows_first_imported_click");
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.5]];
      pump_silent(unit, 16);
      if (!capture_window(window, std::getenv("PULP_AU_BROWSER_CAPTURE_AFTER_PATH")))
        return fail("ab_rows_capture");
      const Bytes first_state = class_info(unit);
      const double first_energy = render_note(unit);
      const bool first_payload = selected_program_matches_class_info(first_state, catalog[0]);
      if (!click_browser(window, 6)) return fail("ab_rows_second_imported_click");
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.5]];
      pump_silent(unit, 16);
      const Bytes second_state = class_info(unit);
      const double second_energy = render_note(unit);
      const bool second_payload = selected_program_matches_class_info(second_state, catalog[1]);
      bool arrows_pass = true;
      if (std::getenv("PULP_AU_VERIFY_PRESET_ARROWS")) {
        if (catalog.size() < 6 || !click_main_page(window)) return fail("arrows_fixture_or_main");
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
        for (const int expected : {2, 3, 4, 5, 4, 3, 2, 1}) {
          const bool next = expected >= 2 && expected <= 5;
          static int previous = 1;
          const bool forward = expected > previous;
          (void)next;
          if (!mouse_click(window, 274.5, forward ? 933.5 : 980.5)) return fail("arrow_click");
          [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
          pump_silent(unit, 16);
          const bool matches = selected_program_matches_class_info(class_info(unit), catalog[expected]);
          std::printf("AU_PRESET_ARROW direction=%s expected=%d payload_matches=%d\n", forward ? "next" : "previous", expected, matches);
          arrows_pass &= matches;
          previous = expected;
        }
      }
      const bool state_differs = first_state != second_state;
      const bool audio_differs = std::isfinite(first_energy) && std::isfinite(second_energy) &&
                                 std::abs(first_energy - second_energy) > 1.0e-3;
      const bool passed = first_payload && second_payload && state_differs && audio_differs && arrows_pass;
      std::printf("AU_BROWSER_AB_ROWS PASS=%d first=%s second=%s first_payload=%d second_payload=%d state_differs=%d audio_differs=%d first_energy=%.6f second_energy=%.6f\n",
          passed ? 1 : 0, "first", "second",
          first_payload ? 1 : 0, second_payload ? 1 : 0, state_differs ? 1 : 0,
          audio_differs ? 1 : 0, first_energy, second_energy);
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      return passed ? 0 : 1;
    }
    if (!no_click && !reported_knobs && !automation_events) {
      if (perf_only || perf_dropdown || footer_performance) {
        if (!click_performance_page(window)) return fail("performance_click");
        if (perf_dropdown) {
          [[NSRunLoop currentRunLoop] runUntilDate:
              [NSDate dateWithTimeIntervalSinceNow:0.3]];
          // Slot A's MIDI Channel field. A full press/release must leave its
          // menu open; selecting a different row proves the popup receives hits.
          if (!mouse_click(window, 257.5, 165.5)) return fail("dropdown_open_click");
          [[NSRunLoop currentRunLoop] runUntilDate:
              [NSDate dateWithTimeIntervalSinceNow:0.25]];
          if (!capture_window(window, std::getenv("PULP_AU_BROWSER_CAPTURE_MENU_PATH")))
            return fail("dropdown_menu_capture");
          // Keep popup selection in authored coordinates: mouse_click applies
          // the editor fit. Channel 2 is near (58,79) in the 840px capture,
          // corresponding to (157,214) in the 2275-unit source document.
          if (!mouse_click(window, 157.0, 214.0)) return fail("dropdown_option_click");
        }
      } else if (!click_browser_page(window) || !select_browser_source(window) ||
                 (!nav_only && !footer_browser && !click_browser(window, selected_row)))
        return fail("browser_click");
      diag_changed("after_browser_page_and_source");
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.5]];
      pump_silent(unit, 16);
      pump_silent(peer, 16);
    }
    if (!capture_window(window, std::getenv("PULP_AU_BROWSER_CAPTURE_AFTER_PATH")))
      return fail("window_capture_after");
    bool knob_changed = false;
    if (automation_events) {
      struct AutomationCase { const char* name; double x; double y; };
      std::vector<AutomationCase> cases;
      // The source manifest bounds are useful for a future generated sweep,
      // but the shipped page has a fitted/cropped layout whose final hit
      // coordinates are not a simple document scale. Keep the calibrated
      // cases as the default and expose the generated attempt explicitly.
      if (std::getenv("PULP_AU_AUTOMATION_SWEEP")) {
        for (const auto& spec : pulp_importer_native_nodal::kNodalUiManifest) {
          if (std::strcmp(spec.kind, "knob") != 0) continue;
          const bool footer = std::strcmp(spec.id, "portamento") == 0 ||
                              std::strcmp(spec.id, "portamento_sens") == 0;
          const double x_offset = footer ? 0.0 : 60.0;
          const double y_offset = footer ? 0.0 : 60.0;
          cases.push_back({spec.id, spec.x + spec.w * 0.5 + x_offset,
                           spec.y + spec.h * 0.5 + y_offset});
        }
      } else {
        cases = {{"lfo1_level", 508.0, 88.0},
                 {"arp_range", 508.0, 350.0},
                 {"filter_env_attack", 1344.0, 377.0}};
      }
      if (cases.empty()) return fail("automation_manifest_has_no_knobs");
      bool passed = true;
      bool vm_map_enabled = false;
      for (const auto& test : cases) {
        const auto host_id = nodal_probe_host_id(test.name);
        Float32 before_value = 0.0f, after_value = 0.0f;
        const bool before_ok = nodal_probe_get(unit, test.name, before_value);
        const bool sensitivity = std::strstr(test.name, "_sens") != nullptr;
        if (sensitivity && !vm_map_enabled) {
          // Sensitivity knobs are an intentional overlay in the source UI;
          // enable VMMAP before driving their shared hit regions.
          if (!mouse_click(window, 41.0, 1071.0)) return fail("automation_vm_map_click");
          vm_map_enabled = true;
        }
        event_listener->clear();
        const bool dragged = before_ok &&
            drag_main_knob(window, test.x, test.y, before_value > 63.5f);
        // A zero notification interval delivers synchronously. Pump once as a
        // guard against a framework listener scheduling its callback on the
        // current run loop instead of invoking it inline.
        [[NSRunLoop currentRunLoop]
            runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
        const auto events = event_listener->snapshot();
        const bool after_ok = nodal_probe_get(unit, test.name, after_value);
        std::size_t value_count = 0;
        const bool receipt = dragged && host_id != 0 &&
            ordered_automation_receipt(events, host_id, value_count);
        const bool moved = after_ok && std::isfinite(after_value) &&
            (before_value > 63.5f ? after_value < before_value
                                   : after_value > before_value);
        for (const auto& event : events)
          std::printf(
              "AU_AUTOMATION_EVENT parameter=%s parameter_id=%u type=%s value=%.6f host_time=%llu\n",
              test.name, static_cast<unsigned>(event.parameter_id),
              automation_event_name(event.type),
              event.type == kAudioUnitEvent_ParameterValueChange ? event.value : 0.0f,
              static_cast<unsigned long long>(event.host_time));
        std::printf(
            "AU_AUTOMATION_RECEIPT parameter=%s parameter_id=%u begin_value_end=%d value_events=%zu moved=%d before=%.6f after=%.6f\n",
            test.name, static_cast<unsigned>(host_id), receipt ? 1 : 0, value_count,
            moved ? 1 : 0, before_value, after_value);
        passed &= receipt && moved;
      }
      // Exercise one real performance-page popup selection.  The opener and
      // generated menu item use live RmlUi geometry; this is intentionally
      // separate from the calibrated knob drags above.
      const bool performance_page_ready = click_performance_page(window);
      if (performance_page_ready) {
        [[NSRunLoop currentRunLoop]
            runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
      }
      if (performance_page_ready &&
          mouse_click(window, 257.5, 165.5)) {
        [[NSRunLoop currentRunLoop]
            runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.15]];
        const auto combo_id = nodal_probe_host_id("perf_midi_channel_a");
        Float32 combo_before = 0.0f, combo_after = 0.0f;
        (void)AudioUnitGetParameter(unit, combo_id, kAudioUnitScope_Global, 0,
                                     &combo_before);
        event_listener->clear();
        const bool selected = mouse_click(window, 157.0, 214.0);
        [[NSRunLoop currentRunLoop]
            runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
        (void)AudioUnitGetParameter(unit, combo_id, kAudioUnitScope_Global, 0,
                                     &combo_after);
        std::size_t combo_values = 0;
        const bool combo_receipt = selected && ordered_automation_receipt(
            event_listener->snapshot(), combo_id, combo_values);
        const bool combo_moved = combo_after != combo_before;
        std::printf("AU_AUTOMATION_RECEIPT parameter=PerfMidiChannelA parameter_id=%u begin_value_end=%d value_events=%zu moved=%d before=%.6f after=%.6f\n",
                     static_cast<unsigned>(combo_id), combo_receipt ? 1 : 0,
                     combo_values, combo_moved ? 1 : 0, combo_before, combo_after);
        passed &= combo_receipt && combo_moved;
      } else {
        passed = false;
      }
      if (click_main_page(window)) {
        [[NSRunLoop currentRunLoop]
            runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.2]];
        const auto button_id = nodal_probe_host_id("sync");
        // Sync is authored inside page_1_main (document offset 60,60) at
        // page x=888..958, y=602..672, with a buttonhittest at local
        // (0,20) 220x50. In document space that pill is x=948..1168,
        // y=682..732. RingMod sits 37dp above it (document x=948..1018,
        // y=625..695), so the probe uses the pill centre to the right of
        // RingMod's sprite: only Sync owns that point. Click twice so the
        // receipt proves the toggle both sets and restores the parameter.
        // RingMod's pill is the same 220x50 shape 37dp higher (document
        // x=948..1168, y=645..695); its centre (1058,670) lies outside Sync's
        // sprite and pill, so only RingMod owns it. Each click must move its
        // own parameter and leave the other one untouched.
        const auto ring_id = nodal_probe_host_id("ring_mod");
        struct PillClick {
          const char* name;
          AudioUnitParameterID id;
          AudioUnitParameterID peer;
          double x, y;
        };
        const PillClick pills[] = {{"sync", button_id, ring_id, 1058.0, 707.0},
                                   {"ring_mod", ring_id, button_id, 1058.0, 670.0}};
        for (const auto& pill : pills) {
          for (int pass = 0; pass < 2; ++pass) {
            Float32 before = 0.0f, after = 0.0f, peer_before = 0.0f, peer_after = 0.0f;
            (void)AudioUnitGetParameter(unit, pill.id, kAudioUnitScope_Global, 0, &before);
            (void)AudioUnitGetParameter(unit, pill.peer, kAudioUnitScope_Global, 0, &peer_before);
            event_listener->clear();
            const bool clicked = mouse_click(window, pill.x, pill.y);
            [[NSRunLoop currentRunLoop]
                runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
            (void)AudioUnitGetParameter(unit, pill.id, kAudioUnitScope_Global, 0, &after);
            (void)AudioUnitGetParameter(unit, pill.peer, kAudioUnitScope_Global, 0, &peer_after);
            std::size_t values = 0;
            const bool receipt = clicked && ordered_automation_receipt(event_listener->snapshot(), pill.id, values);
            const bool moved = after != before;
            const bool peer_unchanged = peer_after == peer_before;
            std::printf("AU_AUTOMATION_RECEIPT parameter=%s pass=%d parameter_id=%u begin_value_end=%d value_events=%zu moved=%d peer_unchanged=%d before=%.6f after=%.6f\n",
                         pill.name, pass, static_cast<unsigned>(pill.id), receipt ? 1 : 0, values,
                         moved ? 1 : 0, peer_unchanged ? 1 : 0, before, after);
            passed &= receipt && moved && peer_unchanged;
          }
        }
        // Toggle buttons under duplicated event delivery (see
        // mouse_click_duplicated). Each click must move only its own
        // parameter, once. A choice button (POLY) is the delivery control: it
        // is idempotent, so duplicated presses cannot hide a change there.
        struct ToggleClick {
          const char* name;
          double x, y;  // authored document coordinates of the pill centre
        };
        // Pill centres: Sync/RingMod (page 888,602 / 888,565 + offset 60,60
        // + pill 110,45), Distortion (page 1954,705 + offset + pill 110,45),
        // Unison (body 857,881 + pill 95,45).
        const ToggleClick toggles[] = {{"sync", 1058.0, 707.0},
                                       {"ring_mod", 1058.0, 670.0},
                                       {"distortion", 2124.0, 810.0},
                                       {"unison", 952.0, 926.0}};
        for (const auto& toggle : toggles) {
          for (int pass = 0; pass < 2; ++pass) {
            Float32 before[4] = {}, after[4] = {};
            for (int i = 0; i < 4; ++i)
              (void)nodal_probe_get(unit, toggles[i].name, before[i]);
            const bool clicked = mouse_click_duplicated(window, toggle.x, toggle.y);
            [[NSRunLoop currentRunLoop]
                runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.15]];
            bool own_moved = false, peers_unchanged = true;
            for (int i = 0; i < 4; ++i) {
              (void)nodal_probe_get(unit, toggles[i].name, after[i]);
              if (&toggles[i] == &toggle) own_moved = after[i] != before[i];
              else peers_unchanged &= after[i] == before[i];
            }
            const auto self = static_cast<int>(&toggle - toggles);
            std::printf("AU_DUPLICATED_CLICK parameter=%s pass=%d moved=%d peers_unchanged=%d before=%.0f after=%.0f\n",
                        toggle.name, pass, own_moved ? 1 : 0, peers_unchanged ? 1 : 0,
                        before[self], after[self]);
            passed &= clicked && own_moved && peers_unchanged;
          }
        }
        // The two horizontal LFO Sync range inputs are also direct children
        // of page_1_main: LFO1 at page (500,2) and LFO2 at page (352,269),
        // both 140x40. Drag each across its full track in both directions.
        struct RangeCase { const char* name; double left, top, width, height; };
        const RangeCase ranges[] = {
            {"perf_lfo1_sync_a", 560.0, 62.0, 140.0, 40.0},
            {"perf_lfo2_sync_a", 412.0, 329.0, 140.0, 40.0},
        };
        for (const auto& range : ranges) {
          const auto range_id = nodal_probe_host_id(range.name);
          for (int pass = 0; pass < 2; ++pass) {
            Float32 before = 0.0f, after = 0.0f;
            (void)AudioUnitGetParameter(unit, range_id, kAudioUnitScope_Global, 0, &before);
            const bool increase = before < 3.5f;
            std::vector<Float32> samples;
            [[NSRunLoop currentRunLoop]
                runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
            const auto pixels_before = region_hash(window, range.left, range.top,
                                                   range.width, range.height);
            event_listener->clear();
            const bool dragged = range_id != 0 && drag_range_track(
                window, unit, range_id, range.left, range.top, range.width,
                range.height, increase, samples);
            [[NSRunLoop currentRunLoop]
                runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
            (void)AudioUnitGetParameter(unit, range_id, kAudioUnitScope_Global, 0, &after);
            [[NSRunLoop currentRunLoop]
                runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.15]];
            const auto pixels_after = region_hash(window, range.left, range.top,
                                                  range.width, range.height);
            if (const char* dump = std::getenv("PULP_AU_RANGE_DUMP_DIR")) {
              const auto path = std::string(dump) + "/" + range.name + "-pass" +
                                std::to_string(pass) + "-after.png";
              (void)capture_window(window, path.c_str());
            }
            // The thumb must visibly move: the parameter alone moving while
            // the slider stays put is the failure Logic users saw.
            const bool thumb_moved = pixels_before != 0 && pixels_after != 0 &&
                                     pixels_before != pixels_after;
            std::size_t values = 0;
            const bool receipt = dragged && ordered_automation_receipt(
                event_listener->snapshot(), range_id, values);
            const bool monotonic = monotonic_samples(samples, increase);
            const bool moved = increase ? after > before : after < before;
            std::string trail;
            for (const auto sample : samples) {
              if (!trail.empty()) trail += ',';
              trail += std::to_string(static_cast<int>(std::lround(sample)));
            }
            std::printf("AU_RANGE_DRAG parameter=%s pass=%d direction=%s samples=%s\n",
                        range.name, pass, increase ? "increase" : "decrease",
                        trail.c_str());
            std::printf("AU_AUTOMATION_RECEIPT parameter=%s pass=%d parameter_id=%u begin_value_end=%d value_events=%zu moved=%d monotonic=%d thumb_moved=%d before=%.6f after=%.6f\n",
                        range.name, pass, static_cast<unsigned>(range_id),
                        receipt ? 1 : 0, values, moved ? 1 : 0,
                        monotonic ? 1 : 0, thumb_moved ? 1 : 0, before, after);
            passed &= receipt && moved && monotonic && thumb_moved;
          }
        }
      } else {
        passed = false;
      }
      event_listener->dispose();
      [window close]; [view_factory release];
      AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
      AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
      if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
      if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
      dlclose(handle);
      std::printf("AU_AUTOMATION_RESULT PASS=%d\n", passed ? 1 : 0);
      return passed ? 0 : 1;
    }
    if (knob_drag) {
      Float32 knob_before = 0.0f, knob_after = 0.0f;
      if (!click_main_page(window) ||
          !nodal_probe_get(unit, "lfo1_level", knob_before) ||
          !drag_main_knob(window, 508.0, 88.0, knob_before > 63.5f))
        return fail("knob_drag");
      pump_silent(unit, 16);
      if (!nodal_probe_get(unit, "lfo1_level", knob_after))
        return fail("knob_readback");
      knob_changed = std::abs(knob_after - knob_before) > 0.001f;
      std::printf("AU_KNOB_DRAG changed=%d before=%.6f after=%.6f\n",
                  knob_changed ? 1 : 0, knob_before, knob_after);
    }
    if (reported_knobs) {
      struct ReportedKnob { const char* id; double x, y; };
      // Original n2xTrancy.rml knob positions, relative to page_1_main.
      const ReportedKnob cases[] = {
          {"lfo1_level", 508, 88}, {"arp_range", 508, 350},
          {"mod_env_level", 508, 619}, {"filter_env_attack", 1344, 377},
      };
      knob_changed = true;
      for (const auto& test : cases) {
        const auto* host = nodal_probe_host_parameter(test.id);
        if (!host) return fail("reported_knob_missing");
        Float32 before_value = 0, after_value = 0;
        if (!nodal_probe_get(unit, host, before_value)) return fail("reported_knob_before");
        const bool decrease = before_value > 63.5f;
        if (!drag_main_knob(window, test.x, test.y, decrease))
          return fail("reported_knob_drag");
        pump_silent(unit, 16);
        if (!nodal_probe_get(unit, host, after_value)) return fail("reported_knob_after");
        const bool moved = std::isfinite(after_value) &&
            (decrease ? after_value < before_value : after_value > before_value);
        std::printf("AU_REPORTED_KNOB id=%s before=%.3f after=%.3f moved=%d\n",
                    test.id, before_value, after_value, moved ? 1 : 0);
        if (!moved) return fail("reported_knob_unchanged_or_wrong_direction");
      }
    }
    if (footer_knobs) {
      Float32 portamento_before = 0.0f, detune_before = 0.0f;
      Float32 portamento_after = 0.0f, detune_after = 0.0f;
      if (!nodal_probe_get(unit, "portamento", portamento_before) ||
          !nodal_probe_get(unit, "perf_unison_detune", detune_before) ||
          !drag_footer_knob(window, 771.0) || !drag_footer_knob(window, 948.0))
        return fail("footer_drag");
      pump_silent(unit, 16);
      if (!nodal_probe_get(unit, "portamento", portamento_after) ||
          !nodal_probe_get(unit, "perf_unison_detune", detune_after))
        return fail("footer_readback");
      knob_changed = portamento_after > portamento_before &&
                     detune_after > detune_before;
      std::printf("AU_FOOTER_KNOBS page=%s changed=%d portamento=%.3f->%.3f detune=%.3f->%.3f\n",
                  footer_browser ? "browser" : "performance", knob_changed ? 1 : 0,
                  portamento_before, portamento_after, detune_before, detune_after);
      struct FooterCase { const char* id; double x, y; float first, alternate; int alternate_row; };
      const FooterCase cases[] = {
          {"voice_mode", 518, 927, 2, 0, 2},
          {"unison", 857, 881, 1, 0, 0},
          {"octave_shift", 1053, 938, 0, 4, 4},
          {"modwheel_dest", 1222, 938, 4, 1, 4},
          {"auto", 685, 1071, 1, 0, 0},
      };
      for (const auto& test : cases) {
        const auto* host = nodal_probe_host_parameter(test.id);
        if (!host) return fail("footer_parameter_missing");
        // Exercise both directions, including toggle-off and alternate rows.
        for (int transition = 0; transition < 2; ++transition) {
          Float32 before_value = 0, after_value = 0;
          if (!nodal_probe_get(unit, host, before_value)) return fail("footer_choice_before");
          const bool alternate = std::abs(before_value - test.first) < 0.001f;
          const float expected = alternate ? test.alternate : test.first;
          const int row = alternate ? test.alternate_row : 0;
          // Click the label inside the authored pill, outside the LED paint box.
          if (!mouse_click(window, test.x + 110, test.y + 34.5 + row * 37))
            return fail("footer_choice_click");
          pump_silent(unit, 16);
          if (!nodal_probe_get(unit, host, after_value)) return fail("footer_choice_after");
          std::printf("AU_FOOTER_CHOICE page=%s id=%s before=%.3f after=%.3f expected=%.3f\n",
                      footer_browser ? "browser" : "performance", test.id,
                      before_value, after_value, expected);
          if (std::abs(after_value - expected) > 0.001f)
            return fail("footer_choice_unchanged_or_wrong");
        }
      }
      if (!capture_window(window, std::getenv("PULP_AU_BROWSER_CAPTURE_FOOTER_PATH")))
        return fail("footer_capture");
    }
    Bytes after = class_info(unit);
    const auto params_after = host_parameters(unit);
    dump_bytes("primary-after.plist", after);
    const char* expected_sysex = std::getenv("PULP_AU_BROWSER_EXPECT_SYSEX_PATH");
    const bool payload_matches = selected_program_matches_class_info(after, expected_sysex);
    const bool changed = !after.empty() && after != before;
    std::size_t changed_params = 0;
    if (params_before.size() == params_after.size()) {
      for (std::size_t i = 0; i < params_before.size(); ++i)
        changed_params += std::abs(params_before[i] - params_after[i]) > 0.001f;
    }
    if (reported_knobs) {
      if (params_before.size() != params_after.size() || changed_params != 4)
        return fail("reported_knob_changed_parameter_count");
      for (std::size_t i = 0; i < params_before.size(); ++i) {
        if (params_before[i] == params_after[i]) continue;
        if (i != host_parameter_index("lfo1_level") && i != host_parameter_index("arp_range") &&
            i != host_parameter_index("mod_env_level") &&
            i != host_parameter_index("filter_env_attack"))
          return fail("reported_knob_changed_unrelated_parameter");
      }
    }
    const Bytes peer_after = class_info(peer);
    const auto peer_params_after = host_parameters(peer);
    // The serialized emulator blob contains runtime voice/clock bytes that
    // may advance while the other instance is rendered. Host parameters are
    // the stable isolation contract: a gesture in the primary must not alter
    // the peer's automatable controls.
    peer_unchanged = peer_params_before == peer_params_after;
    if (std::getenv("PULP_AU_BROWSER_DIAG")) {
      // which host parameters moved in the primary and in the peer, with their values
      for (int side = 0; side < 2; ++side) {
        const auto& b = side ? peer_params_before : params_before;
        const auto& a = side ? peer_params_after : params_after;
        for (std::size_t i = 0; i < b.size() && i < a.size() && i < pulp_importer_native_nodal::kNodalHostSurface.size(); ++i)
          if (b[i] != a[i])
            std::printf("AU_BROWSER_DIAG %s param=%u name=%.*s before=%.6f after=%.6f\n", side ? "peer" : "primary",
                        static_cast<unsigned>(pulp_importer_native_nodal::kNodalHostSurface[i].id),
                        static_cast<int>(pulp_importer_native_nodal::kNodalHostSurface[i].name.size()),
                        pulp_importer_native_nodal::kNodalHostSurface[i].name.data(), b[i], a[i]);
      }
    }
    dump_bytes("peer-after.plist", peer_after);

    AudioUnit fresh = nullptr;
    bool restored = false; double energy = 0.0;
    if (ok(AudioComponentInstanceNew(comp, &fresh), "fresh_instance")) {
      if (configure(fresh)) {
        restored = restore_class_info(fresh, after);
        if (restored) restored = class_info(fresh) == after;
        // The dropdown deliberately moves Slot A from MIDI channel 1 to 2.
        // Exercise the restored routing with a note on the selected channel.
        if (restored) energy = render_note(fresh, perf_dropdown ? 1u : 0u);
      }
    }
    const bool expected_change = perf_dropdown || footer_knobs ||
        (!no_click && !nav_only && !perf_only);
    const bool require_param_change = std::getenv("PULP_AU_BROWSER_REQUIRE_PARAM_CHANGE") != nullptr;
    // Main contributes 68 controls. Performance MIDI Channel A is the first
    // Performance control, AU parameter 168. Require channel 2 (zero-based 1),
    // matching both the clicked row and the subsequent audio probe.
    const auto midi_channel_a = host_parameter_index("perf_midi_channel_a");
    const bool dropdown_value_ok = !perf_dropdown ||
        (params_before.size() > midi_channel_a && params_after.size() > midi_channel_a &&
         std::abs(params_before[midi_channel_a]) < 0.001f &&
         std::abs(params_after[midi_channel_a] - 1.0f) < 0.001f);
    // With the patch-manager browser, a clicked row must also be on the device.
    const bool browser_row_clicked = !no_click && !nav_only && !perf_only && !perf_dropdown &&
        !footer_knobs && !reported_knobs && !automation_events && !knob_drag;
    const bool pm_device_ok = !pm_probe::g_active || !browser_row_clicked ||
        pm_probe::device_holds_selection();
    if (pm_probe::g_active)
      std::printf("AU_BROWSER_PM device_holds_selection=%d row_clicked=%d\n",
                  pm_device_ok ? 1 : 0, browser_row_clicked ? 1 : 0);
    const bool result_pass = (changed == expected_change) && peer_unchanged && pm_device_ok &&
                             payload_matches && dropdown_value_ok &&
                             (!require_param_change || (expected_change && changed_params > 0)) &&
                             (!(knob_drag || footer_knobs || reported_knobs) || knob_changed) &&
                             (no_click || nav_only || perf_only || (restored && energy > 0.0));
    std::printf("AU_BROWSER_RESULT PASS=%d class_info_before=%zu class_info_after=%zu changed=%d expected_change=%d row=%d changed_host_params=%zu payload_matches=%d dropdown_value_ok=%d peer_unchanged=%d fresh_restore=%d note_energy=%.6f\n",
        result_pass ? 1 : 0,
        before.size(), after.size(), changed ? 1 : 0, expected_change ? 1 : 0, selected_row, changed_params, payload_matches ? 1 : 0, dropdown_value_ok ? 1 : 0, peer_unchanged ? 1 : 0,
        restored ? 1 : 0, energy);
    if (fresh) { AudioUnitUninitialize(fresh); AudioComponentInstanceDispose(fresh); }
    AudioUnitUninitialize(peer); AudioComponentInstanceDispose(peer);
    AudioUnitUninitialize(unit); AudioComponentInstanceDispose(unit);
    [window close]; [view_factory release];
    if (info.mCocoaAUViewBundleLocation) CFRelease(info.mCocoaAUViewBundleLocation);
    if (info.mCocoaAUViewClass[0]) CFRelease(info.mCocoaAUViewClass[0]);
    dlclose(handle);
    return result_pass ? 0 : 1;
  }
}
