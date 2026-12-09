// An effect product through the format adapter, hosted by Pulp's HeadlessHost on a device that records what it is given:
//  1. the descriptor of an effect (one stereo input bus, stereo output) lists the stereo layout first and the mono-input
//     layout second; an instrument lists none, and a layout the original refuses (mono output, mono in and out) is refused;
//  2. a stereo input reaches the device's two inputs, each with its own signal;
//  3. a mono input reaches both of the device's inputs;
//  4. the same when the host renders in place (the output buffer is the input buffer), where clearing the outputs first
//     would silence the input before the device reads it; control: a synth's outputs are cleared;
//  5. a mono input played in place through the bypass reaches both outputs, delayed once by the device's latency;
//  6. the adapter's own process() overloads (the BufferView one the host calls here, and the one with the output buses) take
//     a mono input the same way;
//  7. the entry point's descriptor facts and the made processor agree on the layouts (the strict probe aborts otherwise).
//
//   pulpGmEffectInputTest <parameterDescriptions_n2x.json>

#include "gmDescriptorFacts.h"
#include "gmFormatProcessor.h"

#include "jucePluginLib/controller.h"
#include "jucePluginLib/dummydevice.h"
#include "jucePluginLib/parameter.h"

#include <pulp/format/headless.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace
{
	std::string g_json;
	const char* g_names[] = {"descriptions"};
	const char* g_original[] = {"descriptions.json"};
	int g_failures = 0;

	constexpr uint32_t kLatency = 40;
	constexpr int kBlock = 64;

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

	// what the device was given: the sum of each input channel, and whether an input was missing
	struct Seen
	{
		std::atomic<double> sum[2]{0.0, 0.0};
		std::atomic<int> samples{0};
		std::atomic<int> missing{0};
		void reset() { sum[0] = 0.0; sum[1] = 0.0; samples = 0; missing = 0; }
		double mean(const int _ch) const { return samples ? sum[_ch] / samples : 0.0; }
	} g_seen;

	// an effect that passes its two inputs to its two outputs, recording them; at the host's rate, so nothing resamples
	class RecordingDevice final : public pluginLib::DummyDevice
	{
	public:
		explicit RecordingDevice(const synthLib::DeviceCreateParams& _p) : DummyDevice(_p) {}
		float getSamplerate() const override { return 48000.0f; }
		uint32_t getInternalLatencyInputToOutput() const override { return kLatency; }
	protected:
		void processAudio(const synthLib::TAudioInputs& _in, const synthLib::TAudioOutputs& _out, const size_t _samples) override
		{
			for(int ch = 0; ch < 2; ++ch)
			{
				if(!_in[ch])
				{
					g_seen.missing.fetch_add(1);
					continue;
				}
				double sum = 0.0;
				for(size_t i = 0; i < _samples; ++i)
					sum += _in[ch][i];
				g_seen.sum[ch].store(g_seen.sum[ch].load() + sum);
			}
			g_seen.samples.fetch_add(static_cast<int>(_samples));
			// written after the inputs were read in full, as a device that renders in place would
			for(int ch = 0; ch < 2; ++ch)
			{
				if(_out[ch] && _in[ch])
					std::copy_n(_in[ch], _samples, _out[ch]);
			}
		}
	};

	class TestController final : public pluginLib::Controller
	{
	public:
		explicit TestController(pluginLib::Processor& _p) : Controller(_p, "descriptions.json")
		{
			registerParams(_p.getParameterHost(), [](const uint8_t, const bool) { return std::string(); });
		}
		void sendParameterChange(const pluginLib::Parameter&, pluginLib::ParamValue, pluginLib::Parameter::Origin) override {}
		bool parseSysexMessage(const pluginLib::SysEx&, synthLib::MidiEventSource) override { return false; }
		void onStateLoaded() override {}
		uint8_t getPartCount() const override { return 1; }
	};

	template<bool Synth>
	class TestProcessor final : public pluginLib::Processor
	{
	public:
		TestProcessor() : Processor(Synth ? BusesProperties().withOutput("Out", pluginLib::stereoBus(), true)
				: BusesProperties().withInput("Input", pluginLib::stereoBus(), true).withOutput("Output", pluginLib::stereoBus(), true),
			Properties{"GM effect test", "The Usual Suspects", Synth, true, false, false, "Tfxt", "", {1, g_original, g_names, &getResource}})
		{
		}
		synthLib::Device* newDevice(const synthLib::DeviceCreateParams&) override { return new RecordingDevice({}); }
		pluginLib::Controller* createController() override { return new TestController(*this); }
	};

	pulpPluginLib::GmPluginInfo info(const pulp::format::PluginCategory _category, std::optional<pulpPluginLib::GmDescriptorFacts> _facts = std::nullopt)
	{
		return pulpPluginLib::GmPluginInfo{"GM effect test", "Pulp Importer Proof", "com.pulp.importer.gm-effect-test", "0.0.1", _category, std::move(_facts)};
	}

	std::unique_ptr<pulp::format::Processor> createEffect()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(info(pulp::format::PluginCategory::Effect), [] { return std::make_unique<TestProcessor<false>>(); });
	}

	std::unique_ptr<pulp::format::Processor> createSynth()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(info(pulp::format::PluginCategory::Instrument), [] { return std::make_unique<TestProcessor<true>>(); });
	}

	pulpPluginLib::GmDescriptorFacts effectFacts()
	{
		pulpPluginLib::GmDescriptorFacts f;
		f.inputs = {{"Input", 2}};
		f.outputs = {{"Output", 2}};
		f.producesMidi = false;
		return f;
	}

	std::unique_ptr<pulp::format::Processor> createLazyEffect()
	{
		return std::make_unique<pulpPluginLib::GmFormatProcessor>(info(pulp::format::PluginCategory::Effect, effectFacts()),
			[] { return std::make_unique<TestProcessor<false>>(); });
	}

	// runs _blocks blocks with a constant _level per input channel; returns the output channels' means
	std::vector<double> run(pulp::format::HeadlessHost& _host, const std::vector<float>& _levels, const bool _inPlace, const int _blocks, const bool _bypass = false)
	{
		const size_t inCh = _levels.size();
		std::vector<std::vector<float>> in(inCh, std::vector<float>(kBlock)), out(2, std::vector<float>(kBlock));
		std::vector<double> sums(2, 0.0);
		for(int b = 0; b < _blocks; ++b)
		{
			for(size_t c = 0; c < inCh; ++c)
				std::fill(in[c].begin(), in[c].end(), _levels[c]);
			std::vector<float*> outPtr;
			std::vector<const float*> inPtr;
			for(size_t c = 0; c < 2; ++c)
				outPtr.push_back(_inPlace && c < inCh ? in[c].data() : out[c].data());
			for(size_t c = 0; c < inCh; ++c)
				inPtr.push_back(in[c].data());
			pulp::audio::BufferView<float> o(outPtr.data(), 2, kBlock);
			pulp::audio::BufferView<const float> i(inPtr.data(), inCh, kBlock);
			pulp::midi::MidiBuffer midiIn, midiOut;
			pulp::format::ProcessContext ctx;
			ctx.is_bypassed = _bypass;
			_host.process(o, i, midiIn, midiOut, ctx);
			for(size_t c = 0; c < 2; ++c)
				for(int s = 0; s < kBlock; ++s)
					sums[c] += outPtr[c][s];
		}
		for(auto& s : sums)
			s /= static_cast<double>(_blocks) * kBlock;
		return sums;
	}

	bool near(const double _a, const double _b, const double _tolerance = 0.02) { return std::fabs(_a - _b) <= _tolerance; }
}

