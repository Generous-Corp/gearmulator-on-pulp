// AU parameter-surface probe. Loads one AU in-process (dlopen + factory, so
// the exact binary under test is measured and nothing is installed) and
// writes its complete global-scope parameter surface as JSON: id, name, unit,
// range, default, flags, clump, value strings, a value->text table over the
// parameter's integer grid, the text->value parse of every emitted text, and
// the text of that parsed value (an exact round trip renders the same text).
//
// Usage:
//   native_nodal_au_param_surface_probe <binary> <factory> <type> <subtype>
//       <manufacturer> <out.json> [--grid N]
// --grid N samples continuous parameters whose range is not an integer
// span at N+1 evenly spaced points (default 127). Integer-span parameters
// (max-min an integer <= 1024) are sampled at every integer.
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::string cf_to_string(CFStringRef s) {
  if (!s) return {};
  char buf[1024] = {0};
  if (!CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8)) return {};
  return buf;
}

std::string json_escape(const std::string& in) {
  std::string out;
  for (unsigned char c : in) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char tmp[8];
          std::snprintf(tmp, sizeof(tmp), "\\u%04x", c);
          out += tmp;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out;
}

std::string num(double v) {
  if (!std::isfinite(v)) return "null";
  char tmp[64];
  std::snprintf(tmp, sizeof(tmp), "%.9g", v);
  return tmp;
}

uint32_t fourcc(const char* s) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(s[0])) << 24) |
         (static_cast<uint32_t>(static_cast<unsigned char>(s[1])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(s[2])) << 8) |
         static_cast<uint32_t>(static_cast<unsigned char>(s[3]));
}

bool string_from_value(AudioUnit unit, AudioUnitParameterID id, float value, std::string& out) {
  AudioUnitParameterValue v = value;
  AudioUnitParameterStringFromValue sfv{};
  sfv.inParamID = id;
  sfv.inValue = &v;
  sfv.outString = nullptr;
  UInt32 size = sizeof(sfv);
  if (AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterStringFromValue,
                           kAudioUnitScope_Global, 0, &sfv, &size) != noErr)
    return false;
  out = cf_to_string(sfv.outString);
  if (sfv.outString) CFRelease(sfv.outString);
  return true;
}

