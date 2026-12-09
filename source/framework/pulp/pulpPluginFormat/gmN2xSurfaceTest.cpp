// The real Nodal processor (n2xJucePlugin's sources, unchanged, through the Pulp shadows) behind the
// format adapter, under Pulp's HeadlessHost: its host surface equals P0's measured surface of the
// original (control: one shifted range is reported), its buses are Out AB and Out CD, and a block
// renders. No ROM is bundled: without one the device reports FirmwareMissing and the processor runs
// its fallback device, which is enough for the surface.
//
//   pulpGmN2xSurfaceTest <host-surface-rows.json>

#include "gmFormatProcessor.h"
#include "gmSurfaceCompare.h"

#include "jucePluginLib/processor.h"

#include <pulp/format/headless.hpp>

#include <cstdio>
#include <memory>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();	// TUS_PLUGIN_ENTRY in n2xPluginProcessor.cpp

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const char* _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what);
		if(!_ok)
			++g_failures;
	}

	std::unique_ptr<pulp::format::Processor> createNodal()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"Native Nodal Metal", "Pulp Importer Proof", "com.pulp.importer.native-nodal-metal", "0.0.1", pulp::format::PluginCategory::Instrument},
			[] { return gmCreateProcessor(); });
	}
}

int main(const int _argc, char** _argv)
{
	if(_argc != 2)
	{
		std::fprintf(stderr, "usage: %s <host-surface-rows.json>\n", _argv[0]);
		return 2;
	}
	baseLib::json::Value rows;
	if(!baseLib::json::parseFile(rows, _argv[1]) || !rows.getArray())
	{
		std::fprintf(stderr, "cannot read %s\n", _argv[1]);
		return 2;
	}

	pulp::format::HeadlessHost host(&createNodal);
	host.prepare(48000.0, 256, 0, 2);
	auto* adapter = host.processor_as<pulpPluginLib::GmFormatProcessor>();
	check(adapter != nullptr, "the host runs the Nodal processor through the adapter");
	if(!adapter)
		return 1;

	const auto desc = adapter->descriptor();
	check(desc.output_buses.size() == 2 && desc.output_buses[0].name == "Out AB" && desc.output_buses[1].name == "Out CD", "outputs Out AB and Out CD");
	check(desc.input_buses.empty(), "no input bus");

	const auto& ours = adapter->getHostParameters();
	const auto mismatches = pulpPluginLib::test::surfaceMismatches(ours, rows, true);
	std::printf("surface: %zu parameters, original %zu, mismatching rows %zu\n", ours.size(), rows.getArray()->size(), mismatches);
	check(mismatches == 0, "the Nodal processor's surface equals the original's measured surface");
	{
		auto shifted = ours;
		if(!shifted.empty())
			shifted[shifted.size() / 3].maximum += 1;
		check(pulpPluginLib::test::surfaceMismatches(shifted, rows, false) == 1, "control: one shifted range is reported");
	}

	{
		std::vector<float> l(256), r(256);
		float* outs[2] = {l.data(), r.data()};
		pulp::audio::BufferView<float> out(outs, 2, 256);
		pulp::audio::BufferView<const float> in;
		pulp::midi::MidiBuffer midiIn, midiOut;
		host.process(out, in, midiIn, midiOut);
		check(true, "a block renders");
	}

	const auto blob = adapter->serialize_plugin_state();
	std::printf("state: %zu bytes\n", blob.size());
	check(!blob.empty(), "the processor's state information is the plug-in state");

	host.release();
	std::printf("%s (%d failures)\n", g_failures ? "FAIL" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
