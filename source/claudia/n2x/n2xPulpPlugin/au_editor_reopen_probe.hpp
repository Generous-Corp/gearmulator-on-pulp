#pragma once

// Editor reopen receipt for the AU v2 Cocoa editor.
//
// Hosts (Logic among them) keep a closed editor's NSView alive after the
// window closes and ask the view factory for a fresh view on the next open.
// This probe reproduces that flow against a loaded component and requires
// every newly created editor to paint real content within a deadline:
//
//   reopen   close and reopen on the same AU instance, several cycles, with
//            every closed view still retained (as the host keeps it);
//   peer     a second AU instance opens its own editor while the first
//            instance's editor is still open in another window;
//   reclaim  clicking the first instance's editor makes it live again.
//
// "Painted" means the window capture is not flat and matches the first
// editor's own capture closely. The same check is run on an empty window of
// the same size first and must fail; otherwise the instrument cannot tell a
// blank editor from a painted one and the receipt is refused.

#include "../../../framework/pulp/pulpUiLib/testWindowOffscreen.h"  // GM_PULP_TEST_WINDOWS_OFFSCREEN=1 places every window beyond the displays
#include <CoreGraphics/CoreGraphics.h>
#include <objc/runtime.h>

extern "C" id objc_initWeak(id*, id);
extern "C" id objc_loadWeakRetained(id*);
extern "C" void objc_destroyWeak(id*);

#include <algorithm>
#include "probe_window_capture.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

struct ReopenPixels {
  static constexpr int kWidth = 96;
  static constexpr int kHeight = 51;
  std::vector<float> luma;
  bool valid = false;
};

// Downsample the window's own pixels to a small grey image. Averaging over
// ~12x12 source pixels makes the comparison insensitive to LED and caret
// animation while a blank or wrong editor still differs everywhere.
ReopenPixels reopen_sample(NSWindow* window) {
  ReopenPixels out;
  CGImageRef image = probe_capture::window_image(window);
  if (!image) return out;
  std::vector<unsigned char> grey(ReopenPixels::kWidth * ReopenPixels::kHeight);
  CGColorSpaceRef space = CGColorSpaceCreateDeviceGray();
  CGContextRef context = CGBitmapContextCreate(grey.data(), ReopenPixels::kWidth,
      ReopenPixels::kHeight, 8, ReopenPixels::kWidth, space, kCGImageAlphaNone);
  CGColorSpaceRelease(space);
  if (context) {
    CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
    CGContextDrawImage(context, CGRectMake(0, 0, ReopenPixels::kWidth, ReopenPixels::kHeight), image);
    CGContextRelease(context);
    out.luma.reserve(grey.size());
    for (const auto value : grey) out.luma.push_back(static_cast<float>(value) / 255.0f);
    out.valid = true;
  }
  CGImageRelease(image);
  return out;
}

float reopen_range(const ReopenPixels& pixels) {
  if (!pixels.valid || pixels.luma.empty()) return 0.0f;
  const auto [low, high] = std::minmax_element(pixels.luma.begin(), pixels.luma.end());
  return *high - *low;
}

float reopen_difference(const ReopenPixels& a, const ReopenPixels& b) {
  if (!a.valid || !b.valid || a.luma.size() != b.luma.size() || a.luma.empty()) return 1.0f;
  double sum = 0.0;
  for (std::size_t i = 0; i < a.luma.size(); ++i) sum += std::abs(a.luma[i] - b.luma[i]);
  return static_cast<float>(sum / static_cast<double>(a.luma.size()));
}

// A painted editor has real contrast and agrees with the reference editor.
// Thresholds: the reference panel spans most of the grey range, a blank
// host surface spans none of it, and two paints of the same default patch
// differ by well under 2% mean luma.
bool reopen_painted(const ReopenPixels& pixels, const ReopenPixels& reference,
                    float* difference = nullptr) {
  const float diff = reopen_difference(pixels, reference);
  if (difference) *difference = diff;
  return pixels.valid && reopen_range(pixels) > 0.25f && diff < 0.04f;
}

