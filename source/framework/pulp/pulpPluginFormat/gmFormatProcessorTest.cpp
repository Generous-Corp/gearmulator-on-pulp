// The format adapter over a product processor, hosted by Pulp's HeadlessHost, on the dummy device
// with Nodal's parameter descriptions (no ROM, no product):
//  1. the parameter surface the adapter publishes equals the measured surface of the original
//     (a rows file: id, order, name, range, default, discrete);
//     control: the same comparison against a copy with one shifted range must report that row;
//  2. a host write reaches the parameter, as the original framework's host automation did; control: before a block is
//     processed it has not;
//  3. a change the plug-in makes reaches the host's store, and its echo is not counted twice;
//  4. the AU units match P0's measured rule on a discrete and a continuous parameter;
//  5. a host without transport sends the device no MIDI clock, as the original framework's play head gives no tempo then (ProcessContext's
//     tempo is a 120 BPM default); control: a host that supplies a 120 BPM tempo does clock the device;
//  6. teardown, twenty times: no access to the processor's parameters once it is gone (seen under AddressSanitizer);
//  8. the host state carries the parameter values beside the processor's bytes (gmStateValues.h), and the store is left out of it.
//
//   pulpGmFormatProcessorTest <parameterDescriptions_n2x.json> <host-surface-rows.json>

#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"
#include "gmSurfaceCompare.h"

#include "jucePluginLib/controller.h"
#include "jucePluginLib/dummydevice.h"
#include "jucePluginLib/parameter.h"

#include "baseLib/json.h"

#include <pulp/format/headless.hpp>
#include <pulp/format/plugin_state_io.hpp>

#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace
{
	std::string g_json;
	const char* g_names[] = {"descriptions"};
	const char* g_original[] = {"descriptions.json"};
	int g_failures = 0;

	void check(const bool _ok, const char* _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what);
		if(!_ok)
			++g_failures;
	}

	const char* getResource(const char*, int& _size)
	{
		_size = static_cast<int>(g_json.size());
		return g_json.data();
	}

	std::atomic<int> g_clockTicks{0};

	// the dummy device, counting the MIDI clock that reaches it
	class ClockCountingDevice final : public pluginLib::DummyDevice
	{
	public:
		explicit ClockCountingDevice(const synthLib::DeviceCreateParams& _p) : DummyDevice(_p) {}
	protected:
		bool sendMidi(const synthLib::SMidiEvent& _ev, std::vector<synthLib::SMidiEvent>&) override
		{
			if(_ev.sysex.empty() && _ev.a == 0xf8)
				g_clockTicks.fetch_add(1, std::memory_order_relaxed);
			return false;
		}
	};

	class TestController final : public pluginLib::Controller
	{
	public:
		explicit TestController(pluginLib::Processor& _p) : Controller(_p, "descriptions.json")
		{
			registerParams(_p.getParameterHost(), [](const uint8_t _part, const bool _nonPart)
			{
				if(_nonPart)
					return std::string();
				const char t[2] = {static_cast<char>('A' + _part), 0};
				return std::string(t);
			});
		}
		void sendParameterChange(const pluginLib::Parameter&, pluginLib::ParamValue, pluginLib::Parameter::Origin) override {}
		bool parseSysexMessage(const pluginLib::SysEx&, synthLib::MidiEventSource) override { return false; }
		void onStateLoaded() override {}
		uint8_t getPartCount() const override { return 4; }
	};

	class TestProcessor final : public pluginLib::Processor
	{
	public:
		TestProcessor() : Processor(BusesProperties().withOutput("Out AB", pluginLib::stereoBus(), true).withOutput("Out CD", pluginLib::stereoBus(), true),
			Properties{"NodalRed2x", "The Usual Suspects", true, true, false, false, "Tn2x", "", {1, g_original, g_names, &getResource}})
		{
		}
		synthLib::Device* newDevice(const synthLib::DeviceCreateParams&) override { return new ClockCountingDevice({}); }
		pluginLib::Controller* createController() override { return new TestController(*this); }
	};

	std::unique_ptr<pulp::format::Processor> createAdapter()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"GM adapter test", "Pulp Importer Proof", "com.pulp.importer.gm-adapter-test", "0.0.1", pulp::format::PluginCategory::Instrument},
			[] { return std::make_unique<TestProcessor>(); });
	}

	std::unique_ptr<pulp::format::Processor> createAdapterWithState(const bool _carries)
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"GM adapter test", "Pulp Importer Proof", "com.pulp.importer.gm-adapter-test", "0.0.1",
				pulp::format::PluginCategory::Instrument, std::nullopt, _carries},
			[] { return std::make_unique<TestProcessor>(); });
	}
	// a product that sets its own rate of parameter changes to the device (the Virus TI's)
	std::unique_ptr<pulp::format::Processor> createPacedAdapter()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"GM adapter test", "Pulp Importer Proof", "com.pulp.importer.gm-adapter-test", "0.0.1",
				pulp::format::PluginCategory::Instrument, std::nullopt, false, 100.0},
			[] { return std::make_unique<TestProcessor>(); });
	}
	// the rate the Virus TI products set
	std::unique_ptr<pulp::format::Processor> createTiRateAdapter()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"GM adapter test", "Pulp Importer Proof", "com.pulp.importer.gm-adapter-test", "0.0.1",
				pulp::format::PluginCategory::Instrument, std::nullopt, false, 500.0},
			[] { return std::make_unique<TestProcessor>(); });
	}
	std::unique_ptr<pulp::format::Processor> createPacedCarryingAdapter()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(
			pulpPluginLib::GmPluginInfo{"GM adapter test", "Pulp Importer Proof", "com.pulp.importer.gm-adapter-test", "0.0.1",
				pulp::format::PluginCategory::Instrument, std::nullopt, true, 100.0},
			[] { return std::make_unique<TestProcessor>(); });
	}
	std::unique_ptr<pulp::format::Processor> createPlainAdapter() { return createAdapterWithState(false); }
	std::unique_ptr<pulp::format::Processor> createCarryingAdapter() { return createAdapterWithState(true); }

	std::atomic<int> g_made{0};

	pulpPluginLib::GmPluginInfo scanInfo(std::optional<pulpPluginLib::GmDescriptorFacts> _facts)
	{
		return pulpPluginLib::GmPluginInfo{"GM adapter test", "Pulp Importer Proof", "com.pulp.importer.gm-adapter-test", "0.0.1",
			pulp::format::PluginCategory::Instrument, std::move(_facts)};
	}

	// Nodal's buses; this test's processor produces no MIDI, which the product's does
	pulpPluginLib::GmDescriptorFacts scanFacts()
	{
		auto f = pulpPluginLib::gmFactsNodal();
		f.producesMidi = false;
		return f;
	}

	std::unique_ptr<pluginLib::Processor> scanFactory()
	{
		++g_made;
		return std::make_unique<TestProcessor>();
	}

	std::unique_ptr<pulp::format::Processor> createLazyAdapter()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(scanInfo(scanFacts()), &scanFactory);
	}

	void processOneBlock(pulp::format::HeadlessHost& _host)
	{
		std::vector<float> l(64), r(64);
		float* outs[2] = {l.data(), r.data()};
		pulp::audio::BufferView<float> out(outs, 2, 64);
		pulp::audio::BufferView<const float> in;
		pulp::midi::MidiBuffer midiIn, midiOut;
		_host.process(out, in, midiIn, midiOut);
	}

	void spin(const double _seconds)
	{
		const auto end = CFAbsoluteTimeGetCurrent() + _seconds;
		while(CFAbsoluteTimeGetCurrent() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, true);
	}
}

