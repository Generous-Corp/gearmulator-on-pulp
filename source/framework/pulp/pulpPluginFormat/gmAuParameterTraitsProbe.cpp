// The unit and flags a built product AU reports through kAudioUnitProperty_ParameterInfo, the way a host reads
// them: dlopen the bundle's executable, register its factory, instantiate, initialize, then ask for each parameter.
// Each expectation is <id>:<meta 0|1>:<unit>, or <id>@<AU value>=<text> for the text a host reads for that value
// (kAudioUnitProperty_ParameterStringFromValue); the run fails if any differs. No ROM is needed: the surface exists
// before the device boots.
//
//   pulpGmAuParameterTraitsProbe <executable> <factory symbol> <subtype> <id>:<meta>:<unit> | <id>@<value>=<text> [...]

#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>

#include <dlfcn.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
	OSType fourcc(const char* _s)
	{
		return static_cast<OSType>(_s[0]) << 24 | static_cast<OSType>(_s[1]) << 16 | static_cast<OSType>(_s[2]) << 8 | static_cast<OSType>(_s[3]);
	}
}

int main(const int _argc, char** _argv)
{
	if(_argc < 5 || std::strlen(_argv[3]) != 4)
	{
		std::fprintf(stderr, "usage: %s <executable> <factory symbol> <subtype> <id>:<meta>:<unit> [...]\n", _argv[0]);
		return 2;
	}
	void* handle = dlopen(_argv[1], RTLD_NOW | RTLD_LOCAL);
	if(!handle) { std::fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 2; }
	auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(handle, _argv[2]));
	if(!factory) { std::fprintf(stderr, "factory %s not found\n", _argv[2]); return 2; }

	AudioComponentDescription desc{kAudioUnitType_MusicDevice, fourcc(_argv[3]), fourcc("PImp"), 0, 0};
	const AudioComponent comp = AudioComponentRegister(&desc, CFSTR("Pulp Importer Proof: parameter traits probe"), 0, factory);
	AudioUnit unit = nullptr;
	if(!comp || AudioComponentInstanceNew(comp, &unit) != noErr || !unit) { std::fprintf(stderr, "cannot instantiate\n"); return 2; }
	if(AudioUnitInitialize(unit) != noErr) { std::fprintf(stderr, "cannot initialize\n"); return 2; }

	int failures = 0;
	for(int i = 4; i < _argc; ++i)
	{
		unsigned id = 0, meta = 0, unitType = 0;
		if(const char* at = std::strchr(_argv[i], '@'))
		{
			const char* eq = std::strchr(at, '=');
			if(!eq || std::sscanf(_argv[i], "%u@", &id) != 1) { std::fprintf(stderr, "bad expectation %s\n", _argv[i]); return 2; }
			const AudioUnitParameterValue value = static_cast<AudioUnitParameterValue>(std::atof(at + 1));
			AudioUnitParameterStringFromValue req{id, &value, nullptr};
			UInt32 sz = sizeof(req);
			char text[256] = {};
			if(AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterStringFromValue, kAudioUnitScope_Global, 0, &req, &sz) == noErr && req.outString)
			{
				CFStringGetCString(req.outString, text, sizeof(text), kCFStringEncodingUTF8);
				CFRelease(req.outString);
			}
			const bool ok = std::strcmp(text, eq + 1) == 0;
			std::printf("%s %u at %g: text '%s' (want '%s')\n", ok ? "ok  " : "FAIL", id, static_cast<double>(value), text, eq + 1);
			if(!ok)
				++failures;
			continue;
		}
		if(std::sscanf(_argv[i], "%u:%u:%u", &id, &meta, &unitType) != 3) { std::fprintf(stderr, "bad expectation %s\n", _argv[i]); return 2; }
		AudioUnitParameterInfo info{};
		UInt32 size = sizeof(info);
		if(AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterInfo, kAudioUnitScope_Global, id, &info, &size) != noErr)
		{
			std::printf("FAIL %u: no parameter info\n", id);
			++failures;
			continue;
		}
		char name[256] = {};
		if(info.cfNameString)
			CFStringGetCString(info.cfNameString, name, sizeof(name), kCFStringEncodingUTF8);
		const bool isMeta = (info.flags & kAudioUnitParameterFlag_IsGlobalMeta) != 0;
		const bool ok = isMeta == (meta != 0) && info.unit == static_cast<AudioUnitParameterUnit>(unitType);
		std::printf("%s %u '%s': meta %d (want %u), unit %u (want %u)\n", ok ? "ok  " : "FAIL", id, name, isMeta ? 1 : 0, meta,
			static_cast<unsigned>(info.unit), unitType);
		if(!ok)
			++failures;
		if(info.cfNameString && (info.flags & kAudioUnitParameterFlag_CFNameRelease))
			CFRelease(info.cfNameString);
	}
	AudioUnitUninitialize(unit);
	AudioComponentInstanceDispose(unit);
	std::printf("%d failure(s)\n", failures);
	return failures == 0 ? 0 : 1;
}
