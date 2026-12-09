// Page-switch latency for an AU v2 instrument editor.
//
// Loads an AU executable by its factory symbol (never an installed copy's
// registration), renders audio on a worker thread like a host, opens the
// Cocoa editor at a fixed logical size, then clicks the Main / Browser /
// Performance tabs of the Usual Suspects skin in turn. For each click it
// reports the time from the input event to the first window capture that
// already shows the settled new page.
//
// The same binary measures any subject that uses the shared skin layout,
// so the original plug-in and the port are timed by one instrument.
//
//   page_switch_probe <AU executable> <factory> <type> <subtype> <manufacturer>
//                     [--rounds N] [--size WxH] [--boot S] [--budget-ms M]
//                     [--paint-rounds N]
//
// With --paint-rounds it also reports each page's repaint cost: main-thread
// CPU per pointer-move repaint, net of the same window with no input.
//
// Exit status: 0 when every switch was observed (and every tab's median is
// within --budget-ms when one is given), 1 otherwise, 2 for usage errors.

#include "../../../framework/pulp/pulpUiLib/testWindowOffscreen.h"  // GM_PULP_TEST_WINDOWS_OFFSCREEN=1 places every window beyond the displays
#import <AudioToolbox/AudioToolbox.h>
#import <AudioUnit/AUCocoaUIView.h>
#import <Cocoa/Cocoa.h>

#include "probe_window_capture.h"
#include <dlfcn.h>
#include <mach/mach.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

double now_s() {
  return std::chrono::duration<double>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

void pump(double seconds) {
  [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
}

OSType fourcc(const char* text) {
  if (!text || std::strlen(text) != 4) return 0;
  return static_cast<OSType>(text[0] << 24 | text[1] << 16 | text[2] << 8 | text[3]);
}

// A small grey image of the window. Averaging ~12x12 source pixels keeps
// LED and meter flicker from reading as a page change.
struct Grey {
  static constexpr int kW = 128;
  static constexpr int kH = 68;
  std::vector<float> v;
  double at = 0.0;
};

Grey sample(NSWindow* window) {
  Grey out;
  CGImageRef image = probe_capture::window_image(window);
  out.at = now_s();
  if (!image) return out;
  std::vector<unsigned char> grey(Grey::kW * Grey::kH);
  CGColorSpaceRef space = CGColorSpaceCreateDeviceGray();
  CGContextRef context = CGBitmapContextCreate(grey.data(), Grey::kW, Grey::kH, 8,
                                               Grey::kW, space, kCGImageAlphaNone);
  CGColorSpaceRelease(space);
  if (context) {
    CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
    CGContextDrawImage(context, CGRectMake(0, 0, Grey::kW, Grey::kH), image);
    CGContextRelease(context);
    out.v.reserve(grey.size());
    for (auto value : grey) out.v.push_back(value / 255.0f);
  }
  CGImageRelease(image);
  return out;
}

double difference(const Grey& a, const Grey& b) {
  if (a.v.empty() || a.v.size() != b.v.size()) return 1.0;
  double sum = 0.0;
  for (std::size_t i = 0; i < a.v.size(); ++i) sum += std::abs(a.v[i] - b.v[i]);
  return sum / static_cast<double>(a.v.size());
}

struct Audio {
  AudioUnit unit = nullptr;
  std::atomic<bool> stop{false};
  std::thread thread;
  void start() {
    thread = std::thread([this] {
      constexpr UInt32 frames = 512;
      float left[frames]{}, right[frames]{};
      struct { UInt32 count; AudioBuffer buffers[2]; } list;
      Float64 sample_time = 0;
      auto due = std::chrono::steady_clock::now();
      const auto period = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(frames / 44100.0));
      while (!stop) {
        std::fill_n(left, frames, 0.0f);
        std::fill_n(right, frames, 0.0f);
        list = {2, {{1, sizeof(left), left}, {1, sizeof(right), right}}};
        AudioTimeStamp ts{};
        ts.mFlags = kAudioTimeStampSampleTimeValid;
        ts.mSampleTime = sample_time;
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender(unit, &flags, &ts, 0, frames,
                            reinterpret_cast<AudioBufferList*>(&list)) != noErr) break;
        sample_time += frames;
        due += period;
        std::this_thread::sleep_until(due);
      }
    });
  }
  void finish() {
    stop = true;
    if (thread.joinable()) thread.join();
  }
};