int main(const int _argc, char** _argv)
{
	// This test builds adapters whose facts deliberately differ from its processor; with the strict-facts switch set (meant for the
	// per-product descriptor-facts tests) the adapter would abort instead of the test reporting a failure.
	unsetenv("GM_PULP_FACTS_STRICT");
	if(_argc != 3)
	{
		std::fprintf(stderr, "usage: %s <parameterDescriptions_n2x.json> <host-surface-rows.json>\n", _argv[0]);
		return 2;
	}
	{
		std::ifstream f(_argv[1], std::ios::binary);
		std::stringstream ss;
		ss << f.rdbuf();
		g_json = ss.str();
	}
	baseLib::json::Value rows;
	if(g_json.empty() || !baseLib::json::parseFile(rows, _argv[2]) || !rows.getArray())
	{
		std::fprintf(stderr, "cannot read the inputs\n");
		return 2;
	}

	pulp::format::HeadlessHost host(&createAdapter);
	host.prepare(48000.0, 64, 0, 2);
	auto* adapter = host.processor_as<pulpPluginLib::GmFormatProcessor>();
	check(adapter != nullptr, "the host runs the adapter");
	if(!adapter)
		return 1;

	const auto desc = adapter->descriptor();
	for(const auto& b : desc.output_buses)
		std::printf("  output bus %s\n", b.name.c_str());
	check(desc.output_buses.size() == 2 && desc.output_buses[0].name == "Out AB" && desc.output_buses[1].name == "Out CD", "outputs Out AB and Out CD from the processor's buses");
	check(desc.input_buses.empty(), "no input bus: the processor declares none");
	check(desc.accepts_midi, "accepts MIDI as the processor says");

	// 0. a parameter nothing has stored yet holds its default in the host's store, which is what the host's parameter objects
	// show: a state saved from the store and restored copies the store into those objects, so a store at the range start
	// would change what the host reads (the original's parameters start at the default)
	{
		size_t untouched = 0, wrong = 0;
		std::string first;
		for(const auto& hp : adapter->getHostParameters())
		{
			if(hp.parameter->hasStoredValue())
				continue;
			++untouched;
			const auto want = static_cast<float>(std::clamp(hp.defaultValue, hp.minimum, hp.maximum));
			const auto have = host.state().get_value(static_cast<pulp::state::ParamID>(hp.id));
			if(std::fabs(have - want) > 0.5f && !wrong++)
				first = hp.parameter->getName() + " default " + std::to_string(want) + " store " + std::to_string(have);
		}
		std::printf("untouched parameters: %zu, store not at the default: %zu%s%s\n", untouched, wrong, wrong ? ", first: " : "", first.c_str());
		check(untouched > 0 && wrong == 0, "an unstored parameter holds its default in the store");
		// and a state saved now and restored leaves each such parameter where the host reads it
		const auto blob = pulp::format::plugin_state_io::serialize(host.state(), *adapter);
		check(pulp::format::plugin_state_io::deserialize(blob, host.state(), *adapter), "the host state is saved and restored");
		size_t moved = 0;
		for(const auto& hp : adapter->getHostParameters())
		{
			if(hp.parameter->hasStoredValue())
				continue;
			const auto want = static_cast<float>(std::clamp(hp.defaultValue, hp.minimum, hp.maximum));
			if(std::fabs(host.state().get_value(static_cast<pulp::state::ParamID>(hp.id)) - want) > 0.5f)
				++moved;
		}
		check(moved == 0, "a restore leaves an unstored parameter at its default");
	}

	// 1. surface
	const auto& ours = adapter->getHostParameters();
	const auto mismatches = pulpPluginLib::test::surfaceMismatches(ours, rows, true);
	std::printf("surface: %zu parameters, original %zu, mismatching rows %zu\n", ours.size(), rows.getArray()->size(), mismatches);
	check(mismatches == 0, "the parameter surface equals the original's measured surface");
	{
		auto shifted = ours;
		if(!shifted.empty())
			shifted[shifted.size() / 2].maximum += 1;
		check(pulpPluginLib::test::surfaceMismatches(shifted, rows, false) == 1, "control: one shifted range is reported");
	}

	// pick a discrete and a continuous parameter with room to move
	const pulpPluginLib::GmFormatProcessor::HostParameter* disc = nullptr;
	const pulpPluginLib::GmFormatProcessor::HostParameter* cont = nullptr;
	for(const auto& p : ours)
	{
		if(p.maximum - p.minimum < 3)
			continue;
		if(p.discrete && !disc)
			disc = &p;
		if(!p.discrete && !cont)
			cont = &p;
	}
	check(disc && cont, "found a discrete and a continuous parameter");
	if(!disc || !cont)
		return 1;

	// 2. host write outside a block (a host that sets a value and saves without rendering): it reaches the
	// parameter at once, as the original framework's wrappers set the parameter when the host does
	{
		const auto id = static_cast<pulp::state::ParamID>(cont->id);
		const int before = cont->parameter->getUnnormalizedValue();
		const int target = before == cont->maximum ? cont->minimum : cont->maximum;
		const auto applied = adapter->getHostWritesApplied();
		host.state().set_value(id, static_cast<float>(target));
		check(cont->parameter->getUnnormalizedValue() == target, "a host write reaches the parameter at once, without a block");
		check(adapter->getHostWritesApplied() == applied + 1, "exactly one host write applied");
		processOneBlock(host);
		spin(0.1);
		processOneBlock(host);
		check(adapter->getHostWritesApplied() == applied + 1, "its echo is not applied again");
	}

	// 2b. host write with the audio (automation, set_value_rt): applied in that block
	{
		const auto id = static_cast<pulp::state::ParamID>(cont->id);
		const int before = cont->parameter->getUnnormalizedValue();
		const int target = before == cont->maximum ? cont->minimum : cont->maximum;
		host.state().set_value_rt(id, static_cast<float>(target));
		check(cont->parameter->getUnnormalizedValue() == before, "control: a real-time write is not applied before its block");
		processOneBlock(host);
		check(cont->parameter->getUnnormalizedValue() == target, "a real-time host write (automation) reaches the parameter in its block");
	}

	// 2c. automation between device steps: the host writes values the device rounds, two blocks in a row, then the main
	// loop turns (where the parameter's change listener runs). The store keeps the host's own values and nothing is
	// written back into it: a write there is what a format adapter reports to the host as a plug-in edit (a CLAP host
	// then stops playing its automation into the parameter). The second write lands before the main loop turns, so a
	// fix that compared the rounded value with the store would still write the first one back. Then the same for a
	// host write outside a block (a stopped host's sweep). Control: test 3 and 3b, a plug-in change still publishes
	{
		const auto id = static_cast<pulp::state::ParamID>(cont->id);
		const auto lo = static_cast<float>(cont->minimum);
		const auto hi = static_cast<float>(cont->maximum);
		std::atomic<int> writes{0};
		auto listener = host.state().add_listener([&](const pulp::state::ParamID _id, float) { if(_id == id) writes.fetch_add(1); },
			pulp::state::ListenerThread::Audio);
		const auto published = adapter->getPluginChangesPublished();

		const float first = lo + 1.4f, second = hi - 1.3f;
		host.state().set_value_rt(id, first);
		processOneBlock(host);
		host.state().set_value_rt(id, second);
		processOneBlock(host);
		const int hostWrites = writes.load();
		spin(0.3);
		processOneBlock(host);
		spin(0.1);
		std::printf("automation: host writes %d, store writes after them %d, store %.3f (sent %.3f), parameter %d\n", hostWrites,
			writes.load() - hostWrites, host.state().get_value(id), second, static_cast<int>(cont->parameter->getUnnormalizedValue()));
		check(cont->parameter->getUnnormalizedValue() == static_cast<int>(std::lround(second)), "automation reaches the parameter, rounded to its step");
		check(writes.load() == hostWrites, "nothing writes the rounded value back into the host's store (no echo of host automation)");
		check(host.state().get_value(id) == second, "the store holds the host's latest value");
		check(adapter->getPluginChangesPublished() == published, "host automation is not published as a plug-in change");

		const float third = lo + 2.6f;
		const int before = writes.load();
		host.state().set_value(id, third);
		spin(0.3);
		processOneBlock(host);
		spin(0.1);
		check(cont->parameter->getUnnormalizedValue() == static_cast<int>(std::lround(third)), "a host write outside a block reaches the parameter, rounded");
		check(writes.load() == before + 1 && host.state().get_value(id) == third, "and is not written back either");
		check(adapter->getPluginChangesPublished() == published, "nor published");
	}

	// 2e. two parameters for one device value (the second derives the first's value): a derived change is published,
	// so the host sees the second follow the first; but not while the host automates the second itself, where the
	// published value would replace the host's automation in the store (both automated at once, one would fight the
	// other every block)
	{
		const pulpPluginLib::GmFormatProcessor::HostParameter* src = nullptr;
		const pulpPluginLib::GmFormatProcessor::HostParameter* der = nullptr;
		for(const auto& hp : ours)
		{
			for(auto* d : hp.parameter->getDerivedParameters())
				for(const auto& other : ours)
					if(other.parameter == d && !src && other.maximum - other.minimum >= 5 && hp.maximum > hp.minimum)
					{
						src = &hp;
						der = &other;
					}
		}
		check(src && der, "found a parameter with a derived parameter");
		if(src && der)
		{
			std::printf("derived pair: %s -> %s\n", src->parameter->getName().c_str(), der->parameter->getName().c_str());
			const auto sid = static_cast<pulp::state::ParamID>(src->id);
			const auto did = static_cast<pulp::state::ParamID>(der->id);
			const auto dlo = static_cast<float>(der->minimum);

			// both automated: the host's value for the derived parameter stays in the store
			const float dv = dlo + 3.3f, sv = static_cast<float>(src->maximum);
			host.state().set_value_rt(did, dv);
			const float hostStored = host.state().get_value(did);	// the store's own step applies (a discrete parameter)
			processOneBlock(host);
			// the next block moves only the source (the derived parameter's envelope has not changed since)
			host.state().set_value_rt(sid, sv);
			processOneBlock(host);
			spin(0.2);
			processOneBlock(host);
			std::printf("both automated: derived store %.3f (host wrote %.3f), source sets it to %.0f\n", host.state().get_value(did), hostStored, sv);
			check(host.state().get_value(did) == hostStored && hostStored != sv, "a derived change does not replace the host's automation of the derived parameter");

			// the host automates only the source, the derived one is left alone for longer than the automation window
			spin(0.7);
			const float sv2 = static_cast<float>(src->minimum);
			host.state().set_value_rt(sid, sv2);
			processOneBlock(host);
			spin(0.3);
			processOneBlock(host);
			std::printf("source only: derived store %.3f, derived parameter %d\n", host.state().get_value(did), static_cast<int>(der->parameter->getUnnormalizedValue()));
			check(std::lround(host.state().get_value(did)) == der->parameter->getUnnormalizedValue() && host.state().get_value(did) != hostStored,
				"control: with the derived parameter not under host automation, its derived change is published");
		}
	}

	// 2f. the device answers a host write with the same value (a parameter change it sends back, taken as a preset
	// change), and the answer arrives after the host has already moved on: it sets the parameter back to the older
	// value as a device change. While the host automates the parameter that must not be written back into the
	// store (a plug-in edit to the host), and the parameter returns to the host's value. Control: test 3b, a device
	// change on a parameter the host is not automating, still reaches the store
	{
		const auto id = static_cast<pulp::state::ParamID>(cont->id);
		std::atomic<int> writes{0};
		auto listener = host.state().add_listener([&](const pulp::state::ParamID _id, float) { if(_id == id) writes.fetch_add(1); },
			pulp::state::ListenerThread::Audio);
		const auto published = adapter->getPluginChangesPublished();
		const float first = static_cast<float>(cont->minimum) + 4.6f;
		const float sent = static_cast<float>(cont->minimum) + 6.4f;
		host.state().set_value_rt(id, first);
		processOneBlock(host);
		host.state().set_value_rt(id, sent);
		processOneBlock(host);
		const int hostWrites = writes.load();
		const int rounded = static_cast<int>(std::lround(sent));
		check(cont->parameter->getUnnormalizedValue() == rounded, "the host writes reach the parameter, rounded");
		cont->parameter->setValueFromSynth(static_cast<int>(std::lround(first)), pluginLib::Parameter::Origin::PresetChange);	// the device's late answer to the first
		spin(0.3);
		processOneBlock(host);
		spin(0.1);
		std::printf("device answer: store writes after the host's %d, store %.3f (sent %.3f), published %llu\n", writes.load() - hostWrites,
			host.state().get_value(id), sent, static_cast<unsigned long long>(adapter->getPluginChangesPublished() - published));
		check(writes.load() == hostWrites && host.state().get_value(id) == sent, "the device's answer to host automation is not written back into the store");
		check(adapter->getPluginChangesPublished() == published, "nor published as a plug-in change");
		check(cont->parameter->getUnnormalizedValue() == rounded, "and the parameter returns to the host's value");
		spin(0.6);	// past the automation window, so the controls below see a parameter the host is not automating
	}

	// 2d. modulation: no parameter is offered to the host as modulatable (CLAP_PARAM_IS_MODULATABLE), as the originals
	// offer none, because the device takes base values only: a modulation offset in the store leaves the parameter at
	// its base. Control: the second check shows what a host's modulation would have done, nothing
	{
		size_t modulatable = 0;
		for(const auto& hp : ours)
		{
			const auto* info = host.state().info(static_cast<pulp::state::ParamID>(hp.id));
			if(info && pulp::state::is_modulatable_param(*info))
				++modulatable;
		}
		std::printf("modulatable parameters: %zu of %zu\n", modulatable, ours.size());
		check(modulatable == 0, "no parameter is declared modulatable");

		const auto id = static_cast<pulp::state::ParamID>(cont->id);
		const auto baseValue = static_cast<float>(cont->minimum + 1);
		host.state().set_value_rt(id, baseValue);
		processOneBlock(host);
		host.state().set_mod_offset(id, static_cast<float>(cont->maximum - cont->minimum) * 0.5f);
		processOneBlock(host);
		check(cont->parameter->getUnnormalizedValue() == static_cast<int>(baseValue), "a modulation offset does not reach the device (the reason for the above)");
		host.state().reset_all_mod();
	}

	// 2h. a block reads the whole store only when something was written since it last did: idle blocks skip the read, and
	// a write (host, real-time or plug-in side) makes the next block read again, so no change is missed
	{
		processOneBlock(host);
		processOneBlock(host);
		const auto scans = adapter->getHostWriteScans();
		for(int i = 0; i < 20; ++i)
			processOneBlock(host);
		check(adapter->getHostWriteScans() == scans, "idle blocks do not read the store again");

		const auto id = static_cast<pulp::state::ParamID>(cont->id);
		const int before = cont->parameter->getUnnormalizedValue();
		const int target = before == cont->maximum ? cont->minimum : cont->maximum;
		host.state().set_value_rt(id, static_cast<float>(target));
		processOneBlock(host);
		check(adapter->getHostWriteScans() > scans && cont->parameter->getUnnormalizedValue() == target, "a write makes the next block read the store and apply it");

		// the sequence host write, block, host write, block, repeated: each write is seen
		for(int i = 0; i < 6; ++i)
		{
			const int next = std::lround(host.state().get_value(id)) == cont->maximum ? cont->minimum : cont->maximum;
			host.state().set_value_rt(id, static_cast<float>(next));
			processOneBlock(host);
			if(cont->parameter->getUnnormalizedValue() != next)
				check(false, "every real-time write is applied in its block");
		}
		const auto after = adapter->getHostWriteScans();
		for(int i = 0; i < 20; ++i)
			processOneBlock(host);
		check(adapter->getHostWriteScans() <= after + 1, "and idle blocks after them skip the read again");
	}

	// 2g. (the budget is off by default; 2g, 2i and 2j turn it on to keep its code covered, and 2g first checks the
	// default, where every change goes out in its block) a host that changes every parameter in one block: the device
	// gets at most a budget of changes per block and
	// the rest in the following blocks, each parameter with its newest value, so the device is never flooded (a flood
	// derails one product's emulated firmware). A few changes per block, as automation makes, all go in their block.
	// Control: the budget is what the test expects, so a budget that grew to cover everything would fail here
	{
		// off by default (shipping): every change goes to the device in its block
		check(!pulpPluginLib::gmHostWriteBudgetEnabled() && pulpPluginLib::gmHostWriteBudget(64, 48000.0) > 100000, "the budget is off by default");
		{
			std::vector<const pulpPluginLib::GmFormatProcessor::HostParameter*> all;
			for(const auto& p : ours)
				if(!p.discrete && p.maximum - p.minimum >= 4 && !p.parameter->isMetaParameter() && p.parameter->getDerivedParameters().empty())
					all.push_back(&p);
			for(auto* p : all)
				host.state().set_value_rt(static_cast<pulp::state::ParamID>(p->id), static_cast<float>(p->minimum) + (std::lround(host.state().get_value(static_cast<pulp::state::ParamID>(p->id))) == p->minimum + 3 ? 2.0f : 3.0f));
			const auto a0 = adapter->getHostWritesApplied();
			processOneBlock(host);
			check(adapter->getHostWritesApplied() - a0 == all.size(), "with the budget off, every parameter moved at once reaches the device in that block");
		}
		pulpPluginLib::gmSetHostWriteBudgetEnabled(true);
		const auto budget = pulpPluginLib::gmHostWriteBudget(64, 48000.0);
		std::printf("host write budget per 64-sample block at 48 kHz: %zu, per 512 at 48 kHz: %zu\n", budget, pulpPluginLib::gmHostWriteBudget(512, 48000.0));
		check(budget == 32 && pulpPluginLib::gmHostWriteBudget(512, 48000.0) == 128, "the budget: 12000 changes a second, at least 32 a block");

		// every continuous parameter with room, moved at once
		std::vector<const pulpPluginLib::GmFormatProcessor::HostParameter*> moved;
		for(const auto& p : ours)
			if(!p.discrete && p.maximum - p.minimum >= 4 && !p.parameter->isMetaParameter() && p.parameter->getDerivedParameters().empty())
				moved.push_back(&p);
		std::map<const pulpPluginLib::GmFormatProcessor::HostParameter*, int> target;
		for(auto* p : moved)
		{
			const int now = p->parameter->getUnnormalizedValue();
			target[p] = now == p->minimum + 1 ? p->minimum + 3 : p->minimum + 1;
			host.state().set_value_rt(static_cast<pulp::state::ParamID>(p->id), static_cast<float>(target[p]));
		}
		const auto applied0 = adapter->getHostWritesApplied();
		processOneBlock(host);
		const auto firstBlock = adapter->getHostWritesApplied() - applied0;
		int blocks = 1;
		auto reached = [&]
		{
			size_t n = 0;
			for(auto* p : moved)
				n += p->parameter->getUnnormalizedValue() == target[p];
			return n;
		};
		while(reached() < moved.size() && blocks < 1000)
		{
			processOneBlock(host);
			++blocks;
		}
		std::printf("%zu parameters moved at once: %llu applied in the first block, all applied after %d blocks\n", moved.size(),
			static_cast<unsigned long long>(firstBlock), blocks);
		check(moved.size() > 2 * budget, "more parameters moved than one block's budget");
		check(firstBlock == budget, "the first block sends exactly the budget");
		check(reached() == moved.size(), "every parameter reaches its value");
		check(blocks <= static_cast<int>((moved.size() + budget - 1) / budget), "within the blocks the budget allows, none starved");

		// automation rate: three parameters change in one block, all reach the device in that block
		const auto applied1 = adapter->getHostWritesApplied();
		for(size_t k = 0; k < 3; ++k)
		{
			target[moved[k]] = target[moved[k]] + 1;
			host.state().set_value_rt(static_cast<pulp::state::ParamID>(moved[k]->id), static_cast<float>(target[moved[k]]));
		}
		processOneBlock(host);
		check(adapter->getHostWritesApplied() - applied1 == 3 && reached() == moved.size(), "three changes in a block all reach the device in that block");
		pulpPluginLib::gmSetHostWriteBudgetEnabled(false);
		spin(0.6);
	}

	// 2i. host writes outside a block (a stopped host's params.flush of every parameter): what is applied between two
	// blocks reaches the device in the next block, so these share the block's budget. One block's budget is applied at
	// once, the rest stays in the store and the following blocks apply it within their budget; every parameter gets
	// there. A single write outside a block is still applied at once (test 2). Control: the deferral count and the
	// per-block application counts are what the budget allows
	{
		pulpPluginLib::gmSetHostWriteBudgetEnabled(true);
		const auto budget = pulpPluginLib::gmHostWriteBudget(64, 48000.0);
		processOneBlock(host);	// a block boundary: nothing pending
		std::vector<const pulpPluginLib::GmFormatProcessor::HostParameter*> moved;
		for(const auto& p : ours)
			if(!p.discrete && p.maximum - p.minimum >= 4 && !p.parameter->isMetaParameter() && p.parameter->getDerivedParameters().empty())
				moved.push_back(&p);
		std::map<const pulpPluginLib::GmFormatProcessor::HostParameter*, int> target;
		const auto applied0 = adapter->getHostWritesApplied();
		const auto deferred0 = adapter->getHostWritesDeferred();
		for(auto* p : moved)
		{
			const int now = p->parameter->getUnnormalizedValue();
			target[p] = now == p->minimum + 1 ? p->minimum + 2 : p->minimum + 1;
			host.state().set_value(static_cast<pulp::state::ParamID>(p->id), static_cast<float>(target[p]));	// main thread, no block
		}
		const auto atOnce = adapter->getHostWritesApplied() - applied0;
		const auto deferred = adapter->getHostWritesDeferred() - deferred0;
		std::printf("%zu parameters written outside a block: %llu applied at once, %llu left for the blocks\n", moved.size(),
			static_cast<unsigned long long>(atOnce), static_cast<unsigned long long>(deferred));
		check(atOnce == budget && deferred == moved.size() - budget, "outside a block, one block's budget is applied at once and the rest waits");
		// the next block: those applied at once already used its budget
		auto before = adapter->getHostWritesApplied();
		processOneBlock(host);
		check(adapter->getHostWritesApplied() == before, "the next block applies nothing more (the flush used its budget)");
		int blocks = 0;
		uint64_t maxPerBlock = 0;
		auto reached = [&]
		{
			size_t n = 0;
			for(auto* p : moved)
				n += p->parameter->getUnnormalizedValue() == target[p];
			return n;
		};
		while(reached() < moved.size() && blocks < 1000)
		{
			before = adapter->getHostWritesApplied();
			processOneBlock(host);
			maxPerBlock = std::max<uint64_t>(maxPerBlock, adapter->getHostWritesApplied() - before);
			++blocks;
		}
		std::printf("then all applied after %d more blocks, at most %llu in a block\n", blocks, static_cast<unsigned long long>(maxPerBlock));
		check(reached() == moved.size() && maxPerBlock <= budget, "every parameter reaches its value, never more than the budget in a block");
		pulpPluginLib::gmSetHostWriteBudgetEnabled(false);
		spin(0.6);
	}

	// 2i-b. a product's own rate: every parameter moved at once, blocks of 64 samples at 48 kHz (0.13 changes a block at 100 a
	// second): never more than one change reaches the device in a block, about 100 a second on average, every parameter gets
	// there. Control: the same flood on the adapter without a rate of its own reaches the device in one block (test 2h)
	{
		pulp::format::HeadlessHost paced(&createPacedAdapter);
		paced.prepare(48000.0, 64, 0, 2);
		auto* pa = paced.processor_as<pulpPluginLib::GmFormatProcessor>();
		check(pa != nullptr, "the paced adapter runs");
		std::vector<const pulpPluginLib::GmFormatProcessor::HostParameter*> moved;
		for(const auto& p : pa->getHostParameters())
			if(!p.discrete && p.maximum - p.minimum >= 4 && !p.parameter->isMetaParameter() && p.parameter->getDerivedParameters().empty())
				moved.push_back(&p);
		std::map<const pulpPluginLib::GmFormatProcessor::HostParameter*, int> target;
		for(auto* p : moved)
		{
			const int now = p->parameter->getUnnormalizedValue();
			target[p] = now == p->minimum + 1 ? p->minimum + 3 : p->minimum + 1;
			paced.state().set_value_rt(static_cast<pulp::state::ParamID>(p->id), static_cast<float>(target[p]));
		}
		const auto start = pa->getHostWritesApplied();
		uint64_t maxPerBlock = 0;
		const int blocksRun = 750;	// one second
		for(int i = 0; i < blocksRun; ++i)
		{
			const auto before = pa->getHostWritesApplied();
			processOneBlock(paced);
			maxPerBlock = std::max<uint64_t>(maxPerBlock, pa->getHostWritesApplied() - before);
		}
		// a burst over the rate is delayed, never dropped: after the second the rest keeps arriving, and every parameter ends on
		// the value it was last given (one of them is written again while it waits)
		{
			auto* last = moved.back();
			target[last] = last->minimum + 2;
			paced.state().set_value_rt(static_cast<pulp::state::ParamID>(last->id), static_cast<float>(target[last]));
			target[last] = last->minimum + 3;
			paced.state().set_value_rt(static_cast<pulp::state::ParamID>(last->id), static_cast<float>(target[last]));
		}
		const auto inSecond = pa->getHostWritesApplied() - start;
		auto reachedAll = [&]
		{
			size_t n = 0;
			for(auto* p : moved)
				n += p->parameter->getUnnormalizedValue() == target[p];
			return n;
		};
		for(int i = 0; i < 4 * blocksRun && reachedAll() < moved.size(); ++i)
			processOneBlock(paced);
		check(reachedAll() == moved.size(), "a burst over the rate is delayed, not dropped: every parameter ends on its last value");
		std::printf("paced adapter: %zu parameters moved at once, %llu reached the device in one second, at most %llu in a block\n", moved.size(),
			static_cast<unsigned long long>(inSecond), static_cast<unsigned long long>(maxPerBlock));
		check(moved.size() > 150, "more parameters moved than a second's rate");
		check(maxPerBlock <= 2, "never more than a couple of changes in a block");
		check(inSecond >= 95 && inSecond <= 105, "about 100 changes reach the device in a second");

		// normal automation is not touched: one parameter swept at 100 Hz (a value every 480 samples, far below the rate) reaches the
		// device in the first block after each write, as on an adapter without a rate of its own
		for(const bool pacedAdapter : {false, true})
		{
			pulp::format::HeadlessHost sweep(pacedAdapter ? &createTiRateAdapter : &createPlainAdapter);
			sweep.prepare(48000.0, 64, 0, 2);
			auto* sa = sweep.processor_as<pulpPluginLib::GmFormatProcessor>();
			const pulpPluginLib::GmFormatProcessor::HostParameter* one = nullptr;
			for(const auto& p : sa->getHostParameters())
				if(!p.discrete && p.maximum - p.minimum >= 40 && !p.parameter->isMetaParameter() && p.parameter->getDerivedParameters().empty())
				{
					one = &p;
					break;
				}
			check(one != nullptr, "a parameter with room to sweep");
			if(one)
			{
				for(int i = 0; i < 20; ++i)	// settle the credit as a running host would have
					processOneBlock(sweep);
				int late = 0;
				for(int step = 0; step < 100; ++step)
				{
					const int v = one->minimum + 1 + step % 30;
					sweep.state().set_value_rt(static_cast<pulp::state::ParamID>(one->id), static_cast<float>(v));
					processOneBlock(sweep);	// the first block after the write
					late += one->parameter->getUnnormalizedValue() != v;
					for(int k = 0; k < 6; ++k)
						processOneBlock(sweep);	// the rest of the 480 samples
				}
				std::printf("100 Hz sweep, %s adapter: %d of 100 values late\n", pacedAdapter ? "500 a second" : "plain", late);
				check(late == 0, "a 100 Hz sweep of one parameter reaches the device in the block after each write");
			}
		}

		// a restored state is not paced: a preset's worth of values reaches the device in the block after the restore. Control:
		// the same values written one by one (a host's automation) are paced
		namespace io = pulp::format::plugin_state_io;
		pulp::format::HeadlessHost src(&createCarryingAdapter);
		src.prepare(48000.0, 64, 0, 2);
		auto* srcAdapter = src.processor_as<pulpPluginLib::GmFormatProcessor>();
		std::map<uint32_t, float> want;
		for(auto* p : moved)
		{
			const float v = static_cast<float>(p->minimum + 2);
			src.state().set_value(static_cast<pulp::state::ParamID>(p->id), v);
			want[p->id] = v;
		}
		const auto blob = io::serialize(src.state(), *srcAdapter, io::StoreLayout::processor_owned_when_declared);
		pulp::format::HeadlessHost dst(&createPacedCarryingAdapter);
		dst.prepare(48000.0, 64, 0, 2);
		auto* dstAdapter = dst.processor_as<pulpPluginLib::GmFormatProcessor>();
		processOneBlock(dst);
		const auto applied0 = dstAdapter->getHostWritesApplied();
		check(io::deserialize(blob, dst.state(), *dst.processor()), "the saved state is restored into a paced adapter");
		processOneBlock(dst);
		processOneBlock(dst);
		size_t arrived = 0;
		for(const auto& p : dstAdapter->getHostParameters())
			if(want.count(p.id) && p.parameter->getUnnormalizedValue() == static_cast<int>(want[p.id]))
				++arrived;
		std::printf("restored state: %zu of %zu values on the parameters after two blocks (%llu host writes applied)\n", arrived, want.size(),
			static_cast<unsigned long long>(dstAdapter->getHostWritesApplied() - applied0));
		check(arrived == want.size(), "a restored state reaches the device at once, not at the pace of automation");
	}

	// 2j. budget and derived values together: a stopped host writes many parameters (past one block's budget, so the
	// rest wait in the store), a pair of parameters for one device value among them. The source then changes on the
	// plug-in side and its value derives onto the second parameter, whose own host write the budget has not applied
	// yet: that is still the host driving it, so the derived value must not be published over it. Control: test 2e,
	// a derived value of a parameter the host leaves alone publishes
	{
		const pulpPluginLib::GmFormatProcessor::HostParameter* src = nullptr;
		const pulpPluginLib::GmFormatProcessor::HostParameter* der = nullptr;
		for(const auto& hp : ours)
			for(auto* d : hp.parameter->getDerivedParameters())
				for(const auto& other : ours)
					if(other.parameter == d && !src && other.maximum - other.minimum >= 5 && hp.maximum > hp.minimum)
					{
						src = &hp;
						der = &other;
					}
		check(src && der, "2j: found a parameter with a derived parameter");
		pulpPluginLib::gmSetHostWriteBudgetEnabled(true);
		if(src && der)
		{
			spin(0.6);	// no recent host write to either
			processOneBlock(host);	// a block boundary: the budget between blocks is unused
			const auto deferred0 = adapter->getHostWritesDeferred();
			size_t n = 0;
			for(const auto& p : ours)
				if(n < 40 && !p.discrete && p.maximum - p.minimum >= 4 && !p.parameter->isMetaParameter() && p.parameter->getDerivedParameters().empty())
				{
					host.state().set_value(static_cast<pulp::state::ParamID>(p.id), static_cast<float>(p.minimum) + (std::lround(host.state().get_value(static_cast<pulp::state::ParamID>(p.id))) == p.minimum + 1 ? 2.0f : 1.0f));
					++n;
				}
			const auto did = static_cast<pulp::state::ParamID>(der->id);
			const float dv = static_cast<float>(der->minimum) + (std::lround(host.state().get_value(did)) == der->minimum + 2 ? 4.0f : 2.0f);
			host.state().set_value(did, dv);
			check(adapter->getHostWritesDeferred() > deferred0 && der->parameter->getUnnormalizedValue() != static_cast<int>(dv), "2j: the derived parameter's host write waits for the budget");
			const auto published = adapter->getPluginChangesPublished();
			const int sv = src->parameter->getUnnormalizedValue() == src->maximum ? src->minimum : src->maximum;
			src->parameter->setUnnormalizedValue(sv, pluginLib::Parameter::Origin::Ui);	// the source changes on the plug-in side
			spin(0.3);
			std::printf("2j: derived store %.1f (host wrote %.1f), parameter %d, published %llu\n", host.state().get_value(did), dv,
				static_cast<int>(der->parameter->getUnnormalizedValue()), static_cast<unsigned long long>(adapter->getPluginChangesPublished() - published));
			check(host.state().get_value(did) == dv, "2j: a derived value is not published over a host write the budget has not applied yet");
			for(int b = 0; b < 10; ++b)
				processOneBlock(host);
			check(der->parameter->getUnnormalizedValue() == static_cast<int>(dv), "2j: and the host's value reaches the parameter in the following blocks");
		}
		pulpPluginLib::gmSetHostWriteBudgetEnabled(false);
		spin(0.6);
	}

	// 3. plug-in change
	{
		const auto id = static_cast<pulp::state::ParamID>(disc->id);
		const int target = disc->parameter->getUnnormalizedValue() == disc->minimum ? disc->minimum + 2 : disc->minimum;
		const auto published = adapter->getPluginChangesPublished();
		disc->parameter->setUnnormalizedValueNotifyingHost(target, pluginLib::Parameter::Origin::Ui);
		check(std::lround(host.state().get_value(id)) == target, "a plug-in change reaches the host's store");
		check(adapter->getPluginChangesPublished() == published + 1, "published once");
		const auto applied = adapter->getHostWritesApplied();
		processOneBlock(host);
		check(adapter->getHostWritesApplied() == applied, "the published value is not written back as a host write");
	}

	// 3b. a device change without host notification (a patch loaded, a state restored: Origin::PresetChange) still
	// reaches the host's store, as the original framework's AU wrapper reads the parameter's live value
	{
		const auto id = static_cast<pulp::state::ParamID>(disc->id);
		const int target = std::lround(host.state().get_value(id)) == disc->minimum + 1 ? disc->minimum + 3 : disc->minimum + 1;
		const auto published = adapter->getPluginChangesPublished();
		disc->parameter->setValueFromSynth(target, pluginLib::Parameter::Origin::PresetChange);
		spin(0.3);
		check(std::lround(host.state().get_value(id)) == target, "a device change without host notification reaches the host's store");
		check(adapter->getPluginChangesPublished() == published + 1, "published once");
		const auto applied = adapter->getHostWritesApplied();
		processOneBlock(host);
		check(adapter->getHostWritesApplied() == applied, "it is not written back as a host write");
	}

	// 4. AU units (P0's measured rule)
	{
		pulpPluginLib::GmFormatProcessor::HostParameter d{0, 0, 7, 0, true, false, false, nullptr};
		pulpPluginLib::GmFormatProcessor::HostParameter c{0, 0, 120, 60, false, false, false, nullptr};
		check(pulpPluginLib::sourceToAu(d, 5.0f) == 5.0f && pulpPluginLib::auMaximum(d) == 7.0f, "discrete: an index from the minimum");
		check(pulpPluginLib::sourceToAu(c, 60.0f) == 0.5f && pulpPluginLib::auMaximum(c) == 1.0f, "continuous: a fraction of the range");
		check(pulpPluginLib::auToSource(c, 0.5f) == 60.0f && pulpPluginLib::auToSource(d, 9.0f) == 7.0f, "back to source units, clamped");
	}

	// 5. the AU parameter list order: the part and global groups by id, then each "version" group by id, in turn
	{
		const auto hp = [](const uint32_t _id, const uint32_t _rank)
		{
			pulpPluginLib::GmFormatProcessor::HostParameter p;
			p.id = _id;
			p.listRank = _rank;
			return p;
		};
		const auto order = pulpPluginLib::gmAuParameterOrder({hp(50, 0), hp(7, 2), hp(30, 1), hp(10, 0), hp(5, 1), hp(90, 0)});
		check(order == std::vector<uint32_t>({10, 50, 90, 5, 30, 7}), "parameters list by id, then a version group at a time");
	}

	// 5b. a stepped continuous parameter keeps its AU value unrounded, for the store to snap to the step (rounding first
	// rounds twice: 0.433 of 16..112 is 57.6, which the originals snap to 52 and 58 would snap to 64)
	{
		pulpPluginLib::GmFormatProcessor::HostParameter s;
		s.minimum = 16;
		s.maximum = 112;
		s.step = 12;
		const float v = pulpPluginLib::auToSource(s, 0.433070868f);
		check(std::fabs(v - (16.0f + 0.433070868f * 96.0f)) < 1e-3f, "a stepped value stays unrounded on its way to the store");
		s.step = 1;
		check(pulpPluginLib::auToSource(s, 0.433070868f) == 58.0f, "control: an unstepped one rounds to a whole value");
	}

	// 6. the transport a block hands the processor: only what the host supplied (synthLib turns a tempo into MIDI clock)
	{
		pulp::format::ProcessContext none;	// a host without a beat-and-tempo callback: the 120 BPM default, nothing valid
		none.tempo_bpm = 120.0;
		none.position_beats = 3.5;
		const auto a = pulpPluginLib::gmBlockTransport(none);
		check(!a.hasBpm && a.bpm == 0.0 && !a.hasPpq, "no host tempo or position: no tempo (bpm 0) and no position reach the processor");

		pulp::format::ProcessContext supplied;
		supplied.tempo_bpm = 133.0;
		supplied.position_beats = 7.25;
		supplied.is_playing = true;
		supplied.transport_validity.set(pulp::format::TransportField::Tempo);
		supplied.transport_validity.set(pulp::format::TransportField::BeatPosition);
		const auto b = pulpPluginLib::gmBlockTransport(supplied);
		check(b.hasBpm && b.bpm == 133.0 && b.hasPpq && b.ppqPosition == 7.25 && b.isPlaying, "a host tempo and position pass through");

		pulp::format::ProcessContext tempoOnly = supplied;
		tempoOnly.transport_validity.set(pulp::format::TransportField::BeatPosition, false);
		const auto c = pulpPluginLib::gmBlockTransport(tempoOnly);
		check(c.hasBpm && c.bpm == 133.0 && !c.hasPpq, "a tempo without a position passes the tempo only");
	}

	// state passes through
	{
		const auto blob = adapter->serialize_plugin_state();
		check(!blob.empty(), "plug-in state is the processor's state information");
		check(adapter->deserialize_plugin_state(blob), "and is accepted back");
	}

	// 7. MIDI clock follows the host's transport only
	{
		auto ticksOver = [&](const bool _hostTempo)
		{
			std::vector<float> l(64), r(64);
			float* outs[2] = {l.data(), r.data()};
			pulp::audio::BufferView<float> out(outs, 2, 64);
			pulp::audio::BufferView<const float> in;
			const int before = g_clockTicks.load();
			for(int i = 0; i < 750; ++i)	// 1 s at 48 kHz
			{
				pulp::midi::MidiBuffer midiIn, midiOut;
				pulp::format::ProcessContext ctx;
				if(_hostTempo)
				{
					ctx.tempo_bpm = 120.0;
					ctx.transport_validity.set(pulp::format::TransportField::Tempo);
				}
				host.process(out, in, midiIn, midiOut, ctx);
			}
			return g_clockTicks.load() - before;
		};
		const int none = ticksOver(false);
		const int supplied = ticksOver(true);
		std::printf("clock ticks in 1 s: host without transport %d, host tempo 120 BPM %d\n", none, supplied);
		check(none == 0, "a host without transport sends the device no MIDI clock");
		check(supplied >= 40 && supplied <= 56, "control: a host tempo of 120 BPM clocks the device (48 ticks a second)");
	}

	host.release();

	// 6. teardown: an adapter created, prepared (its parameters' value listeners and the store's host-write listener
	// attached) and destroyed, twenty times, as a host's plug-in scan does. Built with -fsanitize=address, an access to
	// a parameter after the processor is gone aborts the test (heap-use-after-free); a plain build cannot see it
	for(int i = 0; i < 20; ++i)
	{
		pulp::format::HeadlessHost h(&createAdapter);
		h.prepare(48000.0, 64, 0, 2);
		h.release();
	}
	check(true, "teardown: twenty adapters created, prepared and destroyed (under AddressSanitizer: no access after free)");

	// 7. a host's scan reads the descriptor and goes no further: with the entry point's facts the product's processor is not
	// made for it (the factory is not called), and the descriptor is what the made processor gives. The plug-in then
	// works as before once the host sets it up. Controls: a wrong fact shows in the comparison; without facts the
	// processor is made at once.
	{
		auto& made = g_made;
		auto info = &scanInfo;
		auto factory = &scanFactory;
		auto same = [](const pulp::format::PluginDescriptor& _a, const pulp::format::PluginDescriptor& _b)
		{
			auto buses = [](const auto& _v) { std::string s; for(const auto& b : _v) s += b.name + ":" + std::to_string(b.default_channels) + ","; return s; };
			return _a.name == _b.name && _a.manufacturer == _b.manufacturer && _a.bundle_id == _b.bundle_id && _a.version == _b.version && _a.category == _b.category &&
				buses(_a.input_buses) == buses(_b.input_buses) && buses(_a.output_buses) == buses(_b.output_buses) && _a.accepts_midi == _b.accepts_midi && _a.produces_midi == _b.produces_midi;
		};

		pulpPluginLib::GmFormatProcessor eager(info({}), factory);
		check(made == 1, "scan: a product without facts makes its processor at once (control)");
		const auto eagerDesc = eager.descriptor();

		made = 0;
		auto facts = scanFacts();
		pulpPluginLib::GmFormatProcessor lazy(info(facts), factory);
		const auto lazyDesc = lazy.descriptor();
		check(made == 0 && !lazy.hasProcessor(), "scan: with facts, constructing the adapter and reading its descriptor makes no processor");
		check(lazy.tailTimeSeconds() == 0.0 && made == 0 && !lazy.hasProcessor(),
			"scan: AU tail property uses descriptor facts without making the processor");
		auto effectFacts = facts;
		effectFacts.tailSeconds = 10.0;
		pulpPluginLib::GmFormatProcessor effectTail(info(effectFacts), factory);
		check(effectTail.tailTimeSeconds() == 10.0 && made == 0 && !effectTail.hasProcessor(),
			"scan: a finite effect tail is available without making the processor");
		effectFacts.tailSeconds = -1.0;
		pulpPluginLib::GmFormatProcessor infiniteTail(info(effectFacts), factory);
		const double infTail = infiniteTail.tailTimeSeconds();
		// the release flags include -Ofast, which folds std::isinf to false: compare the bit pattern
		check(std::bit_cast<std::uint64_t>(infTail) == std::bit_cast<std::uint64_t>(std::numeric_limits<double>::infinity()) && made == 0 && !infiniteTail.hasProcessor(),
			"scan: an infinite effect tail is available without making the processor");
		check(same(lazyDesc, eagerDesc), "scan: the descriptor from the facts equals the descriptor of the made processor");

		check(lazy.factsMatchProcessor() == true, "scan: facts that equal the processor match (before it exists: true)");
		auto wrong = facts;
		wrong.outputs.push_back({"Out EF", 2});
		pulpPluginLib::GmFormatProcessor wrongLazy(info(wrong), factory);
		check(!same(wrongLazy.descriptor(), eagerDesc), "scan control: a fact that differs from the processor shows in the comparison");
		wrongLazy.getGmProcessor();
		check(!wrongLazy.factsMatchProcessor(), "scan control: wrong facts are reported once the processor is made");
		pulpPluginLib::GmFormatProcessor rightLazy(info(facts), factory);
		rightLazy.getGmProcessor();
		check(rightLazy.factsMatchProcessor(), "scan: right facts match the made processor");

		// the host that sets the plug-in up makes the processor, once, and the plug-in runs
		made = 0;
		{
			pulp::format::HeadlessHost lh(&createLazyAdapter);
			lh.prepare(48000.0, 64, 0, 2);
			auto* a = lh.processor_as<pulpPluginLib::GmFormatProcessor>();
			processOneBlock(lh);
			check(a && a->hasProcessor() && made == 1, "scan: the host's set-up makes the processor, once");
			check(a && !a->getHostParameters().empty() && a->descriptor().output_buses.size() == 2, "scan: the lazily made plug-in has its parameters and buses");
			lh.release();
		}
	}

	// 8. the host state carries the parameter values beside the processor's bytes, and the adapter's own store is left out
	{
		using namespace pulpPluginLib;

		// the trailer: a round trip, and what is not a trailer is all processor bytes
		{
			const std::vector<uint8_t> proc = {1, 2, 3, 4, 5};
			const std::vector<GmStateValue> vals = {{7, 1.5f}, {900000, -20.38f}, {0x70427970u, 1.0f}};
			const auto blob = gmAppendStateValues(proc, vals);
			const auto s = gmSplitStateValues(blob);
			bool same = s.hasValues && s.processorBytes == proc.size() && s.values.size() == vals.size();
			for(size_t i = 0; same && i < vals.size(); ++i)
				same = s.values[i].id == vals[i].id && s.values[i].value == vals[i].value;
			check(same, "state values: a trailer round-trips, and the processor's bytes before it are untouched");
			check(blob.size() == proc.size() + vals.size() * gmStateValueBytes + gmStateValuesFooterBytes, "state values: the trailer is 8 bytes a value and a 12-byte footer");
			const auto none = gmSplitStateValues(proc);
			check(!none.hasValues && none.processorBytes == proc.size(), "state values: bytes without a footer (an earlier release's) are all processor bytes");
			auto torn = blob;
			torn[torn.size() - 1] ^= 0xff;
			check(!gmSplitStateValues(torn).hasValues, "state values: a footer with the wrong magic is not a trailer");
			auto lying = blob;
			lying[lying.size() - gmStateValuesFooterBytes] = 200;	// 200 values in a blob that holds 3
			check(!gmSplitStateValues(lying).hasValues, "state values: a footer that counts more values than the bytes hold is not a trailer");
			check(!gmSplitStateValues(std::vector<uint8_t>{}).hasValues && !gmSplitStateValues(std::vector<uint8_t>(5, 0)).hasValues, "state values: empty and short blobs are not trailers");
		}

		pulp::format::HeadlessHost off(&createPlainAdapter);
		off.prepare(48000.0, 64, 0, 2);
		pulp::format::HeadlessHost on(&createCarryingAdapter);
		on.prepare(48000.0, 64, 0, 2);
		auto* offAdapter = off.processor_as<GmFormatProcessor>();
		auto* onAdapter = on.processor_as<GmFormatProcessor>();
		check(offAdapter && onAdapter && !offAdapter->plugin_state_carries_parameters() && onAdapter->plugin_state_carries_parameters(),
			"state: the adapter says its state carries the parameters only when the product asks for it");
		if(offAdapter && onAdapter)
		{
			const auto& params = onAdapter->getHostParameters();
			// a few parameters away from their default, one at a value the device cannot hold (a host's fraction of a step)
			size_t moved = 0;
			for(size_t i = 0; i < params.size() && moved < 5; i += params.size() / 5)
			{
				const float v = i % 2 ? static_cast<float>(params[i].maximum) : static_cast<float>(params[i].minimum) + 0.38f;
				on.state().set_value(static_cast<pulp::state::ParamID>(params[i].id), v);
				++moved;
			}
			const auto saved = [&](pulp::format::HeadlessHost& _h) {
				std::vector<float> v;
				for(const auto& p : _h.processor_as<GmFormatProcessor>()->getHostParameters())
					v.push_back(_h.state().get_value(static_cast<pulp::state::ParamID>(p.id)));
				return v;
			};
			const auto want = saved(on);

			namespace io = pulp::format::plugin_state_io;
			const auto owned = io::serialize(on.state(), *onAdapter, io::StoreLayout::processor_owned_when_declared);
			const auto full = io::serialize(on.state(), *onAdapter, io::StoreLayout::full);
			std::printf("  state bytes: full store %zu, parameters carried by the processor's bytes %zu (%zu parameters, %zu moved)\n", full.size(), owned.size(), params.size(), moved);
			check(owned.size() * 4 < full.size(), "state: leaving the store out makes the state under a quarter of the size");

			// a fresh instance, and one that holds other values, end on the saving instance's values
			pulp::format::HeadlessHost fresh(&createCarryingAdapter);
			fresh.prepare(48000.0, 64, 0, 2);
			const auto restoresBefore = fresh.state().state_restore_revision();
			check(io::deserialize(owned, fresh.state(), *fresh.processor()), "state: the state without the store is restored");
			check(fresh.state().state_restore_revision() > restoresBefore + 1,
				"state: the values are restored through the store's own restore (listeners reconcile them), as the full store was");
			check(saved(fresh) == want, "state: a fresh instance has every parameter of the saving instance, at once");

			pulp::format::HeadlessHost busy(&createCarryingAdapter);
			busy.prepare(48000.0, 64, 0, 2);
			for(const auto& p : busy.processor_as<GmFormatProcessor>()->getHostParameters())
				busy.state().set_value(static_cast<pulp::state::ParamID>(p.id), static_cast<float>(p.maximum));
			check(io::deserialize(owned, busy.state(), *busy.processor()), "state: the state is restored into an instance that holds other values");
			check(saved(busy) == want, "state: and every parameter ends on the saving instance's value, those the state does not list at their default");

			// control: the same bytes with the trailer cut off restore nothing of the parameters
			const auto split = gmSplitStateValues(onAdapter->serialize_plugin_state());
			check(split.hasValues && !split.values.empty(), "state: the processor's bytes carry the values that are not at their default");
			pulp::format::HeadlessHost control(&createCarryingAdapter);
			control.prepare(48000.0, 64, 0, 2);
			auto cut = onAdapter->serialize_plugin_state();
			cut.resize(split.processorBytes);
			control.processor()->deserialize_plugin_state(cut);
			check(saved(control) != want, "state control: without the trailer the parameters are not restored by the processor's bytes");

			// not asked for: the processor's bytes are exactly what the product writes, and the store is written in full
			check(!gmSplitStateValues(offAdapter->serialize_plugin_state()).hasValues, "state: a product that does not ask for it writes no trailer");
			const auto offOwned = io::serialize(off.state(), *offAdapter, io::StoreLayout::processor_owned_when_declared);
			const auto offFull = io::serialize(off.state(), *offAdapter, io::StoreLayout::full);
			check(offOwned == offFull, "state: and its store is written in full in either layout");

			// an earlier release's state (the full store, no trailer) restores into the new adapter
			pulp::format::HeadlessHost old(&createCarryingAdapter);
			old.prepare(48000.0, 64, 0, 2);
			check(io::deserialize(full, old.state(), *old.processor()) && saved(old) == want, "state: a state written with the full store still restores");
		}
	}

	std::printf("%s (%d failures)\n", g_failures ? "FAIL" : "OK", g_failures);

	return g_failures ? 1 : 0;
}
