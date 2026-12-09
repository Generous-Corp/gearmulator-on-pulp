#pragma once

#include <cstdint>

namespace xtJucePlugin
{
	struct WaveEditorStyle
	{
		// ARGB
		uint32_t colGraphLine = 0xffffffff;
		uint32_t colGraphLineHighlighted = 0xffffaa00;
		float graphLineThickness = 2.0f;
		float graphPointSize = 6.0f;
		float graphPointSizeHighlighted = graphPointSize * 2.0f;
	};
}