struct Tab {
  const char* name;
  double x;
};
// Footer tab centres in the authored 2275x1197 Usual Suspects layout.
constexpr Tab kTabs[] = {{"browser", 1658.0 + 1.5 * 184.0},
                         {"performance", 1658.0 + 2.5 * 184.0},
                         {"main", 1658.0 + 0.5 * 184.0}};
constexpr double kTabY = 897.0 + 33.75;

NSInteger g_event_number = 0;
void send(NSWindow* window, NSEventType type, NSPoint p) {
  NSEvent* event = [NSEvent mouseEventWithType:type location:p modifierFlags:0
      timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber
      context:nil eventNumber:++g_event_number
      clickCount:type == NSEventTypeMouseMoved ? 0 : 1
      pressure:type == NSEventTypeLeftMouseDown ? 1.0 : 0.0];
  if (event) [NSApp sendEvent:event];
}

struct Switch {
  std::string tab;
  double latency_ms = -1.0;   // input to the first capture showing the settled page
  bool on_down = false;       // the subject switched before the button came up
  double change = 0.0;        // mean grey difference between the two pages
};

// Click one tab and time it. The click is press, 50 ms hold, release, the
// way a person clicks; latency is measured from the event that caused the
// change, so a subject that switches on press is not charged the hold.
Switch measure(NSWindow* window, const Tab& tab, double fit, double logical_h) {
  Switch result;
  result.tab = tab.name;
  const NSPoint p = NSMakePoint(tab.x * fit, logical_h - kTabY * fit);
  send(window, NSEventTypeMouseMoved, p);
  pump(0.05);
  const Grey before = sample(window);

  std::vector<Grey> frames;
  const double down_at = now_s();
  send(window, NSEventTypeLeftMouseDown, p);
  double up_at = 0.0;
  while (now_s() - down_at < 0.05) {
    pump(0.002);
    frames.push_back(sample(window));
  }
  up_at = now_s();
  send(window, NSEventTypeLeftMouseUp, p);
  while (now_s() - up_at < 0.4) {
    pump(0.002);
    frames.push_back(sample(window));
  }
  pump(0.3);
  const Grey settled = sample(window);
  result.change = difference(before, settled);
  if (result.change < 0.02) return result;  // nothing switched
  if (std::getenv("PAGE_SWITCH_TRACE"))
    for (const auto& frame : frames)
      std::printf("PAGE_SWITCH_FRAME tab=%s t_ms=%.1f to_before=%.4f to_settled=%.4f\n",
                  tab.name, (frame.at - down_at) * 1000.0, difference(frame, before),
                  difference(frame, settled));
  for (const auto& frame : frames) {
    if (difference(frame, settled) < 0.004) {
      result.on_down = frame.at < up_at;
      result.latency_ms = (frame.at - (result.on_down ? down_at : up_at)) * 1000.0;
      break;
    }
  }
  return result;
}

double main_thread_cpu_ms() {
  thread_basic_info_data_t info{};
  mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
  const mach_port_t thread = mach_thread_self();
  const auto status = thread_info(thread, THREAD_BASIC_INFO,
                                  reinterpret_cast<thread_info_t>(&info), &count);
  mach_port_deallocate(mach_task_self(), thread);
  if (status != KERN_SUCCESS) return 0.0;
  return info.user_time.seconds * 1000.0 + info.user_time.microseconds / 1000.0 +
         info.system_time.seconds * 1000.0 + info.system_time.microseconds / 1000.0;
}

