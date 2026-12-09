#include "../../../framework/pulp/pulpUiLib/testWindowOffscreen.h"  // GM_PULP_TEST_WINDOWS_OFFSCREEN=1 places every window beyond the displays
#import <AudioUnit/AUCocoaUIView.h>
#import <AudioToolbox/AudioToolbox.h>
#import <Cocoa/Cocoa.h>

#include "probe_window_capture.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// Standalone AUv2 UI observation tool. No parameter IDs, state decoding, Pulp
// dependency, global input injection, or claim of functional acceptance.
// clang++ -std=c++17 -fno-objc-arc this.mm -framework Cocoa
//   -framework AudioToolbox -framework AudioUnit -framework CoreGraphics
namespace {
using Clock = std::chrono::steady_clock;
const auto epoch = Clock::now();
double seconds() { return std::chrono::duration<double>(Clock::now() - epoch).count(); }
NSString* ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()]; }
bool json(std::ostream& out, NSDictionary* object) {
  NSData* bytes = [NSJSONSerialization dataWithJSONObject:object options:0 error:nil];
  if (!bytes) return false;
  out.write(static_cast<const char*>(bytes.bytes), bytes.length);
  out << '\n';
  out.flush();
  return bool(out);
}
OSType fourcc(const char* s) {
  OSType value = 0;
  for (unsigned i = 0; i < 4; ++i) value = (value << 8) | static_cast<unsigned char>(s[i]);
  return value;
}
bool status(OSStatus result, const char* operation) {
  if (result == noErr) return true;
  std::fprintf(stderr, "AU_UI_OBSERVATION_ERROR operation=%s status=%d\n", operation, int(result));
  return false;
}
void pump(double duration) {
  const double end = seconds() + duration;
  while (seconds() < end)
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:
        std::min(0.002, end - seconds())]];
}

struct Capture {
  bool valid = false, nonflat = false;
  uint64_t hash = 14695981039346656037ull;
  size_t width = 0, height = 0;
  double begin = 0, end = 0;
};
// `crop` is a rectangle of the editor in window points (origin bottom left); empty means the whole window.
Capture capture(NSWindow* window, NSRect crop, const std::filesystem::path& png = {}) {
  Capture result;
  result.begin = seconds();
  CGImageRef image = probe_capture::window_image(window);
  if (image && !NSIsEmptyRect(crop)) {
    const NSSize content = window.contentView.bounds.size;
    const double k = CGImageGetWidth(image) / content.width;
    CGImageRef cropped = CGImageCreateWithImageInRect(image, CGRectIntegral(CGRectMake(crop.origin.x * k,
        (content.height - crop.origin.y - crop.size.height) * k, crop.size.width * k, crop.size.height * k)));
    CGImageRelease(image);
    image = cropped;
  }
  if (image) {
    result.width = CGImageGetWidth(image);
    result.height = CGImageGetHeight(image);
    if (result.width && result.height && result.width <= 8192 && result.height <= 8192) {
      std::vector<unsigned char> pixels(result.width * result.height * 4);
      CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
      CGContextRef bitmap = CGBitmapContextCreate(pixels.data(), result.width, result.height,
          8, result.width * 4, space, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
      CGColorSpaceRelease(space);
      if (bitmap) {
        CGContextDrawImage(bitmap, CGRectMake(0, 0, result.width, result.height), image);
        unsigned low = 765, high = 0;
        for (size_t i = 0; i < pixels.size(); ++i) {
          result.hash = (result.hash ^ pixels[i]) * 1099511628211ull;
          if (i % 4 == 0) {
            unsigned light = unsigned(pixels[i]) + pixels[i + 1] + pixels[i + 2];
            low = std::min(low, light); high = std::max(high, light);
          }
        }
        result.nonflat = high - low > 38;
        result.valid = true;
        CGContextRelease(bitmap);
      }
    }
    if (result.valid && !png.empty()) {
      NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:image];
      NSData* data = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
      result.valid = data && [data writeToFile:ns(png.string()) atomically:YES];
      [rep release];
    }
    CGImageRelease(image);
  }
  result.end = seconds();
  return result;
}
NSString* hash_string(uint64_t hash) {
  return [NSString stringWithFormat:@"%016llx", static_cast<unsigned long long>(hash)];
}

