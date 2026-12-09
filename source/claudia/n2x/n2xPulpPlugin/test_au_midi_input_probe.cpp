// AU channel-voice MIDI probe. Loads the AU in-process (dlopen + factory;
// nothing is installed), renders offline, plays one held note through
// MusicDeviceMIDIEvent with one non-note message around it, and prints what
// the emulator produced, so a driver can compare against the same note with
// no message:
//
//   AU_MIDI_INPUT scenario=<name> f0_hz=<f> f0_spread_hz=<s> held_rms=<r>
//       tail_rms=<t> brightness=<b>
//
// f0 is the autocorrelation pitch of the held note; f0_spread is the standard
// deviation of 40 ms pitch estimates (vibrato); tail_rms is the level 0.1 to
// 0.5 s after note-off (sustain); brightness is first-difference RMS over RMS
// (filter opening; the default patch also routes the mod wheel there).
//
// Scenarios: base, pitch_bend (0xE0 max before the note), mod_wheel (CC1 127
// before the note), sustain (CC64 127 before note-off), pressure (channel
// pressure 127 during the note, with channel pressure routed to filter cutoff
// on part A through the host surface), pressure_base (that routing, no
// pressure). Usage:
//   native_nodal_au_midi_input_probe <binary> <factory> <subtype> <scenario>
// PULP_NODAL_ROM must name the authorized ROM.
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "nodal_probe_parameters.hpp"

namespace {

constexpr UInt32 kFrames = 512;
constexpr double kRate = 44100.0;

uint32_t fourcc(const char* s) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(s[0])) << 24) |
         (static_cast<uint32_t>(static_cast<unsigned char>(s[1])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(s[2])) << 8) |
         static_cast<uint32_t>(static_cast<unsigned char>(s[3]));
}

struct Renderer {
  AudioUnit unit = nullptr;
  double sample_time = 0.0;
  std::vector<float> left = std::vector<float>(kFrames), right = std::vector<float>(kFrames);
  bool block(std::vector<float>* capture) {
    struct StereoBuffers { UInt32 mNumberBuffers; AudioBuffer mBuffers[2]; } buffers{};
    buffers.mNumberBuffers = 2;
    buffers.mBuffers[0] = {1, kFrames * sizeof(float), left.data()};
    buffers.mBuffers[1] = {1, kFrames * sizeof(float), right.data()};
    AudioTimeStamp ts{};
    ts.mFlags = kAudioTimeStampSampleTimeValid;
    ts.mSampleTime = sample_time;
    sample_time += kFrames;
    AudioUnitRenderActionFlags flags = 0;
    if (AudioUnitRender(unit, &flags, &ts, 0, kFrames, reinterpret_cast<AudioBufferList*>(&buffers)) != noErr)
      return false;
    if (capture)
      for (UInt32 i = 0; i < kFrames; ++i) capture->push_back(0.5f * (left[i] + right[i]));
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0005, false);
    return true;
  }
  bool seconds(double s, std::vector<float>* capture) {
    const int blocks = static_cast<int>(std::ceil(s * kRate / kFrames));
    for (int i = 0; i < blocks; ++i)
      if (!block(capture)) return false;
    return true;
  }
};

double rms(const std::vector<float>& x, std::size_t begin, std::size_t end) {
  double sum = 0.0;
  end = std::min(end, x.size());
  if (end <= begin) return 0.0;
  for (std::size_t i = begin; i < end; ++i) sum += double(x[i]) * x[i];
  return std::sqrt(sum / double(end - begin));
}

