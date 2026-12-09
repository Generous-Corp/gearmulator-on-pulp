#pragma once

#include "baseLib/event.h"
#include "gmStateValues.h"

#include <unordered_map>

// A product's pluginLib::Processor as a Pulp plug-in: the format adapter between Pulp's
// pulp::format::Processor (which the AU, CLAP and VST3 entry points host) and the upstream processor
// the original build wraps in the framework's AudioProcessor type. It forwards what the framework wrapper forwarded:
// buses, parameters, playback configuration, audio and MIDI, state and latency.
//
// Parameters: the controller registers them through the processor's PulpParameterHost. Each becomes
// a Pulp parameter with the AU id the original build gives it, the parameter's own range in source
// units, its default, its group, and its value texts both ways. A host write reaches the parameter
// as the original framework's host automation did (Parameter::setValue with the normalised value); a change the
// plug-in makes reaches the host through the parameter's Host callbacks.

#include "jucePluginLib/processor.h"

#include <pulp/format/audio_workgroup_client.hpp>
#include <pulp/format/processor.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pulpPluginLib
{
	class PulpParameterHost;

#ifndef GM_PULP_VENDOR
#define GM_PULP_VENDOR "The Usual Suspects (Pulp)"
#endif

	struct GmBusFacts
	{
		std::string name;
		int channels = 2;
	};

	// The host-selectable layouts of an effect, as the stock effects accept them: a stereo main output with the stereo input
	// (first, the host's default) or a mono input played on both of the device's inputs (see Processor::processAudio). An
	// effect is a product with exactly one stereo input bus and a stereo main output; an instrument has none, which leaves the
	// descriptor's flexible default. One rule for the entry point's facts and the made processor, so they cannot differ.
	template<class Buses>
	std::vector<pulp::format::BusLayoutConfiguration> gmEffectBusLayouts(const bool _isEffect, const Buses& _inputs, const Buses& _outputs)
	{
		if(!_isEffect || _inputs.size() != 1 || _inputs[0].channels != 2 || _outputs.empty() || _outputs[0].channels != 2)
			return {};
		std::vector<pulp::format::BusLayoutConfiguration> layouts;
		const auto layout = [&](const int _in, const char* _name)
		{
			pulp::format::BusLayoutConfiguration l;
			l.inputs = {_in};
			for(const auto& o : _outputs)
				l.outputs.push_back(static_cast<int>(o.channels));
			l.name = _name;
			layouts.push_back(std::move(l));
		};
		layout(2, "Stereo");
		layout(1, "Mono in");
		return layouts;
	}

	struct GmDescriptorFacts
	{
		std::vector<GmBusFacts> inputs;
		std::vector<GmBusFacts> outputs;
		bool acceptsMidi = true;
		bool producesMidi = true;
		// the processor's tail (getTailLengthSeconds), in seconds, for the descriptor's tail in samples; -1 is infinite (a product's
		// own translation unit may be built with finite-math-only, in which an infinity does not survive being passed around)
		double tailSeconds = 0.0;
	};

	// The descriptor holds a tail in samples and no rate: before the host has told the rate (a scan) the tail is declared at the
	// rate hosts use most, and once the processor is prepared at the host's rate, which the CLAP and VST3 read after activation.
	inline constexpr double kGmTailRate = 48000.0;

	// the descriptor's tail in samples for a tail in seconds: -1 is infinite
	inline int gmTailSamples(const double _seconds, const double _rate = kGmTailRate)
	{
		if(_seconds < 0.0 || !(_seconds < 1.0e9))
			return -1;
		return static_cast<int>(_seconds * _rate + 0.5);
	}

	struct GmPluginInfo
	{
		std::string name;
		std::string manufacturer;
		std::string bundleId;
		std::string version;
		pulp::format::PluginCategory category = pulp::format::PluginCategory::Instrument;
		// What the descriptor says about the product's buses and MIDI, when the entry point knows it. A host's scan reads the
		// descriptor and goes no further; with these the product's processor, which loads its ROMs and builds its device when
		// it is made, is not made until the plug-in is set up. Without them the descriptor is read from a made processor.
		std::optional<GmDescriptorFacts> facts;
		// The host state (CLAP, VST3) carries the processor's bytes with the parameter values that are not at their default
		// after them, and the parameter store as the adapter writes it by default is left out: see gmStateValues.h. Off, the
		// state is what the processor writes and the full store beside it. The AU keeps its own class info either way.
		bool stateCarriesParameters = false;
		// Parameter changes the host may send to the device per second of audio, a floor of one per block; 0: the
		// build-wide rule (gmHostWriteBudget, off by default). The Virus TI's firmware loses its program flow when it is sent
		// more than about a thousand parameter changes a second for a few seconds, which a validator's automation pass does
		// by changing every parameter at every block; its stock plug-in is spared by its host wrapper's slow, coalescing
		// delivery. A host's own automation is far below this, so a product that sets it gives up nothing audible.
		double hostWritesPerSecond = 0.0;
	};

	using GmProcessorFactory = std::function<std::unique_ptr<pluginLib::Processor>()>;

	class GmFormatProcessor : public pulp::format::Processor, public pulp::format::AudioWorkgroupClient
	{
	public:
		// one host-visible parameter: its Pulp id (the AU id) and the range the host converts with
		struct HostParameter
		{
			uint32_t id = 0;
			int minimum = 0;
			int maximum = 0;
			int defaultValue = 0;
			bool discrete = false;
			bool boolean = false;	// two states and discrete (pluginLib::Parameter::isBoolean and isDiscrete)
			bool meta = false;	// drives derived parameters (pluginLib::Parameter::isMetaParameter); read after the controller links them
			pluginLib::Parameter* parameter = nullptr;	// null in the process-wide host surface, which outlives instances
			// where the host lists it: 0 for the part and global groups, n for the n-th "version" group (parameters a
			// later release added), which the originals list after all others, a group at a time
			uint32_t listRank = 0;
			int step = 1;	// the description's step (values on a grid from the minimum)
		};

		GmFormatProcessor(GmPluginInfo _info, const GmProcessorFactory& _factory);
		~GmFormatProcessor() override;

		pulp::format::PluginDescriptor descriptor() const override;
		void define_parameters(pulp::state::StateStore& _store) override;
		void prepare(const pulp::format::PrepareContext& _context) override;
		void release() override;

		void process(pulp::audio::BufferView<float>& _output, const pulp::audio::BufferView<const float>& _input,
			pulp::midi::MidiBuffer& _midiIn, pulp::midi::MidiBuffer& _midiOut, const pulp::format::ProcessContext& _context) override;
		void process(pulp::format::ProcessBuffers& _audio, pulp::midi::MidiBuffer& _midiIn, pulp::midi::MidiBuffer& _midiOut,
			const pulp::format::ProcessContext& _context) override;

		std::vector<uint8_t> serialize_plugin_state() const override;
		bool deserialize_plugin_state(std::span<const uint8_t> _data) override;
		// the AU class info carries these bytes under the product's own key (gmAuInstrument.h), so the adapter's blob holds the parameters only
		bool class_info_owns_plugin_state() const override { return true; }
		// only once the store exists: the trailer is written from it, and the adapter leaves its own store out when this is true
		bool plugin_state_carries_parameters() const override { return m_info.stateCarriesParameters && m_store != nullptr; }
		int latency_samples() const override;

		// The host's render workgroup, as an AU host publishes it (kAudioUnitProperty_RenderContextObserver): the emulation
		// threads join it, and CoreAudio is not asked for one (HostAudioWorkgroup). A format without such a publication (CLAP,
		// VST3) is served by HostAudioWorkgroup's question, asked only while real-time audio runs. The emulation threads
		// hold their own reference, so the host's context may end without them being left behind; they leave at their next block
		void set_audio_workgroup(void* _workgroup) noexcept override { publishWorkgroup(_workgroup); }
		void set_audio_workgroup_from_render_context(void* _workgroup) noexcept override { publishWorkgroup(_workgroup); }
		void wait_for_audio_workgroup_update() noexcept override {}
		// the processor's tail in seconds, infinity for an infinite one (judged here, in a translation unit built without
		// finite-math-only, where an infinity survives a comparison)
		double tailTimeSeconds() const;

		// the parameter changes the host may send to the device in a block of _numSamples (see GmPluginInfo::hostWritesPerSecond)
		size_t hostWriteBudget(uint32_t _numSamples) const;
	private:
		// takes _n changes of a paced product's credit; false (nothing taken) when it holds less and _clamp is not set
		bool takeBudgetCredit(double _n, bool _clamp = false);
	public:

		// The editor is the product's own, built by the editor-host contract factory the plug-in declares
		// (pulp_add_plugin ... UI gmPulpEditorUi, gmEditorFactory.h) and reached through editor_factory().
		// has_editor() answers for Pulp's own view editor path (create_view), which this adapter does not use.
		bool has_editor() const override { return false; }

		pluginLib::Processor& getGmProcessor() { return processor(); }

		// true once the product's processor has been made (the first define_parameters, or an editor, or a state call)
		bool hasProcessor() const { return m_processor != nullptr; }

		// whether the entry point's descriptor facts equal what the made processor reports (true when there are none);
		// checked when the processor is made, and logged when they differ, so a product that changes its buses cannot
		// leave a stale descriptor behind unnoticed
		bool factsMatchProcessor() const;
		const std::vector<HostParameter>& getHostParameters() const { return m_hostParameters; }

		// The text of a host parameter at an AU value (see gmAuValueText); false for an id this processor has no parameter for.
		bool auValueText(uint32_t _id, float _au, std::string& _text) const;
		const HostParameter* findHostParameter(uint32_t _id) const;

		// how many host writes and plug-in changes crossed the adapter, for tests
		uint64_t getHostWritesApplied() const { return m_hostWritesApplied.load(std::memory_order_relaxed); }
		uint64_t getPluginChangesPublished() const { return m_pluginChangesPublished.load(std::memory_order_relaxed); }
		// how many times applyHostWrites() read every parameter of the store (it skips the read when nothing was written)
		uint64_t getHostWriteScans() const { return m_hostWriteScans.load(std::memory_order_relaxed); }
		// how many host writes outside a block were left for the next blocks (the per-block budget was used up)
		uint64_t getHostWritesDeferred() const { return m_hostWritesDeferred.load(std::memory_order_relaxed); }

	private:
		void publishWorkgroup(void* _workgroup) noexcept;
		void processBuses(float* const* _outputs, size_t _outputCount, const float* const* _inputs, size_t _inputCount,
			uint32_t _numSamples, pulp::midi::MidiBuffer& _midiIn, pulp::midi::MidiBuffer& _midiOut,
			const pulp::format::ProcessContext& _context);
		void applyHostWrites(uint32_t _numSamples);
		size_t totalOutputChannels() const;
		void publishParameter(const pluginLib::Parameter& _p);
		bool underHostAutomation(const pluginLib::Parameter& _p) const;
		void reapplyHostValue(const pluginLib::Parameter& _p);
		void applyHostWrite(uint32_t _id, float _value);
		// sets each store parameter to its value in _values, or to its default when the state does not list it
		void applyStateValues(const std::vector<GmStateValue>& _values);

		// The product's processor is made on first use, not by the adapter's constructor: see GmPluginInfo::facts.
		// Main-thread entry points make it (define_parameters, prepare, state, editor); process() runs after prepare().
		pluginLib::Processor& processor() const;

		const GmPluginInfo m_info;
		const GmProcessorFactory m_factory;
		mutable std::unique_ptr<pluginLib::Processor> m_processor;
		mutable PulpParameterHost* m_parameterHost = nullptr;
		pulp::state::StateStore* m_store = nullptr;

		std::vector<HostParameter> m_hostParameters;
		// the store value last exchanged with each parameter, so that neither side echoes the other
		std::unique_ptr<std::atomic<float>[]> m_exchanged;
		// when the host last wrote each parameter (steady clock, ms), so a value another parameter derives onto one under
		// host automation is not published against that automation
		std::unique_ptr<std::atomic<int64_t>[]> m_lastHostWriteMs;
		// one reader per host parameter, so a scan indexes the store directly instead of hashing every id
		std::vector<pulp::state::ParamReader> m_readers;
		// the store's mutation generation at the last complete scan that found it unchanged while it was read (none: all ones)
		std::atomic<uint64_t> m_scannedGeneration{~uint64_t(0)};
		std::atomic<uint64_t> m_hostWriteScans{0};

		std::vector<synthLib::SMidiEvent> m_midi;
		std::vector<const float*> m_inputPointers;
		std::vector<float*> m_outputPointers;
		std::vector<float> m_scratch;	// output channels without a host buffer, one block each
		uint32_t m_maxFrames = 0;
		double m_sampleRate = 0.0;
		size_t m_hostWriteCursor = 0;	// where applyHostWrites resumes when the previous block's budget ran out
		std::atomic<size_t> m_writesSinceBlock{0};	// host writes applied outside a block since the last one (applyHostWrite)
		std::atomic<uint64_t> m_hostWritesDeferred{0};

		std::atomic<uint64_t> m_hostWritesApplied{0};
		std::atomic<uint64_t> m_pluginChangesPublished{0};

		// every value change of a host parameter, also those the device makes without notifying the host (a
		// patch loaded, a state restored): the store follows the parameter, as the original framework's AU wrapper reads the
		// parameter's live value. Declared last: released before the processor goes.
		std::vector<baseLib::EventListener<pluginLib::Parameter*>> m_valueListeners;

		// host writes outside process() (a host that sets a value and saves without rendering, a restored host
		// state): the store's main-thread listener applies them to the parameter at once, as the original framework's wrappers set
		// the parameter when the host does. applyHostWrites() still applies writes that arrive with a block.
		std::unordered_map<uint32_t, size_t> m_indexOfId;
		uint64_t m_seenRestoreRevision = 0;	// the audio thread's
		std::atomic<double> m_budgetCredit{0.0};	// parameter changes the product's own rate has accrued (applyHostWrites)
		pulp::state::ListenerToken m_hostWriteListener;
	};

	// The host surface of the product in this module, published by the first instance's
	// define_parameters (every instance registers the same descriptions). Format entry points that
	// cannot reach their processor (the AU class) read it. Entries carry no parameter pointer.
	const std::vector<GmFormatProcessor::HostParameter>& gmHostSurface();
	const GmFormatProcessor::HostParameter* gmHostSurfaceParameter(uint32_t _id);

	// The AU parameter list order the originals publish: by list rank, then by id (measured against their surfaces)
	std::vector<uint32_t> gmAuParameterOrder(const std::vector<GmFormatProcessor::HostParameter>& _params);

	// The transport a block hands the product processor: only what the host supplied, as the original framework's play head gives it.
	// ProcessContext's tempo is a 120 BPM default when the host has no beat-and-tempo callback, and synthLib turns any
	// tempo into MIDI clock for the device.
	struct GmBlockTransport
	{
		bool hasBpm = false;
		double bpm = 0.0;
		bool hasPpq = false;
		double ppqPosition = 0.0;	// 0 when the host supplied no beat position (hasPpq false)
		bool isPlaying = false;
		synthLib::HostLoop loop;	// active when the host plays a loop and says where it is
		bool nonRealtime = false;	// an offline render
	};
	GmBlockTransport gmBlockTransport(const pulp::format::ProcessContext& _context);

	// how many host parameter changes go to the device in one block of _numSamples (see applyHostWrites); unlimited
	// while the budget is off
	size_t gmHostWriteBudget(uint32_t _numSamples, double _sampleRate);
	// the budget is off unless enabled (process-wide); off, every host change goes to the device in its block
	void gmSetHostWriteBudgetEnabled(bool _enabled);
	// The budget a product's own rate gives for a block of _numSamples at _sampleRate: at least one change
	size_t gmHostWriteBudgetAt(double _perSecond, uint32_t _numSamples, double _sampleRate);
	bool gmHostWriteBudgetEnabled();
	// The ids in the order the original's AU lists them: ascending (measured against the original).
	const std::vector<uint32_t>& gmHostSurfaceIdsInAuOrder();

	// AU units the original build presents, measured against the original:
	// a discrete parameter is an index from 0, any other a 0..1 fraction of its range. The store keeps
	// source units.
	float sourceToAu(const GmFormatProcessor::HostParameter& _p, float _source);
	float auToSource(const GmFormatProcessor::HostParameter& _p, float _au);
	// The text of an AU value, as the host's ParameterStringFromValue asks for it.
	std::string gmAuValueText(const GmFormatProcessor::HostParameter& _p, float _au);
	float auMaximum(const GmFormatProcessor::HostParameter& _p);
}