struct Resources {
  // Leave the executable mapped until process exit: AppKit may retain classes
  // and autoreleased instances whose implementations live in that image.
  void* library = nullptr;
  AudioUnit unit = nullptr;
  bool initialized = false;
  NSWindow* window = nil;
  id factory = nil;
  AudioUnitCocoaViewInfo cocoa{};
  std::atomic<bool> stop_audio{false};
  std::atomic<int> render_error{0};
  std::thread audio;
  ~Resources() {
    if (window) {
      [window orderOut:nil];
      [window setContentView:nil];
      [window close];
      [window release];
    }
    [factory release];
    stop_audio = true;
    if (audio.joinable()) audio.join();
    if (initialized) AudioUnitUninitialize(unit);
    if (unit) AudioComponentInstanceDispose(unit);
    if (cocoa.mCocoaAUViewBundleLocation) CFRelease(cocoa.mCocoaAUViewBundleLocation);
    if (cocoa.mCocoaAUViewClass[0]) CFRelease(cocoa.mCocoaAUViewClass[0]);
  }
};
bool start_audio(Resources& resources) {
  constexpr UInt32 frames = 512;
  if (!status(AudioUnitSetProperty(resources.unit, kAudioUnitProperty_MaximumFramesPerSlice,
      kAudioUnitScope_Global, 0, &frames, sizeof(frames)), "maximum_frames")) return false;
  AudioStreamBasicDescription fmt{};
  fmt.mSampleRate = 44100;
  fmt.mFormatID = kAudioFormatLinearPCM;
  fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
  fmt.mBytesPerPacket = fmt.mBytesPerFrame = sizeof(float);
  fmt.mFramesPerPacket = 1; fmt.mChannelsPerFrame = 2; fmt.mBitsPerChannel = 32;
  if (!status(AudioUnitSetProperty(resources.unit, kAudioUnitProperty_StreamFormat,
      kAudioUnitScope_Output, 0, &fmt, sizeof(fmt)), "output_format") ||
      !status(AudioUnitInitialize(resources.unit), "initialize")) return false;
  resources.initialized = true;
  resources.audio = std::thread([&resources] {
    float left[frames]{}, right[frames]{};
    struct { UInt32 count; AudioBuffer buffers[2]; } buffers;
    double sample = 0;
    auto next = Clock::now();
    while (!resources.stop_audio) {
      std::fill_n(left, frames, 0); std::fill_n(right, frames, 0);
      buffers = {2, {{1, sizeof(left), left}, {1, sizeof(right), right}}};
      AudioTimeStamp time{};
      time.mFlags = kAudioTimeStampSampleTimeValid; time.mSampleTime = sample;
      AudioUnitRenderActionFlags flags = 0;
      const auto result = AudioUnitRender(resources.unit, &flags, &time, 0, frames,
          reinterpret_cast<AudioBufferList*>(&buffers));
      if (result != noErr) { resources.render_error = result; break; }
      sample += frames;
      next += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(frames / 44100.0));
      std::this_thread::sleep_until(next);
    }
  });
  return true;
}