// Normalized autocorrelation peak between 60 and 1000 Hz.
double pitch(const std::vector<float>& x, std::size_t begin, std::size_t end) {
  end = std::min(end, x.size());
  if (end <= begin + 2048) return 0.0;
  const std::size_t min_lag = static_cast<std::size_t>(kRate / 1000.0);
  const std::size_t max_lag = static_cast<std::size_t>(kRate / 60.0);
  double best = 0.0;
  std::size_t best_lag = 0;
  std::vector<double> scores(max_lag + 2, 0.0);
  for (std::size_t lag = min_lag; lag <= max_lag; ++lag) {
    double num = 0.0, a = 0.0, b = 0.0;
    for (std::size_t i = begin; i + lag < end; ++i) {
      num += double(x[i]) * x[i + lag];
      a += double(x[i]) * x[i];
      b += double(x[i + lag]) * x[i + lag];
    }
    const double score = (a > 0 && b > 0) ? num / std::sqrt(a * b) : 0.0;
    scores[lag] = score;
    if (score > best) { best = score; best_lag = lag; }
  }
  if (best_lag == 0) return 0.0;
  // Prefer the first lag within 5% of the best (avoids octave errors).
  for (std::size_t lag = min_lag; lag < best_lag; ++lag)
    if (scores[lag] > 0.95 * best && scores[lag] >= scores[lag - 1] && scores[lag] >= scores[lag + 1]) {
      best_lag = lag;
      break;
    }
  const double y0 = scores[best_lag - 1], y1 = scores[best_lag], y2 = scores[best_lag + 1];
  const double denom = y0 - 2 * y1 + y2;
  const double shift = std::abs(denom) > 1e-12 ? 0.5 * (y0 - y2) / denom : 0.0;
  return kRate / (double(best_lag) + shift);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::fprintf(stderr, "usage: %s <binary> <factory> <subtype> <scenario>\n", argv[0]);
    return 64;
  }
  const std::string scenario = argv[4];
  void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!handle) { std::fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 2; }
  auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(handle, argv[2]));
  if (!factory) { std::fprintf(stderr, "factory not found\n"); return 3; }
  AudioComponentDescription desc{};
  desc.componentType = kAudioUnitType_MusicDevice;
  desc.componentSubType = fourcc(argv[3]);
  desc.componentManufacturer = fourcc("PImp");
  AudioComponent comp = AudioComponentRegister(&desc, CFSTR("MIDI Input Probe"), 0, factory);
  Renderer r;
  if (!comp || AudioComponentInstanceNew(comp, &r.unit) != noErr) { std::fprintf(stderr, "instance failed\n"); return 4; }
  UInt32 frames = kFrames;
  AudioUnitSetProperty(r.unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames,
                       sizeof(frames));
  AudioStreamBasicDescription fmt{};
  fmt.mSampleRate = kRate;
  fmt.mFormatID = kAudioFormatLinearPCM;
  fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
  fmt.mBytesPerPacket = sizeof(float);
  fmt.mFramesPerPacket = 1;
  fmt.mBytesPerFrame = sizeof(float);
  fmt.mChannelsPerFrame = 2;
  fmt.mBitsPerChannel = 32;
  AudioUnitSetProperty(r.unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &fmt, sizeof(fmt));
  UInt32 offline = 1;
  AudioUnitSetProperty(r.unit, kAudioUnitProperty_OfflineRender, kAudioUnitScope_Global, 0, &offline,
                       sizeof(offline));
  if (AudioUnitInitialize(r.unit) != noErr) { std::fprintf(stderr, "initialize failed\n"); return 5; }
  std::this_thread::sleep_for(std::chrono::seconds(2));
  if (!r.seconds(2.0, nullptr)) return 6;

  using pulp_importer_native_nodal::nodal_probe_set;
  if (scenario == "pressure" || scenario == "pressure_base") {
    // Route channel pressure to filter cutoff with full amount on part A and
    // close the filter so opening it is audible.
    if (!nodal_probe_set(r.unit, "perf_channel_pressure_amount_a", 7) ||
        !nodal_probe_set(r.unit, "perf_channel_pressure_dest_a", 2) ||
        !nodal_probe_set(r.unit, "cutoff", 20) || !nodal_probe_set(r.unit, "resonance", 0)) {
      std::fprintf(stderr, "pressure routing failed\n");
      return 7;
    }
    if (!r.seconds(0.5, nullptr)) return 6;
  }
  const auto midi = [&](UInt32 status, UInt32 d1, UInt32 d2) {
    return MusicDeviceMIDIEvent(r.unit, status, d1, d2, 0) == noErr;
  };
  bool sent = true;
  if (scenario == "pitch_bend") sent &= midi(0xE0, 0x7F, 0x7F);
  if (scenario == "mod_wheel") sent &= midi(0xB0, 1, 127);
  if (!r.seconds(0.2, nullptr)) return 6;
  std::vector<float> audio;
  sent &= midi(0x90, 57, 100);
  if (!r.seconds(0.2, &audio)) return 6;
  if (scenario == "pressure") sent &= midi(0xD0, 127, 0);
  if (!r.seconds(1.0, &audio)) return 6;
  if (scenario == "sustain") sent &= midi(0xB0, 64, 127);
  if (!r.seconds(0.05, &audio)) return 6;
  const std::size_t note_off_at = audio.size();
  sent &= midi(0x80, 57, 0);
  if (!r.seconds(0.6, &audio)) return 6;
  if (!sent) { std::fprintf(stderr, "MusicDeviceMIDIEvent failed\n"); return 8; }

  // Held window: 0.5 s to 1.2 s after note-on (after any attack and after the
  // pressure message at 0.2 s).
  const std::size_t held_begin = static_cast<std::size_t>(0.5 * kRate);
  const std::size_t held_end = static_cast<std::size_t>(1.2 * kRate);
  const double f0 = pitch(audio, held_begin, held_end);
  double mean = 0.0, sq = 0.0;
  int windows = 0;
  const std::size_t win = static_cast<std::size_t>(0.04 * kRate);
  for (std::size_t at = held_begin; at + win <= held_end; at += win) {
    const double p = pitch(audio, at, at + win);
    if (p <= 0) continue;
    mean += p;
    sq += p * p;
    ++windows;
  }
  const double spread = windows > 1 ? std::sqrt(std::max(0.0, sq / windows - (mean / windows) * (mean / windows))) : 0.0;
  const double held = rms(audio, held_begin, held_end);
  const double tail = rms(audio, note_off_at + static_cast<std::size_t>(0.1 * kRate),
                          note_off_at + static_cast<std::size_t>(0.5 * kRate));
  double diff = 0.0;
  for (std::size_t i = held_begin + 1; i < held_end && i < audio.size(); ++i)
    diff += double(audio[i] - audio[i - 1]) * (audio[i] - audio[i - 1]);
  const double brightness = held > 0 ? std::sqrt(diff / double(held_end - held_begin)) / held : 0.0;
  std::printf("AU_MIDI_INPUT scenario=%s f0_hz=%.3f f0_spread_hz=%.3f held_rms=%.6f tail_rms=%.6f brightness=%.6f\n",
              scenario.c_str(), f0, spread, held, tail, brightness);
  AudioUnitUninitialize(r.unit);
  AudioComponentInstanceDispose(r.unit);
  return 0;
}
