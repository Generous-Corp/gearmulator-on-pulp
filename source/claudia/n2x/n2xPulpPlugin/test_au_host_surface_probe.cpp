// AU host-surface behaviour probe. Loads one AU in-process (dlopen + factory;
// nothing is installed), renders offline blocks, and runs a script of steps
// against it, the way a host drives automation and session recall:
//
//   render:N                    render N blocks of 512 frames
//   set:<id>:<value>            AudioUnitSetParameter in AU units
//   expect:<id>:<value>         AudioUnitGetParameter must equal value
//   sethost:<name>:<source>     set a host-surface parameter by name, in source units
//   expecthost:<name>:<source>  host-surface parameter must read that source value
//   save:<plist> / load:<plist> kAudioUnitProperty_ClassInfo out / in
//   dump:<json>                 every listed and editor parameter value
//   routing:<json>              editor parameter ID -> host parameter per part
//
// Each step prints one line; the probe exits 1 if any expectation fails.
// Usage: native_nodal_au_host_surface_probe <binary> <factory> <subtype> <step>...
// PULP_NODAL_ROM must name the authorized ROM.
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "nodal_host_routing.hpp"

using namespace pulp_importer_native_nodal;

namespace {

uint32_t fourcc(const char* s) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(s[0])) << 24) |
         (static_cast<uint32_t>(static_cast<unsigned char>(s[1])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(s[2])) << 8) |
         static_cast<uint32_t>(static_cast<unsigned char>(s[3]));
}

const NodalHostParamSpec* by_name(const std::string& name) {
  for (const auto& spec : kNodalHostSurface)
    if (spec.name == name) return &spec;
  return nullptr;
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
    // Let the main-thread listener queue drain between blocks.
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.001, false);
  }
  return true;
}

bool save_class_info(AudioUnit unit, const std::string& path) {
  CFPropertyListRef plist = nullptr;
  UInt32 size = sizeof(plist);
  if (AudioUnitGetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &plist, &size) != noErr ||
      !plist)
    return false;
  CFDataRef data = CFPropertyListCreateData(nullptr, plist, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
  CFRelease(plist);
  if (!data) return false;
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), CFDataGetLength(data));
  CFRelease(data);
  return static_cast<bool>(out);
}

