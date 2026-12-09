// AU SysEx-recall probe. Loads one AU in-process (dlopen + factory; nothing
// is installed), renders offline blocks, optionally delivers a SysEx dump
// through MusicDeviceSysEx (the way a host or a patch recall feeds the
// emulator), renders again, and writes kAudioUnitProperty_ClassInfo to a
// binary plist so the emulator's resulting dump can be compared byte for byte
// between two plug-ins.
//
// Usage: native_nodal_au_sysex_state_probe <binary> <factory> <type> <subtype>
//            <manufacturer> <out.plist> [--load <plist>] [--sysex <file>] [--render <blocks>]
// --load restores a saved ClassInfo first (session reload).
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

uint32_t fourcc(const char* s) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(s[0])) << 24) |
         (static_cast<uint32_t>(static_cast<unsigned char>(s[1])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(s[2])) << 8) |
         static_cast<uint32_t>(static_cast<unsigned char>(s[3]));
}

constexpr UInt32 kFrames = 512;

bool render(AudioUnit unit, int blocks, double& sample_time) {
  std::vector<float> left(kFrames), right(kFrames);
  struct StereoBuffers { UInt32 mNumberBuffers; AudioBuffer mBuffers[2]; } buffers{};
  buffers.mNumberBuffers = 2;
  for (int block = 0; block < blocks; ++block) {
    buffers.mBuffers[0] = {1, kFrames * sizeof(float), left.data()};
    buffers.mBuffers[1] = {1, kFrames * sizeof(float), right.data()};
    AudioTimeStamp ts{};
    ts.mFlags = kAudioTimeStampSampleTimeValid;
    ts.mSampleTime = sample_time;
    sample_time += kFrames;
    AudioUnitRenderActionFlags flags = 0;
    if (AudioUnitRender(unit, &flags, &ts, 0, kFrames, reinterpret_cast<AudioBufferList*>(&buffers)) != noErr)
      return false;
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.001, false);
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 7) {
    std::fprintf(stderr, "usage: %s <binary> <factory> <type> <subtype> <manufacturer> <out.plist> "
                         "[--load <plist>] [--sysex <file>] [--render <blocks>]\n", argv[0]);
    return 64;
  }
  const char* sysex_path = nullptr;
  const char* load_path = nullptr;
  int blocks = 200;
  for (int i = 7; i < argc; ++i) {
    if (std::strcmp(argv[i], "--sysex") == 0 && i + 1 < argc) sysex_path = argv[++i];
    else if (std::strcmp(argv[i], "--load") == 0 && i + 1 < argc) load_path = argv[++i];
    else if (std::strcmp(argv[i], "--render") == 0 && i + 1 < argc) blocks = std::atoi(argv[++i]);
  }
  void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!handle) { std::fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 2; }
  auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(handle, argv[2]));
  if (!factory) { std::fprintf(stderr, "factory not found\n"); return 3; }
  AudioComponentDescription desc{};
  desc.componentType = fourcc(argv[3]);
  desc.componentSubType = fourcc(argv[4]);
  desc.componentManufacturer = fourcc(argv[5]);
  AudioComponent comp = AudioComponentRegister(&desc, CFSTR("SysEx State Probe"), 0, factory);
  AudioUnit unit = nullptr;
  if (!comp || AudioComponentInstanceNew(comp, &unit) != noErr) { std::fprintf(stderr, "instance failed\n"); return 4; }
  UInt32 frames = kFrames;
  AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames,
                       sizeof(frames));
  AudioStreamBasicDescription fmt{};
  fmt.mSampleRate = 44100.0;
  fmt.mFormatID = kAudioFormatLinearPCM;
  fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
  fmt.mBytesPerPacket = sizeof(float);
  fmt.mFramesPerPacket = 1;
  fmt.mBytesPerFrame = sizeof(float);
  fmt.mChannelsPerFrame = 2;
  fmt.mBitsPerChannel = 32;
  AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &fmt, sizeof(fmt));
  UInt32 offline = 1;
  AudioUnitSetProperty(unit, kAudioUnitProperty_OfflineRender, kAudioUnitScope_Global, 0, &offline, sizeof(offline));
  if (AudioUnitInitialize(unit) != noErr) { std::fprintf(stderr, "initialize failed\n"); return 5; }
  std::this_thread::sleep_for(std::chrono::seconds(2));
  double sample_time = 0.0;
  if (!render(unit, 150, sample_time)) { std::fprintf(stderr, "render failed\n"); return 6; }
  if (load_path) {
    std::ifstream in(load_path, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(bytes.data()),
                                  static_cast<CFIndex>(bytes.size()));
    CFPropertyListRef saved = data ? CFPropertyListCreateWithData(nullptr, data, kCFPropertyListImmutable,
                                                                  nullptr, nullptr) : nullptr;
    if (data) CFRelease(data);
    const OSStatus status = saved ? AudioUnitSetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global,
                                                         0, &saved, sizeof(saved)) : -1;
    if (saved) CFRelease(saved);
    if (status != noErr) { std::fprintf(stderr, "load failed\n"); return 10; }
    std::printf("SYSEX_STATE loaded=%s\n", load_path);
  }
  if (sysex_path) {
    std::ifstream in(sysex_path, std::ios::binary);
    const std::vector<UInt8> sysex((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (sysex.empty() || MusicDeviceSysEx(unit, sysex.data(), static_cast<UInt32>(sysex.size())) != noErr) {
      std::fprintf(stderr, "sysex delivery failed\n");
      return 7;
    }
    std::printf("SYSEX_STATE delivered=%zu\n", sysex.size());
  }
  if (!render(unit, blocks, sample_time)) { std::fprintf(stderr, "render failed\n"); return 6; }
  // Let the emulator settle in real time too (its firmware runs on a worker).
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  if (!render(unit, 20, sample_time)) { std::fprintf(stderr, "render failed\n"); return 6; }
  CFPropertyListRef plist = nullptr;
  UInt32 size = sizeof(plist);
  if (AudioUnitGetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &plist, &size) != noErr ||
      !plist) {
    std::fprintf(stderr, "class info failed\n");
    return 8;
  }
  CFDataRef data = CFPropertyListCreateData(nullptr, plist, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
  CFRelease(plist);
  std::ofstream out(argv[6], std::ios::binary);
  out.write(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), CFDataGetLength(data));
  CFRelease(data);
  std::printf("SYSEX_STATE saved=%s\n", argv[6]);
  AudioUnitUninitialize(unit);
  AudioComponentInstanceDispose(unit);
  return out ? 0 : 9;
}
