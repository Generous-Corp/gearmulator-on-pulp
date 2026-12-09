// gmApplyAuParameterTraits: the unit and flags the AU adapter reports for a host-surface parameter. Each rule is
// checked on its own and against its neighbours, so a parameter never gains a flag or unit that belongs to another.
//
//   pulpGmAuParameterInfoTest

#include "gmAuParameterInfo.h"

#include <cstdio>

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const char* _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what);
		if(!_ok)
			++g_failures;
	}

	AudioUnitParameterInfo info(const pulpPluginLib::GmAuParameterTraits& _traits)
	{
		AudioUnitParameterInfo i{};
		i.flags = kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable;
		pulpPluginLib::gmApplyAuParameterTraits(i, _traits);
		return i;
	}

	bool has(const AudioUnitParameterInfo& _i, const AudioUnitParameterOptions _flag) { return (_i.flags & _flag) != 0; }
}

int main()
{
	const auto meta = info({false, false, true});
	check(has(meta, kAudioUnitParameterFlag_IsGlobalMeta), "a parameter with derived parameters is a global meta parameter");
	check(!has(meta, kAudioUnitParameterFlag_IsElementMeta), "it is not an element meta parameter");

	const auto plain = info({false, false, false});
	check(!has(plain, kAudioUnitParameterFlag_IsGlobalMeta), "a parameter without derived parameters is not a meta parameter");
	check(plain.unit == kAudioUnitParameterUnit_Generic && has(plain, kAudioUnitParameterFlag_CanRamp), "a continuous parameter is Generic and rampable");

	const auto two = info({true, true, false});
	check(two.unit == kAudioUnitParameterUnit_Boolean, "a two-state parameter is Boolean");
	check(!has(two, kAudioUnitParameterFlag_CanRamp), "a two-state parameter does not ramp");

	const auto indexed = info({true, false, false});
	check(indexed.unit == kAudioUnitParameterUnit_Indexed, "another discrete parameter is Indexed");

	const auto metaDiscrete = info({true, false, true});
	check(metaDiscrete.unit == kAudioUnitParameterUnit_Indexed && has(metaDiscrete, kAudioUnitParameterFlag_IsGlobalMeta),
		"a discrete meta parameter keeps its unit and gains the meta flag");

	check(has(plain, kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable) &&
		has(plain, kAudioUnitParameterFlag_IsHighResolution) && has(plain, kAudioUnitParameterFlag_CFNameRelease),
		"the flags the SDK set are kept, with high resolution and the released CF name");

	std::printf("%d failure(s)\n", g_failures);
	return g_failures == 0 ? 0 : 1;
}
