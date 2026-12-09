#pragma once

// The unit and flags of one host-surface parameter in AU parameter info, as the original build of the same product
// reports them (measured against the original AUs): a two-state parameter is Boolean, another discrete one Indexed,
// a continuous one Generic and rampable; a parameter that drives derived parameters is a global meta parameter, which
// tells the host to re-read the others after it changes.

#include <AudioToolbox/AudioToolbox.h>

namespace pulpPluginLib
{
	struct GmAuParameterTraits
	{
		bool discrete = false;
		bool boolean = false;
		bool meta = false;
	};

	inline void gmApplyAuParameterTraits(AudioUnitParameterInfo& _info, const GmAuParameterTraits& _traits)
	{
		_info.unit = _traits.boolean ? kAudioUnitParameterUnit_Boolean
			: _traits.discrete ? kAudioUnitParameterUnit_Indexed : kAudioUnitParameterUnit_Generic;
		_info.flags |= kAudioUnitParameterFlag_IsHighResolution | kAudioUnitParameterFlag_CFNameRelease;
		if(!_traits.discrete)
			_info.flags |= kAudioUnitParameterFlag_CanRamp;
		if(_traits.meta)
			_info.flags |= kAudioUnitParameterFlag_IsGlobalMeta;
	}
}