// Main-thread CPU per repaint of the current page. A pointer move over the
// editor makes a hover-tracking editor repaint; the cost is the main
// thread's CPU across N spaced moves minus the same window with no input,
// divided by N. A synchronous -displayIfNeeded cannot measure this: hosts
// that keep their own damage regions repaint nothing for an outside
// invalidation, and both subjects read ~0 ms that way.
double repaint_cost_ms(NSWindow* window, double fit, double logical_h, int rounds) {
  constexpr double kSpacing = 0.05;
  const double idle_begin = main_thread_cpu_ms();
  for (int i = 0; i < rounds; ++i) pump(kSpacing);
  const double idle = main_thread_cpu_ms() - idle_begin;
  const double moving_begin = main_thread_cpu_ms();
  for (int i = 0; i < rounds; ++i) {
    // Alternate between two points over panel artwork, clear of controls.
    const double x = (i % 2 ? 1200.0 : 1240.0) * fit;
    send(window, NSEventTypeMouseMoved, NSMakePoint(x, logical_h - 560.0 * fit));
    pump(kSpacing);
  }
  const double moving = main_thread_cpu_ms() - moving_begin;
  return (moving - idle) / rounds;
}

int usage() {
  std::fprintf(stderr, "usage: page_switch_probe <AU executable> <factory> <type> <subtype> "
                       "<manufacturer> [--rounds N] [--size WxH] [--boot S] [--budget-ms M] "
                       "[--paint-rounds N]\n");
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 6) return usage();
  int rounds = 5;
  int paint_rounds = 0;
  double width = 1137, height = 598, boot = 3.0, budget_ms = 0.0;
  for (int i = 6; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--rounds" && i + 1 < argc) rounds = std::max(1, std::atoi(argv[++i]));
    else if (arg == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%lfx%lf", &width, &height);
    else if (arg == "--boot" && i + 1 < argc) boot = std::atof(argv[++i]);
    else if (arg == "--budget-ms" && i + 1 < argc) budget_ms = std::atof(argv[++i]);
    else if (arg == "--paint-rounds" && i + 1 < argc) paint_rounds = std::max(1, std::atoi(argv[++i]));
    else return usage();
  }
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    void* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!library) { std::fprintf(stderr, "PAGE_SWITCH FAIL load %s\n", dlerror()); return 1; }
    probe_capture::set_library(library);
    auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(library, argv[2]));
    if (!factory) { std::fprintf(stderr, "PAGE_SWITCH FAIL factory\n"); return 1; }
    AudioComponentDescription desc{fourcc(argv[3]), fourcc(argv[4]), fourcc(argv[5]), 0, 0};
    AudioComponent component = AudioComponentRegister(&desc, CFSTR("Page switch probe"), 0, factory);
    Audio audio;
    if (!component || AudioComponentInstanceNew(component, &audio.unit) != noErr) {
      std::fprintf(stderr, "PAGE_SWITCH FAIL instance\n");
      return 1;
    }
    UInt32 frames = 512;
    AudioUnitSetProperty(audio.unit, kAudioUnitProperty_MaximumFramesPerSlice,
                         kAudioUnitScope_Global, 0, &frames, sizeof(frames));
    AudioStreamBasicDescription fmt{};
    fmt.mSampleRate = 44100.0; fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked |
                       kAudioFormatFlagIsNonInterleaved;
    fmt.mBytesPerPacket = fmt.mBytesPerFrame = sizeof(float);
    fmt.mFramesPerPacket = 1; fmt.mChannelsPerFrame = 2; fmt.mBitsPerChannel = 32;
    if (AudioUnitSetProperty(audio.unit, kAudioUnitProperty_StreamFormat,
                             kAudioUnitScope_Output, 0, &fmt, sizeof(fmt)) != noErr ||
        AudioUnitInitialize(audio.unit) != noErr) {
      std::fprintf(stderr, "PAGE_SWITCH FAIL initialize\n");
      return 1;
    }
    audio.start();
    pump(boot);

    AudioUnitCocoaViewInfo info{};
    UInt32 info_size = sizeof(info);
    if (AudioUnitGetProperty(audio.unit, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global,
                             0, &info, &info_size) != noErr || !info.mCocoaAUViewClass[0]) {
      std::fprintf(stderr, "PAGE_SWITCH FAIL cocoa_ui\n");
      audio.finish();
      return 1;
    }
    if (info.mCocoaAUViewBundleLocation)
      [[NSBundle bundleWithURL:(__bridge NSURL*)info.mCocoaAUViewBundleLocation] load];
    Class cls = NSClassFromString((__bridge NSString*)info.mCocoaAUViewClass[0]);
    id<AUCocoaUIBase> view_factory = [[cls alloc] init];
    NSView* editor = [[view_factory uiViewForAudioUnit:audio.unit
                                              withSize:NSMakeSize(width, height)] retain];
    if (!editor) { std::fprintf(stderr, "PAGE_SWITCH FAIL editor\n"); audio.finish(); return 1; }
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(80, 80, width, height)
        styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    [window setReleasedWhenClosed:NO];
    [editor setFrameSize:NSMakeSize(width, height)];
    [window setContentView:editor];
    [window makeKeyAndOrderFront:nil];
    [window makeFirstResponder:editor];
    pump(1.5);

    const double fit = std::min(width / 2275.0, height / 1197.0);
    std::vector<Switch> results;
    // Warm-up: one pass through every page so first-visit costs (fonts,
    // image decode) do not count as switch latency.
    for (const auto& tab : kTabs) (void)measure(window, tab, fit, height);
    for (int round = 0; round < rounds; ++round)
      for (const auto& tab : kTabs) {
        auto result = measure(window, tab, fit, height);
        std::printf("PAGE_SWITCH tab=%s latency_ms=%.1f on_press=%d change=%.3f\n",
                    result.tab.c_str(), result.latency_ms, result.on_down ? 1 : 0, result.change);
        results.push_back(std::move(result));
      }

    std::vector<double> latencies;
    bool observed = true;
    for (const auto& r : results) {
      if (r.latency_ms < 0) observed = false;
      else latencies.push_back(r.latency_ms);
    }
    std::sort(latencies.begin(), latencies.end());
    const double median = latencies.empty() ? -1.0 : latencies[latencies.size() / 2];
    const double worst = latencies.empty() ? -1.0 : latencies.back();
    // The budget applies to each tab's own median, so one slow page cannot
    // hide behind two fast ones.
    double slowest_tab = -1.0;
    for (const auto& tab : kTabs) {
      std::vector<double> per_tab;
      for (const auto& r : results)
        if (r.tab == tab.name && r.latency_ms >= 0) per_tab.push_back(r.latency_ms);
      if (per_tab.empty()) continue;
      std::sort(per_tab.begin(), per_tab.end());
      const double tab_median = per_tab[per_tab.size() / 2];
      slowest_tab = std::max(slowest_tab, tab_median);
      std::printf("PAGE_SWITCH_TAB tab=%s median_ms=%.1f\n", tab.name, tab_median);
    }
    const bool within = budget_ms <= 0.0 || (slowest_tab >= 0.0 && slowest_tab <= budget_ms);
    const bool passed = observed && within;
    std::printf("PAGE_SWITCH_RESULT PASS=%d switches=%zu observed=%zu median_ms=%.1f slowest_tab_median_ms=%.1f worst_ms=%.1f budget_ms=%.1f\n",
                passed ? 1 : 0, results.size(), latencies.size(), median, slowest_tab, worst,
                budget_ms);

    if (paint_rounds > 0)
      for (const auto& tab : kTabs) {
        const auto shown = measure(window, tab, fit, height);
        std::printf("PAGE_REPAINT tab=%s cpu_ms_per_repaint=%.2f rounds=%d page_shown=%d\n",
                    tab.name, repaint_cost_ms(window, fit, height, paint_rounds), paint_rounds,
                    shown.change >= 0.02 ? 1 : 0);
      }

    [window setContentView:[[[NSView alloc] initWithFrame:NSMakeRect(0, 0, width, height)] autorelease]];
    [window close];
    [window release];
    [editor release];
    [(id)view_factory release];
    audio.finish();
    AudioUnitUninitialize(audio.unit);
    AudioComponentInstanceDispose(audio.unit);
    return passed ? 0 : 1;
  }
}
