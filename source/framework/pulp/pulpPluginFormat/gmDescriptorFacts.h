#pragma once

// What each product's descriptor says about its buses and MIDI, for GmPluginInfo::facts: a host's scan reads the descriptor
// and nothing else, so the product's processor (ROM loading, device construction) is not made for it. Each list is the
// BusesProperties of the product's processor constructor with JucePlugin_IsSynth set, and the MIDI flags its processor
// reports. The AU, CLAP and VST3 entry points of a product share one list; the descriptor test in
// tools/pulp/gates compares the descriptor a host reads with and without them.

#include "gmFormatProcessor.h"

namespace pulpPluginLib
{
	// the Virus line (Osirus, OsTIrus): input "Input", outputs "Output", "Out 2", "Out 3", and on the TI "USB 1" to "USB 3"
	inline GmDescriptorFacts gmFactsVirus(const bool _ti)
	{
		GmDescriptorFacts f;
		f.inputs = {{"Input", 2}};
		f.outputs = {{"Output", 2}, {"Out 2", 2}, {"Out 3", 2}};
		if(_ti)
			f.outputs.insert(f.outputs.end(), {{"USB 1", 2}, {"USB 2", 2}, {"USB 3", 2}});
		return f;
	}

	// Vavra: input "Input", outputs "Output", "Out 2", "Out 3"
	inline GmDescriptorFacts gmFactsMq()
	{
		GmDescriptorFacts f;
		f.inputs = {{"Input", 2}};
		f.outputs = {{"Output", 2}, {"Out 2", 2}, {"Out 3", 2}};
		return f;
	}

	// JE-8086: output "Out AB", input "Input"
	inline GmDescriptorFacts gmFactsJe()
	{
		GmDescriptorFacts f;
		f.inputs = {{"Input", 2}};
		f.outputs = {{"Out AB", 2}};
		return f;
	}

	// Nodal Red 2x: outputs "Out AB", "Out CD", no input
	inline GmDescriptorFacts gmFactsNodal()
	{
		GmDescriptorFacts f;
		f.outputs = {{"Out AB", 2}, {"Out CD", 2}};
		return f;
	}
}