double reopen_now() {
  return std::chrono::duration<double>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Pump the run loop until the window paints like the reference, or the
// deadline passes. Returns the elapsed milliseconds (from attach to the first
// matching capture), or a negative value.
double reopen_wait_painted(NSWindow* window, const ReopenPixels& reference,
                           double deadline_s, float* last_difference) {
  const double start = reopen_now();
  while (reopen_now() - start < deadline_s) {
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    if (reopen_painted(reopen_sample(window), reference, last_difference))
      return (reopen_now() - start) * 1000.0;
  }
  return -1.0;
}

NSWindow* reopen_window(NSRect frame) {
  NSWindow* window = [[NSWindow alloc] initWithContentRect:frame
      styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
  [window setReleasedWhenClosed:NO];
  [window orderFront:nil];
  return window;
}

NSView* reopen_make_editor(Class factory_class, AudioUnit unit, NSSize size) {
  NSView* editor = nil;
  @autoreleasepool {
    id<AUCocoaUIBase> factory = [[factory_class alloc] init];
    editor = [[factory uiViewForAudioUnit:unit withSize:NSMakeSize(840, 442)] retain];
    [factory release];
  }
  if (editor) [editor setFrameSize:size];
  return editor;
}

// `window` already holds the first editor of `unit`. Every editor this probe
// creates stays retained until the end, which is what keeps the old view's
// RmlUi session alive in a real host after its window closes.
bool run_editor_reopen_probe(NSWindow* window, Class factory_class, AudioUnit unit,
                             AudioUnit peer, double deadline_s) {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  const NSSize size = window.contentView.bounds.size;
  const float settle_deadline = 3.0f;
  ReopenPixels reference;
  for (double start = reopen_now(); reopen_now() - start < settle_deadline;) {
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
    reference = reopen_sample(window);
    if (reopen_range(reference) > 0.25f) break;
  }
  if (reopen_range(reference) <= 0.25f) {
    std::printf("AU_EDITOR_REOPEN PASS=0 reason=first_editor_blank\n");
    return false;
  }

  // Negative control: the identical check on an empty window must fail.
  NSWindow* control = reopen_window(NSMakeRect(0, 500, size.width, size.height));
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
  float control_difference = 0.0f;
  const bool control_passed = reopen_painted(reopen_sample(control), reference, &control_difference);
  [control close];
  [control release];
  std::printf("AU_EDITOR_REOPEN_CONTROL blank_window_painted=%d difference=%.4f\n",
              control_passed ? 1 : 0, control_difference);
  if (control_passed) {
    std::printf("AU_EDITOR_REOPEN PASS=0 reason=control_cannot_fail\n");
    return false;
  }

  NSMutableArray* retained = [[NSMutableArray alloc] init];
  [retained addObject:window.contentView];
  bool passed = true;
  constexpr int kCycles = 3;
  for (int cycle = 1; cycle <= kCycles; ++cycle) {
    // Close: the host swaps the editor out of its window and keeps it.
    [window setContentView:[[[NSView alloc] initWithFrame:NSMakeRect(0, 0, size.width, size.height)] autorelease]];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
    const double created_at = reopen_now();
    NSView* editor = reopen_make_editor(factory_class, unit, size);
    const double create_ms = (reopen_now() - created_at) * 1000.0;
    if (!editor) {
      std::printf("AU_EDITOR_REOPEN PASS=0 reason=editor_missing cycle=%d\n", cycle);
      [retained release];
      return false;
    }
    [retained addObject:editor];
    [editor release];
    [window setContentView:editor];
    float difference = 1.0f;
    const double open_ms = reopen_wait_painted(window, reference, deadline_s, &difference);
    std::printf("AU_EDITOR_REOPEN cycle=%d painted=%d create_ms=%.1f paint_ms=%.1f difference=%.4f\n",
                cycle, open_ms >= 0 ? 1 : 0, create_ms, open_ms, difference);
    passed &= open_ms >= 0;
  }

  // A second instance opens its own editor while the first stays open.
  NSWindow* peer_window = reopen_window(NSMakeRect(size.width + 20, 0, size.width, size.height));
  NSView* peer_editor = reopen_make_editor(factory_class, peer, size);
  bool peer_passed = false;
  if (peer_editor) {
    [retained addObject:peer_editor];
    [peer_editor release];
    [peer_window setContentView:peer_editor];
    float difference = 1.0f;
    const double open_ms = reopen_wait_painted(peer_window, reference, deadline_s, &difference);
    peer_passed = open_ms >= 0;
    std::printf("AU_EDITOR_REOPEN peer painted=%d open_ms=%.1f difference=%.4f\n",
                peer_passed ? 1 : 0, open_ms, difference);
  }
  passed &= peer_passed;

  // Informational: what the first instance's window shows once the peer is
  // live, before and after the host asks it to redraw.
  float primary_difference = 1.0f;
  const bool primary_kept = reopen_painted(reopen_sample(window), reference, &primary_difference);
  [window.contentView setNeedsDisplay:YES];
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
  float exposed_difference = 1.0f;
  const bool primary_exposed = reopen_painted(reopen_sample(window), reference, &exposed_difference);
  (void)capture_window(window, std::getenv("PULP_AU_EDITOR_REOPEN_EXPOSED_PATH"));
  std::printf("AU_EDITOR_REOPEN primary_while_peer_live kept=%d difference=%.4f after_expose=%d difference=%.4f\n",
              primary_kept ? 1 : 0, primary_difference, primary_exposed ? 1 : 0, exposed_difference);

  // Reclaim: a click in the first instance's editor makes it live again.
  // (12, 12) in the authored 2275x1197 document is panel border, not a control.
  bool reclaim_passed = mouse_click(window, 12.0, 12.0);
  [window.contentView setNeedsDisplay:YES];
  float reclaim_difference = 1.0f;
  const double reclaim_ms = reclaim_passed
      ? reopen_wait_painted(window, reference, deadline_s, &reclaim_difference) : -1.0;
  reclaim_passed = reclaim_ms >= 0;
  std::printf("AU_EDITOR_REOPEN reclaim painted=%d open_ms=%.1f difference=%.4f\n",
              reclaim_passed ? 1 : 0, reclaim_ms, reclaim_difference);
  passed &= reclaim_passed;

  [peer_window setContentView:[[[NSView alloc] initWithFrame:NSMakeRect(0, 0, size.width, size.height)] autorelease]];
  [peer_window close];
  [peer_window release];
  const unsigned long retained_views = static_cast<unsigned long>(retained.count);
  [retained release];
  std::printf("AU_EDITOR_REOPEN PASS=%d cycles=%d peer=%d reclaim=%d retained_views=%lu\n",
              passed ? 1 : 0, kCycles, peer_passed ? 1 : 0, reclaim_passed ? 1 : 0,
              retained_views);
  return passed;
}

// Orphaned editor: hosts can keep an editor view after disposing its AU
// instance. Dispose the instance while its editor stays in a window, then
// repaint and drive pointer, wheel and key input at the view. The process
// must survive, and the window must show a neutral panel (low contrast)
// rather than the stale editor. The live editor's own capture before the
// dispose is the control that the same contrast check passes on a real panel.
bool run_editor_orphan_probe(NSWindow* window, AudioUnit unit) {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.5]];
  const float live_range = reopen_range(reopen_sample(window));
  NSView* editor = [window.contentView retain];
  AudioUnitUninitialize(unit);
  AudioComponentInstanceDispose(unit);
  std::printf("AU_EDITOR_ORPHAN disposed live_range=%.3f\n", live_range);
  [editor setNeedsDisplay:YES];
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
  // Pointer, drag, hover, wheel and key input over controls and panel.
  for (const auto& point : {std::pair{624.5, 204.5}, std::pair{1750.0, 930.75},
                            std::pair{1931.0, 930.75}, std::pair{2260.0, 1185.0}}) {
    (void)mouse_click(window, point.first, point.second);
    (void)drag_main_knob(window, point.first, point.second, false);
    const CGFloat scale = authored_scale(window);
    const NSPoint p = NSMakePoint(point.first * scale,
                                  window.contentView.bounds.size.height - point.second * scale);
    NSEvent* move = [NSEvent mouseEventWithType:NSEventTypeMouseMoved location:p modifierFlags:0
        timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil
        eventNumber:next_synthetic_event_number() clickCount:0 pressure:0.0];
    if (move) [window sendEvent:move];
    CGEventRef wheel = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitPixel, 2, -40, 0);
    if (wheel) {
      CGEventSetLocation(wheel, NSPointToCGPoint([window convertPointToScreen:p]));
      NSEvent* scroll = [NSEvent eventWithCGEvent:wheel];
      if (scroll) [editor scrollWheel:scroll];
      CFRelease(wheel);
    }
    NSEvent* key = [NSEvent keyEventWithType:NSEventTypeKeyDown location:p modifierFlags:0
        timestamp:next_synthetic_timestamp() windowNumber:window.windowNumber context:nil
        characters:@"\x1b" charactersIgnoringModifiers:@"\x1b" isARepeat:NO keyCode:53];
    if (key) [window sendEvent:key];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
  }
  // Keep the host's frame clock, timers and repaints running for a while,
  // as a DAW does with an open window whose instance is gone.
  for (int i = 0; i < 30; ++i) {
    [editor setNeedsDisplay:YES];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
  }
  const float orphan_range = reopen_range(reopen_sample(window));
  (void)capture_window(window, std::getenv("PULP_AU_EDITOR_ORPHAN_CAPTURE_PATH"));
  // Close: the host drops the editor last, after the instance is gone.
  [window setContentView:[[[NSView alloc] initWithFrame:editor.frame] autorelease]];
  [editor release];
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
  const bool control = live_range > 0.25f;
  const bool neutral = orphan_range < 0.1f;
  const bool passed = control && neutral;
  std::printf("AU_EDITOR_ORPHAN PASS=%d live_range=%.3f orphan_range=%.3f\n", passed ? 1 : 0,
              live_range, orphan_range);
  return passed;
}

