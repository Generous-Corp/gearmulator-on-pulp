#pragma once

#include <cmath>

namespace pluginLib
{
	// Rounds to the nearest int as the JUCE build of parameter descriptions did for the default value of bipolar
	// parameters: half-way cases go to the even neighbour, so (-128 + 127) * 0.5 is 0, 2.5 is 2 and 3.5 is 4.
	// Measured against that build (tools/pulp/n6a-json, the rounding table on both sides); rounding away from
	// zero gave 25 wrong defaults across the shipped descriptions. Uses the default rounding mode, to nearest.
	inline int roundToIntLikeJuce(const float _value)
	{
		return static_cast<int>(std::nearbyint(static_cast<double>(_value)));
	}

	// The same rule for a double, as juce::roundToInt(double) rounds the value list's synthesized texts.
	inline int roundToIntLikeJuce(const double _value)
	{
		return static_cast<int>(std::nearbyint(_value));
	}
}