bool load_class_info(AudioUnit unit, const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (bytes.empty()) return false;
  CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(bytes.data()),
                                static_cast<CFIndex>(bytes.size()));
  CFPropertyListRef plist = CFPropertyListCreateWithData(nullptr, data, kCFPropertyListImmutable, nullptr, nullptr);
  CFRelease(data);
  if (!plist) return false;
  const OSStatus status = AudioUnitSetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0,
                                               &plist, sizeof(plist));
  CFRelease(plist);
  return status == noErr;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: %s <binary> <factory> <subtype> <step>...\n", argv[0]);
    return 64;
  }
  void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!handle) { std::fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 2; }
  auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(handle, argv[2]));
  if (!factory) { std::fprintf(stderr, "factory not found\n"); return 3; }
  AudioComponentDescription desc{};
  desc.componentType = kAudioUnitType_MusicDevice;
  desc.componentSubType = fourcc(argv[3]);
  desc.componentManufacturer = fourcc("PImp");
  AudioComponent comp = AudioComponentRegister(&desc, CFSTR("Host Surface Probe"), 0, factory);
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
  int failures = 0;
  const auto get = [&](AudioUnitParameterID id, float& value) {
    return AudioUnitGetParameter(unit, id, kAudioUnitScope_Global, 0, &value) == noErr;
  };
  for (int i = 4; i < argc; ++i) {
    const std::string step = argv[i];
    const auto colon = step.find(':');
    const std::string verb = step.substr(0, colon);
    const std::string rest = colon == std::string::npos ? "" : step.substr(colon + 1);
    const auto last = rest.rfind(':');
    const std::string key = rest.substr(0, last);
    const std::string arg = last == std::string::npos ? "" : rest.substr(last + 1);
    bool ok = true;
    std::string detail;
    if (verb == "render") {
      ok = render(unit, std::stoi(rest), sample_time);
    } else if (verb == "set" || verb == "expect") {
      const auto id = static_cast<AudioUnitParameterID>(std::stoul(key));
      const float value = std::stof(arg);
      if (verb == "set") {
        ok = AudioUnitSetParameter(unit, id, kAudioUnitScope_Global, 0, value, 0) == noErr;
      } else {
        float actual = NAN;
        ok = get(id, actual) && std::fabs(actual - value) < 1e-4f;
        detail = " actual=" + std::to_string(actual);
      }
    } else if (verb == "sethost" || verb == "expecthost") {
      const auto* spec = by_name(key);
      if (!spec) {
        ok = false;
        detail = " unknown parameter";
      } else if (verb == "sethost") {
        ok = AudioUnitSetParameter(unit, spec->id, kAudioUnitScope_Global, 0,
                                   nodal_host_to_au(*spec, std::stof(arg)), 0) == noErr;
      } else {
        float actual = NAN;
        ok = get(spec->id, actual) && nodal_host_from_au(*spec, actual) == std::stoi(arg);
        detail = " actual=" + std::to_string(nodal_host_from_au(*spec, actual)) +
                 " text=" + std::string(nodal_host_text(*spec, nodal_host_from_au(*spec, actual)));
      }
    } else if (verb == "save") {
      ok = save_class_info(unit, rest);
    } else if (verb == "load") {
      ok = load_class_info(unit, rest);
    } else if (verb == "routing") {
      const auto& routing = nodal_host_routing();
      std::ofstream out(rest);
      const auto host = [](int slot) -> std::string {
        if (slot < 0) return "null";
        const auto& spec = kNodalHostSurface[static_cast<std::size_t>(slot)];
        return "{\"id\":" + std::to_string(spec.id) + ",\"name\":\"" + std::string(spec.name) + "\"}";
      };
      out << "{\"editor\":[";
      for (std::size_t m = 0; m < kNodalUiManifest.size(); ++m) {
        out << (m ? "," : "") << "{\"editor_id\":" << 100 + m << ",\"editor_name\":\"" << kNodalUiManifest[m].id
            << "\",\"parts\":[";
        for (int p = 0; p < 4; ++p) out << (p ? "," : "") << host(routing.of_ui[m][p]);
        out << "]}";
      }
      const auto base = 100 + kNodalUiManifest.size();
      for (std::size_t i = 0; i < kNodalPerformanceManifest.size(); ++i) {
        const int slot = static_cast<int>(i) == kNodalOutModeAbIndex || static_cast<int>(i) == kNodalOutModeCdIndex
                             ? routing.of_out_mode : routing.of_performance[i];
        out << ",{\"editor_id\":" << base + i << ",\"editor_name\":\"" << kNodalPerformanceManifest[i].id
            << "\",\"parts\":[" << host(slot) << "]}";
      }
      const auto tail = base + kNodalPerformanceManifest.size();
      out << ",{\"editor_id\":" << tail << ",\"editor_name\":\"selected_part\",\"parts\":[" << host(routing.of_selected_part) << "]}";
      out << ",{\"editor_id\":" << tail + 1 << ",\"editor_name\":\"master_volume\",\"parts\":[null]}";
      out << ",{\"editor_id\":" << tail + 2 << ",\"editor_name\":\"ring_mod\",\"parts\":[";
      for (int p = 0; p < 4; ++p) out << (p ? "," : "") << host(routing.of_ring[p]);
      out << "]}";
      for (int slot = 0; slot < 4; ++slot)
        out << ",{\"editor_id\":" << tail + 3 + slot << ",\"editor_name\":\"perf_slot_active_" << char('a' + slot)
            << "\",\"parts\":[" << host(routing.of_slot_active[slot]) << "]}";
      out << "],\"routes\":[";
      static constexpr const char* kKinds[] = {"none", "editor_ui", "editor_ring", "editor_performance",
                                              "editor_selected_part", "editor_slot_active", "out_mode", "multi"};
      for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k)
        out << (k ? "," : "") << "{\"id\":" << kNodalHostSurface[k].id << ",\"name\":\"" << kNodalHostSurface[k].name
            << "\",\"route\":\"" << kKinds[static_cast<int>(routing.routes[k].kind)] << "\",\"index\":"
            << routing.routes[k].index << ",\"min\":" << kNodalHostSurface[k].minimum
            << ",\"max\":" << kNodalHostSurface[k].maximum << "}";
      out << "],\"unrouted\":" << routing.unrouted << "}\n";
      ok = static_cast<bool>(out) && routing.unrouted == 0;
      detail = " unrouted=" + std::to_string(routing.unrouted);
    } else if (verb == "dump") {
      std::ofstream out(rest);
      out << "{\"host\":{";
      for (std::size_t k = 0; k < kNodalHostSurface.size(); ++k) {
        float value = NAN;
        get(kNodalHostSurface[k].id, value);
        out << (k ? "," : "") << "\"" << kNodalHostSurface[k].name << "\":"
            << nodal_host_from_au(kNodalHostSurface[k], value);
      }
      out << "},\"editor\":{";
      for (AudioUnitParameterID id = 100; id < 246; ++id) {
        float value = NAN;
        const bool read = get(id, value);
        out << (id > 100 ? "," : "") << "\"" << id << "\":" << (read && std::isfinite(value) ? value : -9999);
      }
      out << "}}\n";
      ok = static_cast<bool>(out);
    } else {
      ok = false;
      detail = " unknown step";
    }
    std::printf("HOST_SURFACE_STEP %s %s%s\n", ok ? "PASS" : "FAIL", step.c_str(), detail.c_str());
    if (!ok) ++failures;
  }
  std::printf("HOST_SURFACE_RESULT failures=%d\n", failures);
  AudioUnitUninitialize(unit);
  AudioComponentInstanceDispose(unit);
  return failures ? 1 : 0;
}