// Diagnostic (PULP_AU_DEALLOC_TRACE=1): log every retain and release of one
// object with the caller frames, to find who keeps an editor view alive.
id g_trace_target = nil;
IMP g_original_retain = nullptr;
IMP g_original_release = nullptr;
void trace_frames(const char* what, id self) {
  NSArray<NSString*>* frames = [NSThread callStackSymbols];
  std::printf("AU_DEALLOC_TRACE %s rc=%lu\n", what, static_cast<unsigned long>([self retainCount]));
  for (NSUInteger i = 2; i < std::min<NSUInteger>(frames.count, 9); ++i)
    std::printf("    %s\n", frames[i].UTF8String);
}
id traced_retain(id self, SEL cmd) {
  if (self == g_trace_target) trace_frames("retain", self);
  return reinterpret_cast<id (*)(id, SEL)>(g_original_retain)(self, cmd);
}
void traced_release(id self, SEL cmd) {
  if (self == g_trace_target) trace_frames("release", self);
  reinterpret_cast<void (*)(id, SEL)>(g_original_release)(self, cmd);
}
void trace_object(id object) {
  if (!std::getenv("PULP_AU_DEALLOC_TRACE")) return;
  g_trace_target = object;
  Class cls = object_getClass(object);
  // Add overrides on the object's own class so other NSViews are unaffected.
  Method retain = class_getInstanceMethod(cls, @selector(retain));
  Method release = class_getInstanceMethod(cls, @selector(release));
  g_original_retain = method_getImplementation(retain);
  g_original_release = method_getImplementation(release);
  if (!class_addMethod(cls, @selector(retain), reinterpret_cast<IMP>(traced_retain), "@@:"))
    method_setImplementation(retain, reinterpret_cast<IMP>(traced_retain));
  if (!class_addMethod(cls, @selector(release), reinterpret_cast<IMP>(traced_release), "v@:"))
    method_setImplementation(release, reinterpret_cast<IMP>(traced_release));
}