bool value_from_string(AudioUnit unit, AudioUnitParameterID id, const std::string& text, float& out) {
  CFStringRef s = CFStringCreateWithCString(nullptr, text.c_str(), kCFStringEncodingUTF8);
  if (!s) return false;
  AudioUnitParameterValueFromString vfs{};
  vfs.inParamID = id;
  vfs.inString = s;
  UInt32 size = sizeof(vfs);
  const OSStatus status = AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterValueFromString,
                                               kAudioUnitScope_Global, 0, &vfs, &size);
  CFRelease(s);
  if (status != noErr) return false;
  out = vfs.outValue;
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 7) {
    std::fprintf(stderr,
                 "usage: %s <binary> <factory> <type> <subtype> <manufacturer> <out.json> [--grid N]\n",
                 argv[0]);
    return 64;
  }
  int grid = 127;
  for (int i = 7; i < argc; ++i)
    if (std::strcmp(argv[i], "--grid") == 0 && i + 1 < argc) grid = std::max(1, std::atoi(argv[++i]));
  void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!handle) { std::fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 2; }
  auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(handle, argv[2]));
  if (!factory) { std::fprintf(stderr, "factory %s not found\n", argv[2]); return 3; }
  AudioComponentDescription desc{};
  desc.componentType = fourcc(argv[3]);
  desc.componentSubType = fourcc(argv[4]);
  desc.componentManufacturer = fourcc(argv[5]);
  AudioComponent comp = AudioComponentRegister(&desc, CFSTR("Param Surface Probe"), 0, factory);
  if (!comp) { std::fprintf(stderr, "register failed\n"); return 4; }
  AudioUnit unit = nullptr;
  if (AudioComponentInstanceNew(comp, &unit) != noErr || !unit) { std::fprintf(stderr, "instance failed\n"); return 5; }
  if (AudioUnitInitialize(unit) != noErr) { std::fprintf(stderr, "initialize failed\n"); return 6; }

  UInt32 size = 0;
  Boolean writable = false;
  if (AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0,
                               &size, &writable) != noErr) {
    std::fprintf(stderr, "parameter list info failed\n");
    return 7;
  }
  std::vector<AudioUnitParameterID> ids(size / sizeof(AudioUnitParameterID));
  if (!ids.empty() &&
      AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0,
                           ids.data(), &size) != noErr) {
    std::fprintf(stderr, "parameter list failed\n");
    return 8;
  }

  FILE* out = std::fopen(argv[6], "w");
  if (!out) { std::fprintf(stderr, "cannot write %s\n", argv[6]); return 9; }
  std::fprintf(out, "{\"schema\":\"nodal.au-param-surface.v1\",\"binary\":\"%s\",\"count\":%zu,\"parameters\":[\n",
               json_escape(argv[1]).c_str(), ids.size());
  std::size_t failures = 0;
  for (std::size_t n = 0; n < ids.size(); ++n) {
    const auto id = ids[n];
    AudioUnitParameterInfo info{};
    UInt32 info_size = sizeof(info);
    const OSStatus info_status = AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterInfo,
                                                      kAudioUnitScope_Global, id, &info, &info_size);
    std::string name;
    if (info.flags & kAudioUnitParameterFlag_HasCFNameString) {
      name = cf_to_string(info.cfNameString);
      if (info.flags & kAudioUnitParameterFlag_CFNameRelease && info.cfNameString)
        CFRelease(info.cfNameString);
    } else {
      name = info.name;
    }
    std::string unit_name;
    if (info.unit == kAudioUnitParameterUnit_CustomUnit && info.unitName) unit_name = cf_to_string(info.unitName);
    AudioUnitParameterValue current = 0;
    AudioUnitGetParameter(unit, id, kAudioUnitScope_Global, 0, &current);
    std::fprintf(out,
                 "%s{\"id\":%u,\"info_status\":%d,\"name\":\"%s\",\"unit\":%u,\"unit_name\":\"%s\","
                 "\"min\":%s,\"max\":%s,\"default\":%s,\"current\":%s,\"flags\":%u,\"clump\":%u",
                 n ? ",\n" : "", id, static_cast<int>(info_status), json_escape(name).c_str(),
                 static_cast<unsigned>(info.unit), json_escape(unit_name).c_str(), num(info.minValue).c_str(),
                 num(info.maxValue).c_str(), num(info.defaultValue).c_str(), num(current).c_str(),
                 static_cast<unsigned>(info.flags), static_cast<unsigned>(info.clumpID));

    CFArrayRef strings = nullptr;
    UInt32 strings_size = sizeof(strings);
    if (AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterValueStrings, kAudioUnitScope_Global, id,
                             &strings, &strings_size) == noErr && strings) {
      std::fprintf(out, ",\"value_strings\":[");
      for (CFIndex i = 0; i < CFArrayGetCount(strings); ++i) {
        auto* s = static_cast<CFStringRef>(CFArrayGetValueAtIndex(strings, i));
        std::fprintf(out, "%s\"%s\"", i ? "," : "", json_escape(cf_to_string(s)).c_str());
      }
      std::fprintf(out, "]");
      CFRelease(strings);
    }

    // Value -> text over the grid, then text -> value of each emitted text.
    const double span = static_cast<double>(info.maxValue) - info.minValue;
    const bool integer_span = span > 0 && span <= 1024 && std::fabs(span - std::round(span)) < 1e-6 &&
                              std::fabs(info.minValue - std::round(info.minValue)) < 1e-6 && span >= 2;
    const int points = integer_span ? static_cast<int>(std::lround(span)) : grid;
    std::fprintf(out, ",\"grid\":\"%s\",\"text\":[", integer_span ? "integer" : "normalized");
    for (int k = 0; k <= points; ++k) {
      const float value = integer_span ? static_cast<float>(info.minValue + k)
                                       : static_cast<float>(info.minValue + span * k / points);
      std::string text;
      const bool ok = string_from_value(unit, id, value, text);
      float parsed = NAN;
      const bool parsed_ok = ok && value_from_string(unit, id, text, parsed);
      // Render the parsed value again: a text round trip is exact when the
      // text it parses to renders as the same text.
      std::string again;
      const bool again_ok = parsed_ok && string_from_value(unit, id, parsed, again);
      if (!ok) ++failures;
      std::fprintf(out, "%s[%s,%s,%s,%s]", k ? "," : "", num(value).c_str(),
                   ok ? ("\"" + json_escape(text) + "\"").c_str() : "null",
                   parsed_ok ? num(parsed).c_str() : "null",
                   again_ok ? ("\"" + json_escape(again) + "\"").c_str() : "null");
    }
    std::fprintf(out, "]}");
  }
  std::fprintf(out, "\n],\"clumps\":{");
  std::vector<UInt32> clumps;
  for (const auto id : ids) {
    AudioUnitParameterInfo info{};
    UInt32 info_size = sizeof(info);
    if (AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterInfo, kAudioUnitScope_Global, id, &info,
                             &info_size) != noErr)
      continue;
    if ((info.flags & kAudioUnitParameterFlag_CFNameRelease) && info.cfNameString) CFRelease(info.cfNameString);
    if (!(info.flags & kAudioUnitParameterFlag_HasClump)) continue;
    if (std::find(clumps.begin(), clumps.end(), info.clumpID) != clumps.end()) continue;
    clumps.push_back(info.clumpID);
    AudioUnitParameterNameInfo clump{};
    clump.inID = info.clumpID;
    clump.inDesiredLength = kAudioUnitParameterName_Full;
    UInt32 clump_size = sizeof(clump);
    std::string clump_name;
    if (AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterClumpName, kAudioUnitScope_Global, 0, &clump,
                             &clump_size) == noErr && clump.outName) {
      clump_name = cf_to_string(clump.outName);
      CFRelease(clump.outName);
    }
    std::fprintf(out, "%s\"%u\":\"%s\"", clumps.size() > 1 ? "," : "", info.clumpID,
                 json_escape(clump_name).c_str());
  }
  std::fprintf(out, "},\"string_from_value_failures\":%zu}\n", failures);
  std::fclose(out);
  std::printf("parameters=%zu string_from_value_failures=%zu\n", ids.size(), failures);
  AudioUnitUninitialize(unit);
  AudioComponentInstanceDispose(unit);
  return 0;
}