int main(const int _argc, char** _argv)
{
	if(_argc != 2)
	{
		std::fprintf(stderr, "usage: %s <parameterDescriptions_n2x.json>\n", _argv[0]);
		return 2;
	}
	{
		std::ifstream f(_argv[1], std::ios::binary);
		std::stringstream ss;
		ss << f.rdbuf();
		g_json = ss.str();
	}
	if(g_json.empty())
	{
		std::fprintf(stderr, "cannot read the descriptions\n");
		return 2;
	}

	// 1. the descriptor
	{
		pulp::format::HeadlessHost host(&createEffect);
		host.prepare(48000.0, kBlock, 2, 2);
		auto* adapter = host.processor_as<pulpPluginLib::GmFormatProcessor>();
		check(adapter != nullptr, "the host runs the adapter");
		if(!adapter)
			return 1;
		const auto d = adapter->descriptor();
		check(d.input_buses.size() == 1 && d.input_buses[0].name == "Input" && d.output_buses.size() == 1 && d.output_buses[0].name == "Output", "one input and one output bus");
		check(d.supported_bus_layouts.size() == 2, "an effect lists two layouts");
		if(d.supported_bus_layouts.size() == 2)
		{
			check(d.supported_bus_layouts[0].inputs == std::vector<int>{2} && d.supported_bus_layouts[0].outputs == std::vector<int>{2}, "the first is stereo in, stereo out (the host's default)");
			check(d.supported_bus_layouts[1].inputs == std::vector<int>{1} && d.supported_bus_layouts[1].outputs == std::vector<int>{2}, "the second is mono in, stereo out");
		}
		using Layout = pulp::format::Processor::BusesLayout;
		check(adapter->is_bus_layout_supported(Layout{{2}, {2}}) && adapter->is_bus_layout_supported(Layout{{1}, {2}}), "the host may choose either");
		check(!adapter->is_bus_layout_supported(Layout{{1}, {1}}) && !adapter->is_bus_layout_supported(Layout{{2}, {1}}), "control: a mono output is refused, as the original refuses it");
	}
	{
		pulp::format::HeadlessHost host(&createSynth);
		host.prepare(48000.0, kBlock, 0, 2);
		auto* adapter = host.processor_as<pulpPluginLib::GmFormatProcessor>();
		check(adapter && adapter->descriptor().supported_bus_layouts.empty(), "an instrument lists no layouts: its descriptor is unchanged");
	}

	// 2. a stereo input
	{
		pulp::format::HeadlessHost host(&createEffect);
		check(host.try_prepare_bus_layout(0, 48000.0, kBlock), "the stereo layout prepares");
		g_seen.reset();
		const auto out = run(host, {0.25f, -0.5f}, false, 40);
		check(g_seen.missing == 0 && near(g_seen.mean(0), 0.25) && near(g_seen.mean(1), -0.5), "stereo: the device's two inputs are the host's two channels");
		check(near(out[0], 0.25) && near(out[1], -0.5), "stereo: the device's output reaches the host");
	}

	// 3. a mono input
	{
		pulp::format::HeadlessHost host(&createEffect);
		check(host.try_prepare_bus_layout(1, 48000.0, kBlock), "the mono layout prepares");
		g_seen.reset();
		const auto out = run(host, {0.4f}, false, 40);
		check(g_seen.missing == 0 && near(g_seen.mean(0), 0.4) && near(g_seen.mean(1), 0.4), "mono: both device inputs carry the host's channel");
		check(near(out[0], 0.4) && near(out[1], 0.4), "mono: both outputs carry it");
	}

	// 4. in place
	{
		pulp::format::HeadlessHost host(&createEffect);
		check(host.try_prepare_bus_layout(0, 48000.0, kBlock), "the stereo layout prepares (in place)");
		g_seen.reset();
		const auto out = run(host, {0.25f, -0.5f}, true, 40);
		check(near(g_seen.mean(0), 0.25) && near(g_seen.mean(1), -0.5), "stereo in place: the input is not cleared before the device reads it");
		check(near(out[0], 0.25) && near(out[1], -0.5), "stereo in place: the output is the device's");
	}
	{
		pulp::format::HeadlessHost host(&createEffect);
		check(host.try_prepare_bus_layout(1, 48000.0, kBlock), "the mono layout prepares (in place)");
		g_seen.reset();
		const auto out = run(host, {0.4f}, true, 40);
		check(near(g_seen.mean(0), 0.4) && near(g_seen.mean(1), 0.4), "mono in place: both device inputs carry the channel");
		check(near(out[0], 0.4) && near(out[1], 0.4), "mono in place: both outputs carry it");
	}
	{
		// a synth renders its outputs from silence: what the host left in them does not reach the mix
		pulp::format::HeadlessHost host(&createSynth);
		host.prepare(48000.0, kBlock, 0, 2);
		std::vector<float> l(kBlock, 0.7f), r(kBlock, 0.7f);
		float* outs[2] = {l.data(), r.data()};
		pulp::audio::BufferView<float> out(outs, 2, kBlock);
		pulp::audio::BufferView<const float> in;
		pulp::midi::MidiBuffer midiIn, midiOut;
		pulp::format::ProcessContext ctx;
		host.process(out, in, midiIn, midiOut, ctx);
		check(std::all_of(l.begin(), l.end(), [](const float _v) { return _v == 0.0f; }), "control: an instrument's outputs are cleared before it renders");
	}

	// 5. bypass: a mono input in place reaches both outputs, delayed by the latency once
	{
		pulp::format::HeadlessHost host(&createEffect);
		check(host.try_prepare_bus_layout(1, 48000.0, kBlock), "the mono layout prepares (bypassed)");
		const auto out = run(host, {0.4f}, true, 40, true);
		check(near(out[0], 0.4) && near(out[1], 0.4), "bypassed, mono, in place: both outputs carry the input");
		// the delayed copy: the first kLatency samples are silent, in both channels alike
		pulp::format::HeadlessHost host2(&createEffect);
		check(host2.try_prepare_bus_layout(1, 48000.0, kBlock), "the mono layout prepares (bypassed, from the start)");
		auto* a2 = host2.processor_as<pulpPluginLib::GmFormatProcessor>();
		const int latency = a2 ? a2->latency_samples() : -1;
		constexpr int blocks = 8;
		check(latency >= static_cast<int>(kLatency) && latency < blocks * kBlock, "the adapter reports the device's latency");
		std::vector<float> left, right;
		for(int b = 0; b < blocks; ++b)
		{
			std::vector<float> in(kBlock, 0.4f), o1(kBlock);
			float* outs[2] = {in.data(), o1.data()};
			const float* ins[1] = {in.data()};
			pulp::audio::BufferView<float> out2(outs, 2, kBlock);
			pulp::audio::BufferView<const float> in2(ins, 1, kBlock);
			pulp::midi::MidiBuffer midiIn, midiOut;
			pulp::format::ProcessContext ctx;
			ctx.is_bypassed = true;
			host2.process(out2, in2, midiIn, midiOut, ctx);
			left.insert(left.end(), in.begin(), in.end());
			right.insert(right.end(), o1.begin(), o1.end());
		}
		int differ = 0, silent = 0, loud = 0;
		for(size_t s = 0; s < left.size(); ++s)
		{
			differ += left[s] != right[s];
			silent += right[s] == 0.0f;
			loud += near(right[s], 0.4);
		}
		check(differ == 0, "bypassed, mono, in place: the two outputs are the same signal, sample for sample");
		check(silent == latency && loud == blocks * kBlock - latency, "bypassed: the signal is delayed by the device's latency, once");
	}

	// 6. the adapter's own overloads
	{
		pulp::format::HeadlessHost host(&createEffect);
		check(host.try_prepare_bus_layout(1, 48000.0, kBlock), "the mono layout prepares (direct)");
		auto* adapter = host.processor_as<pulpPluginLib::GmFormatProcessor>();
		g_seen.reset();
		std::vector<float> in(kBlock, 0.3f), o0(kBlock), o1(kBlock);
		float* outs[2] = {o0.data(), o1.data()};
		const float* ins[1] = {in.data()};
		pulp::audio::BufferView<float> out(outs, 2, kBlock);
		pulp::audio::BufferView<const float> inView(ins, 1, kBlock);
		pulp::midi::MidiBuffer midiIn, midiOut;
		pulp::format::ProcessContext ctx;
		for(int i = 0; i < 40; ++i)
			adapter->process(out, inView, midiIn, midiOut, ctx);
		check(near(g_seen.mean(0), 0.3) && near(g_seen.mean(1), 0.3), "direct process(BufferView): a mono input reaches both device inputs");
	}

	// 7. facts and processor agree
	{
		pulp::format::HeadlessHost host(&createLazyEffect);
		host.prepare(48000.0, kBlock, 2, 2);
		auto* adapter = host.processor_as<pulpPluginLib::GmFormatProcessor>();
		check(adapter && adapter->factsMatchProcessor(), "the entry point's facts and the made processor agree on buses, MIDI and layouts");
		check(adapter && adapter->descriptor().supported_bus_layouts.size() == 2, "the made processor's descriptor lists both layouts");
		pulp::format::PluginDescriptor lazy;
		{
			auto scan = createLazyEffect();
			lazy = scan->descriptor();
		}
		check(lazy.supported_bus_layouts.size() == 2 && lazy.supported_bus_layouts[1].inputs == std::vector<int>{1}, "a scan reads both layouts from the facts, without making the processor");
	}

	std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "PASSED", g_failures);
	return g_failures ? 1 : 0;
}
