#include <AudioToolbox/AudioToolbox.h>
#include <mach-o/dyld.h>
#include <dlfcn.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <string>
#include <thread>

// A local AU host probe. Pass --bundle with an exact build executable to avoid
// replacing a component held open by Logic; supply the authorized ROM through
// PULP_NODAL_ROM. No firmware or preset bytes are embedded here.

static bool check(OSStatus status, const char* step) {
  if (status == noErr) return true;
  std::fprintf(stderr, "%s failed: %d\n", step, static_cast<int>(status));
  return false;
}
int main(int argc, char** argv) {
  bool send_note = true;
  bool realtime_pacing = true;
  int pump_ms = 0;  // run the main run loop this long after Initialize, so main-thread posts (a delayed alert) execute
  bool offline_hint = false;
  bool bus1 = false;
  bool expect_silent = false;
  const char* bundle_path = nullptr;
  const char* subtype = "Nnpr";
  const char* factory_name = "NativeNodalProofAUFactory";
  const char* component_name = "Pulp Importer Proof: Native Nodal Proof";
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--no-note") == 0) send_note = false;
    if (std::strcmp(argv[i], "--fast") == 0) realtime_pacing = false;
    if (std::strcmp(argv[i], "--pump-ms") == 0 && i + 1 < argc) pump_ms = std::atoi(argv[++i]);
    if (std::strcmp(argv[i], "--offline") == 0) offline_hint = true;
    if (std::strcmp(argv[i], "--bus1") == 0) bus1 = true;
    if (std::strcmp(argv[i], "--expect-silent") == 0) expect_silent = true;
    if (std::strcmp(argv[i], "--bundle") == 0 && i + 1 < argc) bundle_path = argv[++i];
    if (std::strcmp(argv[i], "--subtype") == 0 && i + 1 < argc) subtype = argv[++i];
    if (std::strcmp(argv[i], "--factory") == 0 && i + 1 < argc) factory_name = argv[++i];
    if (std::strcmp(argv[i], "--name") == 0 && i + 1 < argc) component_name = argv[++i];
  }
  AudioComponentDescription desc{};
  desc.componentType = kAudioUnitType_MusicDevice;
  if (subtype && std::strlen(subtype) == 4)
    std::memcpy(&desc.componentSubType, subtype, 4);
  desc.componentManufacturer = 'PImp';
  void* bundle_handle = nullptr;
  AudioComponent comp = nullptr;
  if (bundle_path) {
    bundle_handle = dlopen(bundle_path, RTLD_NOW | RTLD_LOCAL);
    if (!bundle_handle) { std::fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 13; }
    auto factory = reinterpret_cast<AudioComponentFactoryFunction>(
        dlsym(bundle_handle, factory_name));
    if (!factory) { std::fprintf(stderr, "AU factory not found\n"); return 14; }
    CFStringRef name_ref = CFStringCreateWithCString(
        nullptr, component_name, kCFStringEncodingUTF8);
    comp = AudioComponentRegister(&desc, name_ref, 0, factory);
    if (name_ref) CFRelease(name_ref);
  } else {
    comp = AudioComponentFindNext(nullptr, &desc);
  }
  if (!comp) { std::fprintf(stderr, "AU component not found\n"); return 2; }
  AudioUnit unit = nullptr;
  if (!check(AudioComponentInstanceNew(comp, &unit), "instance")) return 3;
  bool mapped_exact = false;
  for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
    const char* name = _dyld_get_image_name(i);
    std::string component_marker;
    if (bundle_path) {
      component_marker = bundle_path;
      const auto marker_end = component_marker.find(".component");
      if (marker_end != std::string::npos)
        component_marker.resize(marker_end + std::strlen(".component"));
    }
    if (name && (!bundle_path || component_marker.empty() ||
                 std::strstr(name, component_marker.c_str()))) {
      std::fprintf(stderr, "mapped=%s\n", name);
      if (bundle_path && std::strcmp(name, bundle_path) == 0) mapped_exact = true;
    }
  }
  if (bundle_path && !mapped_exact) {
    std::fprintf(stderr, "exact candidate AU was not mapped\n");
    return 15;
  }
  constexpr UInt32 frames = 512;
  constexpr double sample_rate = 44100.0;
  if (!check(AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice,
                                  kAudioUnitScope_Global, 0, &frames, sizeof(frames)), "max frames")) return 4;
  AudioStreamBasicDescription fmt{};
  fmt.mSampleRate = sample_rate;
  fmt.mFormatID = kAudioFormatLinearPCM;
  fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
  fmt.mBytesPerPacket = sizeof(float);
  fmt.mFramesPerPacket = 1;
  fmt.mBytesPerFrame = sizeof(float);
  fmt.mChannelsPerFrame = 2;
  fmt.mBitsPerChannel = 32;
  if (!check(AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat,
                                  kAudioUnitScope_Output, bus1 ? 1 : 0, &fmt, sizeof(fmt)), "stream format")) return 5;
  if (offline_hint) {
    UInt32 offline = 1;
    if (!check(AudioUnitSetProperty(unit, kAudioUnitProperty_OfflineRender,
                                    kAudioUnitScope_Global, 0, &offline, sizeof(offline)),
               "offline render property")) return 12;
  }
  if (!check(AudioUnitInitialize(unit), "initialize")) return 6;
  UInt32 output_elements = 0;
  UInt32 output_elements_size = sizeof(output_elements);
  if (!check(AudioUnitGetProperty(unit, kAudioUnitProperty_ElementCount,
                                  kAudioUnitScope_Output, 0,
                                  &output_elements, &output_elements_size),
             "output element count")) return 16;
  if (pump_ms > 0)
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, pump_ms / 1000.0, false);
  else
    std::this_thread::sleep_for(std::chrono::seconds(3));
  struct StereoBuffers { UInt32 mNumberBuffers; AudioBuffer mBuffers[2]; } buffers{};
  float left[frames], right[frames];
  buffers.mNumberBuffers = 2;
  buffers.mBuffers[0] = {1, sizeof(left), left};
  buffers.mBuffers[1] = {1, sizeof(right), right};
  AudioTimeStamp ts{};
  ts.mFlags = kAudioTimeStampSampleTimeValid;
  double sumsq = 0.0, peak = 0.0;
  unsigned long long nonzero = 0, samples = 0;
  std::array<double, 400> render_us{};
  // A whole silent block inside the held-note window is a dropout: the worker
  // had not finished the block when the host consumed it.
  unsigned silent_blocks = 0;
  const auto loop_begin = std::chrono::steady_clock::now();
  for (int block = 0; block < 400; ++block) {
    if (send_note && block == 100 && !check(MusicDeviceMIDIEvent(unit, 0x90, 60, 100, 0), "note on")) return 7;
    if (send_note && block == 330 && !check(MusicDeviceMIDIEvent(unit, 0x80, 60, 0, 0), "note off")) return 8;
    std::fill_n(left, frames, 0.0f);
    std::fill_n(right, frames, 0.0f);
    buffers.mBuffers[0].mDataByteSize = sizeof(left);
    buffers.mBuffers[1].mDataByteSize = sizeof(right);
    ts.mSampleTime = static_cast<Float64>(block) * frames;
    AudioUnitRenderActionFlags flags = 0;
    const auto render_begin = std::chrono::steady_clock::now();
    if (!check(AudioUnitRender(unit, &flags, &ts, bus1 ? 1 : 0, frames,
                               reinterpret_cast<AudioBufferList*>(&buffers)), "render")) return 9;
    render_us[block] = std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - render_begin).count();
    if (realtime_pacing) std::this_thread::sleep_for(std::chrono::milliseconds(11));
    if (block >= 100 && block < 330) {
      float block_peak = 0.0f;
      for (UInt32 i = 0; i < frames; ++i)
        block_peak = std::max({block_peak, std::abs(left[i]), std::abs(right[i])});
      // The first blocks after note-on may legitimately precede the attack.
      if (block >= 110 && block_peak < 1e-6f) ++silent_blocks;
      for (UInt32 i = 0; i < frames; ++i) {
        for (float value : {left[i], right[i]}) {
          if (!std::isfinite(value)) { std::fprintf(stderr, "nonfinite audio\n"); return 10; }
          const double a = std::abs(static_cast<double>(value));
          peak = std::max(peak, a);
          sumsq += a * a;
          nonzero += a > 1e-6;
          ++samples;
        }
      }
    }
  }
  const double loop_ms = std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - loop_begin).count();
  std::printf("BLOCK_RESULT silent_note_blocks=%u render_loop_ms=%.1f\n", silent_blocks, loop_ms);
  std::printf("AUDIO_RESULT bus=%u output_elements=%u sample_rate=%.0f send_note=%d expect_silent=%d realtime_pacing=%d note=60 velocity=100 samples=%llu nonzero=%llu peak=%.9f rms=%.9f\n",
              bus1 ? 1u : 0u, output_elements, sample_rate, send_note, expect_silent,
              realtime_pacing, samples, nonzero, peak, std::sqrt(sumsq / samples));
  // Host-side timing includes the entire render call; exclude warmup and keep
  // all logging outside rendering. It is not pointer-to-display latency.
  std::sort(render_us.begin() + 100, render_us.end());
  std::printf("RENDER_TIMING steady_blocks=300 median_us=%.3f p95_us=%.3f max_us=%.3f\n",
              render_us[249], render_us[384], render_us.back());
  AudioUnitUninitialize(unit);
  AudioComponentInstanceDispose(unit);
  if (bundle_handle) dlclose(bundle_handle);
  // An offline render must deliver every block: the callback waits for the
  // worker. This probe's realtime pacing (11 ms sleep per 11.6 ms block)
  // runs slightly faster than real time, so it only reports gaps; the
  // faster-than-real-time pull is gated by native_nodal_au_fast_pull.
  const bool gaps_forbidden = offline_hint;
  const bool audio_ok = expect_silent ? (nonzero == 0 && peak <= 1e-6)
                                      : (send_note ? (nonzero > 0 && peak > 1e-5 &&
                                                      (!gaps_forbidden || silent_blocks == 0))
                                                   : (nonzero == 0 && peak <= 1e-6));
  return audio_ok ? 0 : 11;
}