// Editor deallocation around an instance dispose. A host frees a retained
// editor view eventually, either after disposing the instance or before it.
// Both orders must free the view (the dealloc path actually runs) without
// touching the disposed processor. `dispose_first` picks the order.
bool run_editor_dealloc_probe(Class factory_class, AudioUnit unit, NSSize size,
                              bool dispose_first) {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  const char* order = dispose_first ? "dispose_then_release" : "release_then_dispose";
  NSWindow* window = reopen_window(NSMakeRect(40, 40, size.width, size.height));
  NSView* editor = reopen_make_editor(factory_class, unit, size);  // +1
  if (!editor) {
    std::printf("AU_EDITOR_DEALLOC order=%s PASS=0 reason=editor_missing\n", order);
    return false;
  }
  id weak = nil;
  objc_initWeak(&weak, editor);
  trace_object(editor);
  @autoreleasepool { [window setContentView:editor]; }
  // Every pump drains its own autorelease pool, as a host's event loop
  // does. Pumped from main() without one, AppKit's autoreleases of the view
  // (text input context, display cycle) collect in main()'s outermost pool
  // and keep any closed editor alive until the process exits.
  const auto pump = [](double seconds) {
    @autoreleasepool {
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
    }
  };
  for (int i = 0; i < 10; ++i) {
    [editor setNeedsDisplay:YES];
    pump(0.05);
  }
  float live_range = 0.0f;
  @autoreleasepool { live_range = reopen_range(reopen_sample(window)); }
  const auto pump_with_repaints = [&](double seconds) {
    for (double waited = 0.0; waited < seconds; waited += 0.1) {
      if (NSView* view = [window contentView]) [view setNeedsDisplay:YES];
      pump(0.1);
    }
  };
  const auto release_view = [&] {
    @autoreleasepool {
      [window setContentView:[[[NSView alloc] initWithFrame:NSMakeRect(0, 0, size.width, size.height)] autorelease]];
      [editor release];
      editor = nil;
    }
    pump_with_repaints(0.5);
  };
  const auto dispose = [&] {
    AudioUnitUninitialize(unit);
    AudioComponentInstanceDispose(unit);
    pump_with_repaints(1.0);
  };
  @autoreleasepool {
    if (dispose_first) {
      dispose();
      std::printf("AU_EDITOR_DEALLOC order=%s step=disposed\n", order);
      release_view();
    } else {
      release_view();
      std::printf("AU_EDITOR_DEALLOC order=%s step=released\n", order);
      dispose();
    }
  }
  // AppKit can hold the view briefly after it leaves its window; give the
  // run loop up to 3 s to drop the last reference.
  bool deallocated = false;
  for (int i = 0; i < 30 && !deallocated; ++i) {
    @autoreleasepool {
      id alive = objc_loadWeakRetained(&weak);
      deallocated = alive == nil;
      if (alive && (i % 10) == 0)
        std::printf("AU_EDITOR_DEALLOC order=%s waiting retain_count=%lu\n", order,
                    static_cast<unsigned long>([alive retainCount] - 1));
      [alive release];
    }
    if (!deallocated) pump(0.1);
  }
  objc_destroyWeak(&weak);
  pump_with_repaints(1.0);
  [window close];
  [window release];
  const bool passed = live_range > 0.25f && deallocated;
  std::printf("AU_EDITOR_DEALLOC order=%s PASS=%d live_range=%.3f deallocated=%d\n", order,
              passed ? 1 : 0, live_range, deallocated ? 1 : 0);
  return passed;
}

}  // namespace
