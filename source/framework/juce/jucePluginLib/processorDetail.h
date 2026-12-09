#pragma once

// Shared by the two halves of pluginLib::Processor: processor.cpp (the JUCE audio processor) and
// processorCommon.cpp (everything that does not need JUCE).

#include <chrono>
#include <cstdint>

#include "bridgeLib/types.h"

namespace pluginLib::processorDetail
{
	inline constexpr char g_saveMagic[] = "DSP56300";
	inline constexpr uint32_t g_saveVersion = 2;
	inline constexpr const char* const g_defaultProgramName = "default";

	inline bridgeLib::SessionId generateRemoteSessionId()
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	}
}