int run(int argc, char** argv) {
  if (argc != 7 || std::strlen(argv[3]) != 4 || std::strlen(argv[4]) != 4) {
    std::fprintf(stderr, "usage: probe <exact-AU-executable> <factory-symbol> <subtype-fourcc> <manufacturer-fourcc> <output-dir> <root-fit-margin>\n");
    return 2;
  }
  char* tail = nullptr;
  const double margin = std::strtod(argv[6], &tail);
  if (!tail || *tail || !std::isfinite(margin) || margin <= 0 || margin > 1) return 2;
  if (!std::filesystem::is_regular_file(argv[1]) || !std::filesystem::path(argv[1]).is_absolute()) return 2;
  const std::filesystem::path output = std::filesystem::absolute(argv[5]);
  std::filesystem::create_directories(output);
  // Separate result directories avoid confusing captures from different runs.
  if (std::filesystem::exists(output / "summary.json") || std::filesystem::exists(output / "events.jsonl") ||
      std::filesystem::exists(output / "frames.jsonl")) return 2;
  std::ofstream events(output / "events.jsonl"), frames_file(output / "frames.jsonl");
  if (!events || !frames_file) return 2;
  [NSApplication sharedApplication];
  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
  Resources resources;
  resources.library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!resources.library) { std::fprintf(stderr, "%s\n", dlerror()); return 3; }
  probe_capture::set_library(resources.library);
  auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(resources.library, argv[2]));
  if (!factory) return 3;
  Dl_info loaded{};
  if (!dladdr(reinterpret_cast<const void*>(factory), &loaded) || !loaded.dli_fname ||
      !std::filesystem::equivalent(argv[1], loaded.dli_fname)) {
    std::fprintf(stderr, "AU_UI_OBSERVATION_ERROR factory_image_mismatch\n");
    return 3;
  }
  const std::string loaded_image = std::filesystem::canonical(loaded.dli_fname).string();
  AudioComponentDescription desc{kAudioUnitType_MusicDevice, fourcc(argv[3]), fourcc(argv[4]), 0, 0};
  AudioComponent component = AudioComponentRegister(&desc, CFSTR("Standalone AU UI observation"), 0, factory);
  if (!component || !status(AudioComponentInstanceNew(component, &resources.unit), "instance") ||
      !start_audio(resources)) return 3;
  pump(1.0);
  UInt32 info_size = sizeof(resources.cocoa);
  if (!status(AudioUnitGetProperty(resources.unit, kAudioUnitProperty_CocoaUI,
      kAudioUnitScope_Global, 0, &resources.cocoa, &info_size), "cocoa_ui") ||
      !resources.cocoa.mCocoaAUViewClass[0]) return 3;
  NSBundle* bundle = resources.cocoa.mCocoaAUViewBundleLocation ?
      [NSBundle bundleWithURL:(NSURL*)resources.cocoa.mCocoaAUViewBundleLocation] : nil;
  [bundle load];
  Class cls = NSClassFromString((NSString*)resources.cocoa.mCocoaAUViewClass[0]);
  if (!cls) return 3;
  resources.factory = [[cls alloc] init];
  NSView* editor = [(id<AUCocoaUIBase>)resources.factory uiViewForAudioUnit:resources.unit withSize:NSMakeSize(840, 442)];
  if (!editor || editor.frame.size.width <= 0 || editor.frame.size.height <= 0) return 3;
  const auto size = editor.frame.size;
  resources.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, size.width, size.height)
      styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
  NSWindow* window = resources.window;
  [window setReleasedWhenClosed:NO];
  [window setContentView:editor];
  [window center]; [window makeKeyAndOrderFront:nil]; [window orderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
  [window makeFirstResponder:editor];
  pump(1.0);
  // The editor may not have drawn yet when the window is ordered in (a first capture is then flat): retry for up to
  // PROBE_FIRST_FRAME_WAIT_S seconds (default 5) before giving up, and record how long it took.
  // PROBE_FORCE_FLAT_INITIAL=1 treats every initial capture as flat, standing in for an editor that never draws (the control).
  const char* wait_env = std::getenv("PROBE_FIRST_FRAME_WAIT_S");
  const double first_frame_wait = wait_env ? std::strtod(wait_env, nullptr) : 5.0;
  const bool force_flat = std::getenv("PROBE_FORCE_FLAT_INITIAL") != nullptr;
  const double first_frame_begin = seconds();
  auto baseline = capture(window, NSZeroRect, output / "initial.png");
  if (force_flat) baseline.nonflat = false;
  while ((!baseline.valid || !baseline.nonflat) && seconds() - first_frame_begin < first_frame_wait) {
    pump(0.1);
    baseline = capture(window, NSZeroRect, output / "initial.png");
    if (force_flat) baseline.nonflat = false;
  }
  const double first_frame_s = seconds() - first_frame_begin;
  std::fprintf(stderr, "AU_UI_OBSERVATION initial_frame valid=%d nonflat=%d after_s=%.2f\n", baseline.valid, baseline.nonflat, first_frame_s);
  if (!baseline.valid || !baseline.nonflat) {
    std::ofstream summary(output / "summary.json");
    json(summary, @{@"result":@"CAPTURE_ERROR", @"reason":@"initial capture missing or flat", @"initial_capture_wait_s":@(first_frame_s)});
    return 4;
  }
  const double scale = std::min(size.width / 2275.0, size.height / 1197.0) * margin;
  struct Knob { const char* name; double x, y; };
  constexpr Knob knobs[]{{"lfo1_level",508,88}, {"arp_range",508,350},
      {"mod_env_level",508,619}, {"filter_env_attack",1344,377}};
  NSMutableArray* summaries = [NSMutableArray array];
  bool capture_error = false, input_error = false;
  for (const auto& knob : knobs) {
    const double x = (60 + knob.x) * scale, top = (60 + knob.y) * scale;
    const NSRect local = NSMakeRect(x, size.height - top - 113 * scale, 113 * scale, 113 * scale);
    const auto before = capture(window, local, output / (std::string(knob.name) + "-before.png"));
    std::vector<Capture> samples;
    std::atomic<bool> ready{false}, sampled{false};
    std::thread sampler([&] {
      @autoreleasepool {
        const auto start = Clock::now();
        ready = true;
        for (unsigned i = 0; i < 72; ++i) {
          const auto due = start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(i / 60.0));
          std::this_thread::sleep_until(due);
          // Never burst to catch up after a slow screen capture.
          if (i && Clock::now() > due + std::chrono::milliseconds(34)) continue;
          const auto frame = capture(window, local);
          samples.push_back(frame);
          json(frames_file, @{@"knob":ns(knob.name), @"scheduled_index":@(i),
              @"capture_begin_s":@(frame.begin), @"capture_end_s":@(frame.end),
              @"valid":@(frame.valid), @"nonflat":@(frame.nonflat),
              @"width":@(frame.width), @"height":@(frame.height), @"rgba_fnv1a64":hash_string(frame.hash)});
        }
        sampled = true;
      }
    });
    while (!ready) std::this_thread::yield();
    pump(0.15);
    const NSPoint center = NSMakePoint(x + 56.5 * scale, size.height - top - 56.5 * scale);
    const double gesture_begin = seconds();
    const auto gesture_clock = Clock::now();
    const auto send = [&](NSEventType type, int step) {
      const NSPoint location = NSMakePoint(center.x + 120 * scale * step / 24.0, center.y);
      const double dispatch_begin = seconds();
      const double event_timestamp = NSProcessInfo.processInfo.systemUptime;
      NSEvent* event = [NSEvent mouseEventWithType:type location:location modifierFlags:0
          timestamp:event_timestamp windowNumber:window.windowNumber context:nil eventNumber:step
          clickCount:1 pressure:type == NSEventTypeLeftMouseUp ? 0 : 1];
      input_error |= event == nil;
      if (event) [NSApp sendEvent:event];
      json(events, @{@"knob":ns(knob.name), @"phase":type == NSEventTypeLeftMouseDown ? @"down" :
          type == NSEventTypeLeftMouseUp ? @"up" : @"drag", @"step":@(step),
          @"dispatch_begin_s":@(dispatch_begin), @"dispatch_end_s":@(seconds()),
          @"event_uptime_s":@(event_timestamp), @"created":@(event != nil),
          @"x_window":@(location.x), @"y_window":@(location.y)});
    };
    // Framework controls require an entered tracking area before accepting a drag.
    // Establish that state through the same app event queue used by a host.
    {
      const double timestamp = NSProcessInfo.processInfo.systemUptime;
      NSEvent* moved = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
          location:center modifierFlags:0 timestamp:timestamp windowNumber:window.windowNumber
          context:nil eventNumber:0 clickCount:0 pressure:0];
      if (moved) [NSApp sendEvent:moved];
    }
    send(NSEventTypeLeftMouseDown, 0);
    for (int step = 1; step <= 24; ++step) {
      const auto due = gesture_clock + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(step / 120.0));
      while (Clock::now() < due) pump(std::min(0.001, std::chrono::duration<double>(due - Clock::now()).count()));
      send(NSEventTypeLeftMouseDragged, step);
    }
    send(NSEventTypeLeftMouseUp, 24);
    const double gesture_end = seconds();
    pump(1.0);
    // the sampler forwards each capture to this thread, which must keep running its run loop until it is done
    while (!sampled) pump(0.005);
    sampler.join();
    const auto after = capture(window, local, output / (std::string(knob.name) + "-after.png"));
    std::set<uint64_t> unique;
    size_t changed = 0, changed_during_gesture = 0, valid = 0, nonflat = 0;
    double max_gap = 0, max_motion_gap = 0, last_motion = gesture_begin;
    uint64_t previous = 0;
    for (size_t i = 0; i < samples.size(); ++i) {
      const auto& sample = samples[i];
      if (i) max_gap = std::max(max_gap, sample.begin - samples[i - 1].begin);
      if (!sample.valid) continue;
      ++valid; nonflat += sample.nonflat; unique.insert(sample.hash);
      if (valid > 1 && sample.hash != previous) {
        ++changed;
        if (sample.begin >= gesture_begin && sample.begin <= gesture_end) {
          ++changed_during_gesture;
          max_motion_gap = std::max(max_motion_gap, sample.begin - last_motion);
          last_motion = sample.begin;
        }
      }
      previous = sample.hash;
    }
    max_motion_gap = std::max(max_motion_gap, gesture_end - last_motion);
    const double capture_begin = samples.empty() ? 0.0 : samples.front().begin;
    const double capture_end = samples.empty() ? 0.0 : samples.back().end;
    capture_error |= !before.valid || !before.nonflat || !after.valid || !after.nonflat || !valid || !nonflat;
    [summaries addObject:@{@"knob":ns(knob.name), @"gesture_begin_s":@(gesture_begin),
        @"gesture_end_s":@(gesture_end), @"valid_frames":@(valid), @"nonflat_frames":@(nonflat),
        @"unique_frames":@(unique.size()), @"changed_frame_transitions":@(changed),
        @"changed_during_gesture":@(changed_during_gesture),
        @"capture_begin_s":@(capture_begin), @"capture_end_s":@(capture_end),
        @"captures_cover_complete_gesture":@(!samples.empty() && capture_begin <= gesture_begin && capture_end >= gesture_end),
        @"max_capture_start_gap_s":@(max_gap), @"max_gesture_motion_gap_s":@(max_motion_gap),
        @"before_after_differ":@(before.hash != after.hash),
        @"observation":changed ? @"VISIBLE_CHANGE_OBSERVED" : @"NO_VISIBLE_CHANGE_OBSERVED"}];
  }
  // Observe the browser after the same gestures without interpreting its
  // contents, source tree, catalog IDs, or any imported product state.
  const NSPoint browser_point = NSMakePoint((1658 + 1.5 * 184) * scale,
      size.height - (897 + 33.75) * scale);
  for (const auto type : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp}) {
    const double begin = seconds();
    const double timestamp = NSProcessInfo.processInfo.systemUptime;
    NSEvent* event = [NSEvent mouseEventWithType:type location:browser_point modifierFlags:0
        timestamp:timestamp windowNumber:window.windowNumber context:nil eventNumber:0
        clickCount:1 pressure:type == NSEventTypeLeftMouseDown ? 1 : 0];
    input_error |= event == nil;
    if (event) [NSApp sendEvent:event];
    json(events, @{@"knob":@"browser_tab", @"phase":type == NSEventTypeLeftMouseDown ? @"down" : @"up",
        @"dispatch_begin_s":@(begin), @"dispatch_end_s":@(seconds()),
        @"event_uptime_s":@(timestamp), @"created":@(event != nil),
        @"x_window":@(browser_point.x), @"y_window":@(browser_point.y)});
  }
  pump(0.4);
  const auto browser = capture(window, NSZeroRect, output / "browser.png");
  capture_error |= !browser.valid || !browser.nonflat;
  const int audio_error = resources.render_error;
  std::ofstream summary(output / "summary.json");
  const bool saved = json(summary, @{@"result":input_error ? @"INPUT_ERROR" : capture_error ? @"CAPTURE_ERROR" :
      audio_error ? @"AUDIO_RENDER_ERROR" : @"OBSERVATION_COMPLETE", @"executable":ns(argv[1]),
      @"loaded_factory_image":ns(loaded_image),
      @"factory":ns(argv[2]), @"subtype":ns(argv[3]), @"manufacturer":ns(argv[4]),
      @"initial_capture_wait_s":@(first_frame_s), @"margin":@(margin), @"root_scale":@(scale), @"audio_render_status":@(audio_error),
      @"nominal_capture_hz":@60, @"nominal_drag_hz":@120, @"drag_steps":@24,
      @"source_horizontal_travel":@120, @"duration_s":@(seconds()), @"knobs":summaries,
      @"browser_capture_valid":@(browser.valid), @"browser_capture_nonflat":@(browser.nonflat),
      @"browser_capture_rgba_fnv1a64":hash_string(browser.hash),
      @"limitations":@"In-process frame sampling (the editor's own render, read back on the main thread) measures visible changes, not presentation latency or functional correctness. No parameter/state assertions. No-change can include saturation or incorrect targeting. Capture duration may limit observed frame rate."});
  std::printf("AU_UI_OBSERVATION result=%s summary=%s\n",
      input_error ? "INPUT_ERROR" : capture_error ? "CAPTURE_ERROR" : audio_error ? "AUDIO_RENDER_ERROR" : "OBSERVATION_COMPLETE",
      (output / "summary.json").c_str());
  return !saved || !events || !frames_file || input_error || capture_error || audio_error ? 4 : 0;
}
} // namespace

int main(int argc, char** argv) {
  // Hard deadline includes plugin initialization and destruction. A stuck
  // third-party call cannot be safely unwound; timeout explicitly reports an
  // error, and normal runs dispose the editor and AU before releasing this.
  std::mutex mutex;
  std::condition_variable wake;
  bool done = false;
  std::thread deadline([&] {
    std::unique_lock<std::mutex> lock(mutex);
    if (!wake.wait_for(lock, std::chrono::seconds(20), [&] { return done; })) {
      std::fprintf(stderr, "AU_UI_OBSERVATION_ERROR hard_deadline_20s\n");
      std::_Exit(124);
    }
  });
  int result = 3;
  @autoreleasepool {
    try { result = run(argc, argv); }
    catch (const std::exception& error) { std::fprintf(stderr, "AU_UI_OBSERVATION_ERROR %s\n", error.what()); }
  }
  { std::lock_guard<std::mutex> lock(mutex); done = true; }
  wake.notify_one(); deadline.join();
  return result;
}
