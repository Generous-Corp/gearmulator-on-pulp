#include "gmFormatProcessor.h"

#include <pulp/format/plugin_state_io.hpp>

#include "pulpParameterHost.h"

#include "jucePluginLib/controller.h"
#include "jucePluginLib/parameter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace pulpPluginLib
{
	namespace
	{
		float toNormalised(const GmFormatProcessor::HostParameter& _p, const float _source)
		{
			const auto span = static_cast<float>(_p.maximum - _p.minimum);
			if(span <= 0.0f)
				return 0.0f;
			const auto clamped = std::clamp(_source, static_cast<float>(_p.minimum), static_cast<float>(_p.maximum));
			return (clamped - static_cast<float>(_p.minimum)) / span;
		}

		int64_t nowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// how long after the host last wrote a parameter it counts as under host automation (a host plays an
		// envelope as a write every block or two, but sends nothing over a flat stretch)
		constexpr int64_t g_hostAutomationWindowMs = 500;

		// parameter changes sent to the device per second of audio (and at least this many per block): far above any
		// host's automation, far below the flood that derails the emulated firmware (see applyHostWrites)
		constexpr double g_hostWritesPerSecond = 12000.0;
		constexpr size_t g_minHostWritesPerBlock = 32;

		bool sameValue(const float _a, const float _b)
		{
			return _a == _b || (std::isnan(_a) && std::isnan(_b));
		}

		// host MIDI in sample order: short messages and SysEx are separate lists in a MidiBuffer, one list
		// in the order the device sees them in the original build. Equal offsets keep short messages first.
		void collectHostMidi(const pulp::midi::MidiBuffer& _in, std::vector<synthLib::SMidiEvent>& _out)
		{
			for(const auto& e : _in)
			{
				if(e.size() == 0)
					continue;
				const auto* b = e.data();
				_out.emplace_back(synthLib::MidiEventSource::Host, b[0], e.size() > 1 ? b[1] : 0, e.size() > 2 ? b[2] : 0,
					static_cast<uint32_t>(std::max(0, e.sample_offset)));
			}
			for(const auto& s : _in.sysex())
			{
				if(s.data.size() == 0)
					continue;
				synthLib::SMidiEvent ev(synthLib::MidiEventSource::Host);
				ev.sysex.assign(s.data.data(), s.data.data() + s.data.size());
				ev.offset = static_cast<uint32_t>(std::max(0, s.sample_offset));
				_out.push_back(std::move(ev));
			}
			std::stable_sort(_out.begin(), _out.end(), [](const synthLib::SMidiEvent& _a, const synthLib::SMidiEvent& _b)
			{
				return _a.offset < _b.offset;
			});
		}
	}

	namespace
	{
		struct HostSurface
		{
			std::once_flag once;
			std::vector<GmFormatProcessor::HostParameter> list;
			std::unordered_map<uint32_t, size_t> byId;
			std::vector<uint32_t> idsInAuOrder;
		};

		HostSurface& hostSurface()
		{
			static HostSurface s;
			return s;
		}

		void publishHostSurface(const std::vector<GmFormatProcessor::HostParameter>& _params)
		{
			auto& s = hostSurface();
			std::call_once(s.once, [&]
			{
				s.list = _params;
				for(size_t i = 0; i < s.list.size(); ++i)
				{
					s.list[i].parameter = nullptr;
					s.byId.emplace(s.list[i].id, i);
				}
				s.idsInAuOrder = gmAuParameterOrder(s.list);
			});
		}
	}

	const std::vector<GmFormatProcessor::HostParameter>& gmHostSurface()
	{
		return hostSurface().list;
	}

	std::vector<uint32_t> gmAuParameterOrder(const std::vector<GmFormatProcessor::HostParameter>& _params)
	{
		std::vector<std::pair<uint32_t, uint32_t>> keyed;
		keyed.reserve(_params.size());
		for(const auto& p : _params)
			keyed.emplace_back(p.listRank, p.id);
		std::sort(keyed.begin(), keyed.end());
		std::vector<uint32_t> ids;
		ids.reserve(keyed.size());
		for(const auto& k : keyed)
			ids.push_back(k.second);
		return ids;
	}

	const std::vector<uint32_t>& gmHostSurfaceIdsInAuOrder()
	{
		return hostSurface().idsInAuOrder;
	}

	const GmFormatProcessor::HostParameter* gmHostSurfaceParameter(const uint32_t _id)
	{
		const auto& s = hostSurface();
		const auto it = s.byId.find(_id);
		return it == s.byId.end() ? nullptr : &s.list[it->second];
	}

	float sourceToAu(const GmFormatProcessor::HostParameter& _p, const float _source)
	{
		const auto clamped = std::clamp(_source, static_cast<float>(_p.minimum), static_cast<float>(_p.maximum));
		const auto offset = std::round(clamped) - static_cast<float>(_p.minimum);
		if(_p.discrete)
			return offset;
		const auto span = static_cast<float>(_p.maximum - _p.minimum);
		return span > 0.0f ? offset / span : 0.0f;
	}

	float auToSource(const GmFormatProcessor::HostParameter& _p, const float _au)
	{
		const auto span = static_cast<float>(_p.maximum - _p.minimum);
		const auto offset = _p.discrete ? _au : std::clamp(_au, 0.0f, 1.0f) * span;
		// a stepped parameter is left unrounded: the store snaps it to its grid (ParamRange::step), and rounding first
		// would round twice (57.6 to 58, then 58 to the upper step, where the originals take the lower)
		if(!_p.discrete && _p.step > 1)
			return std::clamp(static_cast<float>(_p.minimum) + offset, static_cast<float>(_p.minimum), static_cast<float>(_p.maximum));
		const auto value = _p.minimum + static_cast<int>(std::lround(offset));
		return static_cast<float>(std::clamp(value, _p.minimum, _p.maximum));
	}

	std::string gmAuValueText(const GmFormatProcessor::HostParameter& _p, const float _au)
	{
		// the AU value is the position the host asks about, as the original's AU takes it: a
		// discrete parameter's index over its span, any other a 0..1 fraction. It is not rounded to a source unit first,
		// which moves a position between two steps of a stepped parameter to the other step.
		const auto span = static_cast<float>(_p.maximum - _p.minimum);
		const auto normalised = _p.discrete ? (span > 0.0f ? _au / span : 0.0f) : _au;
		return _p.parameter->getValueText(std::clamp(normalised, 0.0f, 1.0f));
	}

	float auMaximum(const GmFormatProcessor::HostParameter& _p)
	{
		return _p.discrete ? static_cast<float>(_p.maximum - _p.minimum) : 1.0f;
	}

	namespace
	{
		// GM_PULP_TRACE_INSTANCES=1: one stderr line per adapter construction and destruction, with the
		// running count and the time the product's processor took to construct (open-time measurement)
		bool traceInstances()
		{
			static const bool on = std::getenv("GM_PULP_TRACE_INSTANCES") != nullptr;
			return on;
		}
		std::atomic<int> g_instances{0};
	}

	GmFormatProcessor::GmFormatProcessor(GmPluginInfo _info, const GmProcessorFactory& _factory)
		: m_info(std::move(_info))
		, m_factory(_factory)
	{
		// a descriptor without facts is read from the processor, so it is made now, as it always was;
		// GM_PULP_EAGER_PROCESSOR=1 does the same for a product that has them (the comparison for scan-cost measurements)
		if(!m_info.facts || std::getenv("GM_PULP_EAGER_PROCESSOR"))
			processor();
	}

	pluginLib::Processor& GmFormatProcessor::processor() const
	{
		if(!m_processor)
		{
			const auto t0 = std::chrono::steady_clock::now();
			m_processor = m_factory();
			if(traceInstances())
				std::fprintf(stderr, "GM_TRACE adapter constructed (live %d), processor %.1f ms\n", ++g_instances,
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
			m_parameterHost = dynamic_cast<PulpParameterHost*>(&m_processor->getParameterHost());
			if(!factsMatchProcessor())
			{
				std::fprintf(stderr, "GM_WARNING %s: the descriptor facts in the entry point differ from the processor's buses or MIDI flags\n", m_info.name.c_str());
				// the descriptor test runs with this set: a product whose buses changed fails it, rather than shipping a stale descriptor
				if(std::getenv("GM_PULP_FACTS_STRICT"))
					std::abort();
			}
		}
		return *m_processor;
	}

	bool GmFormatProcessor::factsMatchProcessor() const
	{
		if(!m_info.facts || !m_processor)
			return true;
		const auto& f = *m_info.facts;
		const auto& buses = m_processor->getBusesProperties();
		auto same = [](const auto& _facts, const auto& _buses)
		{
			if(_facts.size() != _buses.size())
				return false;
			for(size_t i = 0; i < _facts.size(); ++i)
			{
				if(_facts[i].name != _buses[i].name || _facts[i].channels != static_cast<int>(_buses[i].channels))
					return false;
			}
			return true;
		};
		// the layouts an effect offers follow from its buses and whether it is an effect, so a product that changes either
		// would leave its descriptor stale: compared as the descriptor builds them
		const auto sameLayouts = [](const auto& _a, const auto& _b)
		{
			if(_a.size() != _b.size())
				return false;
			for(size_t i = 0; i < _a.size(); ++i)
			{
				if(_a[i].inputs != _b[i].inputs || _a[i].outputs != _b[i].outputs)
					return false;
			}
			return true;
		};
		return same(f.inputs, buses.inputs) && same(f.outputs, buses.outputs) && f.acceptsMidi == m_processor->acceptsMidi() && f.producesMidi == m_processor->producesMidi()
			&& gmTailSamples(f.tailSeconds) == gmTailSamples(m_processor->getTailLengthSeconds())
			&& sameLayouts(gmEffectBusLayouts(m_info.category == pulp::format::PluginCategory::Effect, f.inputs, f.outputs),
				gmEffectBusLayouts(!m_processor->getProperties().isSynth, buses.inputs, buses.outputs));
	}

	GmFormatProcessor::~GmFormatProcessor()
	{
		if(traceInstances() && m_processor)
			std::fprintf(stderr, "GM_TRACE adapter destroyed (live %d)\n", --g_instances);
		if(m_parameterHost)
		{
			m_parameterHost->onBeginGesture = nullptr;
			m_parameterHost->onEndGesture = nullptr;
			m_parameterHost->onValueChanged = nullptr;
		}
		// the listeners unsubscribe from the store and from the processor's parameters, which go with the processor:
		// released first, or each one's removal reads a parameter already freed
		m_hostWriteListener.reset();
		m_valueListeners.clear();
		m_processor.reset();
	}

	pulp::format::PluginDescriptor GmFormatProcessor::descriptor() const
	{
		pulp::format::PluginDescriptor d;
		d.name = m_info.name;
		d.manufacturer = m_info.manufacturer;
		d.bundle_id = m_info.bundleId;
		d.version = m_info.version;
		d.category = m_info.category;

		// the descriptor starts with a default stereo main in and out; the processor's buses replace them
		d.input_buses.clear();
		d.output_buses.clear();
		if(m_info.facts && !m_processor)
		{
			for(const auto& b : m_info.facts->inputs)
				d.input_buses.push_back({b.name, b.channels});
			for(const auto& b : m_info.facts->outputs)
				d.output_buses.push_back({b.name, b.channels});
			d.accepts_midi = m_info.facts->acceptsMidi;
			d.produces_midi = m_info.facts->producesMidi;
			d.tail_samples = gmTailSamples(m_info.facts->tailSeconds);
			d.supported_bus_layouts = gmEffectBusLayouts(m_info.category == pulp::format::PluginCategory::Effect, m_info.facts->inputs, m_info.facts->outputs);
			return d;
		}
		const auto& buses = processor().getBusesProperties();
		for(const auto& b : buses.inputs)
			d.input_buses.push_back({b.name, static_cast<int>(b.channels)});
		for(const auto& b : buses.outputs)
			d.output_buses.push_back({b.name, static_cast<int>(b.channels)});

		d.accepts_midi = processor().acceptsMidi();
		d.produces_midi = processor().producesMidi();
		d.tail_samples = gmTailSamples(processor().getTailLengthSeconds(), m_sampleRate > 0.0 ? m_sampleRate : kGmTailRate);
		d.supported_bus_layouts = gmEffectBusLayouts(!processor().getProperties().isSynth, buses.inputs, buses.outputs);
		return d;
	}

	void GmFormatProcessor::define_parameters(pulp::state::StateStore& _store)
	{
		m_store = &_store;
		m_hostParameters.clear();

		// creating the controller registers its parameters with the processor's host
		const auto t0 = std::chrono::steady_clock::now();
		processor().getController();
		if(traceInstances())
			std::fprintf(stderr, "GM_TRACE define_parameters: controller %.1f ms\n",
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());

		if(!m_parameterHost)
			return;

		const auto& groups = m_parameterHost->getGroups();
		for(size_t g = 0; g < groups.size(); ++g)
			_store.add_group({.id = static_cast<int>(g + 1), .name = groups[g].name});

		const auto& entries = m_parameterHost->getEntries();

		// the n-th "version" group (in registration order) lists after all others, as the originals publish them
		std::vector<std::string> versionGroups;
		for(const auto& g : groups)
		{
			if(g.id.rfind("version", 0) == 0)
				versionGroups.push_back(g.id);
		}
		const auto listRank = [&versionGroups](const std::string& _groupId) -> uint32_t
		{
			const auto it = std::find(versionGroups.begin(), versionGroups.end(), _groupId);
			return it == versionGroups.end() ? 0u : static_cast<uint32_t>(it - versionGroups.begin()) + 1u;
		};
		m_hostParameters.reserve(entries.size());
		m_exchanged = std::make_unique<std::atomic<float>[]>(entries.size());
		m_lastHostWriteMs = std::make_unique<std::atomic<int64_t>[]>(entries.size());
		for(size_t i = 0; i < entries.size(); ++i)
			m_lastHostWriteMs[i].store(std::numeric_limits<int64_t>::min() / 2, std::memory_order_relaxed);

		for(size_t i = 0; i < entries.size(); ++i)
		{
			const auto& e = entries[i];
			auto* p = e.parameter;
			const auto& desc = p->getDescription();

			HostParameter hp;
			hp.id = e.auId;
			hp.minimum = desc.range.getStart();
			hp.maximum = desc.range.getEnd();
			hp.defaultValue = p->getDefault();
			hp.discrete = p->isDiscrete();
			// the originals report a two-state parameter as Boolean only when it is also discrete; a continuous one with
			// two states stays Generic (measured against their AU surfaces)
			hp.boolean = p->isBoolean() && hp.discrete;
			hp.meta = p->isMetaParameter();
			hp.parameter = p;
			hp.listRank = listRank(e.groupId);
			hp.step = desc.step > 0 ? desc.step : 1;
			m_hostParameters.push_back(hp);

			int groupId = 0;
			for(size_t g = 0; g < groups.size(); ++g)
			{
				if(groups[g].id == e.groupId)
					groupId = static_cast<int>(g + 1);
			}

			pulp::state::ParamInfo info;
			info.id = static_cast<pulp::state::ParamID>(hp.id);
			info.name = p->getName();
			// the description's step: a stepped parameter (Vavra's octaves, 16..112 in steps of 12) takes only the values
			// of its grid from the minimum, so a host value between them reads and sets the nearest one, as the originals do
			const auto step = desc.step > 0 ? static_cast<float>(desc.step) : 1.0f;
			info.range = {static_cast<float>(hp.minimum), static_cast<float>(hp.maximum), static_cast<float>(hp.defaultValue), step};
			if(!hp.discrete && step > 1.0f)
				info.kind = pulp::state::ParamKind::Integer;	// the SDK snaps a non-continuous kind to the step
			info.group_id = groupId;
			// the device takes a parameter's base value only (applyHostWrites reads the store's value, never a
			// modulated one), so a host is not offered modulation it would send for nothing; the originals offer none
			info.modulatable = false;
			info.to_string = [hp](const float _value)
			{
				return hp.parameter->getValueText(toNormalised(hp, _value));
			};
			info.from_string = [hp](const std::string& _text)
			{
				const auto n = hp.parameter->getValueForText(_text);
				if(std::isnan(n))
					return std::numeric_limits<float>::quiet_NaN();
				return static_cast<float>(hp.minimum) + std::round(n * static_cast<float>(hp.maximum - hp.minimum));
			};
			if(hp.discrete)
			{
				// a two-state parameter is a toggle, which every format adapter presents as one (AU: the Boolean unit)
				info.kind = hp.boolean ? pulp::state::ParamKind::Toggle : pulp::state::ParamKind::Enum;
				info.value_labels = p->getAllValueTexts();
			}
			_store.add_parameter(std::move(info));

			// a parameter nothing has stored yet holds its range start; the host reads its default there, as the parameters
			// this replaces gave (the original framework's started at the default). The store follows the host, or a state saved from it
			// restores the range start where the host had shown the default, and the host's parameter objects, copied from
			// the store at the restore, change under it
			const auto current = p->hasStoredValue()
				? static_cast<float>(p->getUnnormalizedValue())
				: static_cast<float>(std::clamp(hp.defaultValue, hp.minimum, hp.maximum));
			m_exchanged[i].store(current, std::memory_order_relaxed);
			_store.set_value(static_cast<pulp::state::ParamID>(hp.id), current);
		}

		publishHostSurface(m_hostParameters);

		m_readers.clear();
		m_readers.reserve(m_hostParameters.size());
		for(const auto& hp : m_hostParameters)
			m_readers.push_back(_store.param_reader(static_cast<pulp::state::ParamID>(hp.id)));
		m_scannedGeneration.store(~uint64_t(0), std::memory_order_relaxed);

		m_parameterHost->onBeginGesture = [this](const pluginLib::Parameter& _p)
		{
			const auto idx = static_cast<size_t>(_p.getParameterIndex());
			if(m_store && idx < m_hostParameters.size())
				m_store->begin_gesture(static_cast<pulp::state::ParamID>(m_hostParameters[idx].id));
		};
		m_parameterHost->onEndGesture = [this](const pluginLib::Parameter& _p)
		{
			const auto idx = static_cast<size_t>(_p.getParameterIndex());
			if(m_store && idx < m_hostParameters.size())
				m_store->end_gesture(static_cast<pulp::state::ParamID>(m_hostParameters[idx].id));
		};
		m_parameterHost->onValueChanged = [this](const pluginLib::Parameter& _p, float)
		{
			publishParameter(_p);
		};

		// a change the device makes without notifying the host (a patch loaded, a state restored) reaches the
		// parameter's stored value only; the store follows it there too. A host write (automation) arrives here as
		// well, later on the main thread, holding the value the device rounded it to: it is the host's own value and
		// is not published. Publishing it wrote the rounded value back into the store, which a format adapter reports
		// to the host as a plug-in edit, once per automated block; a CLAP host then stops playing its automation
		// into the parameter. By then the store may already hold newer automation, so the origin decides, not the value.
		// While the host automates a parameter the store follows the host, not the device: a value derived from another
		// parameter, or the device answering a host write after the host has moved on (a device change, arriving late
		// with the older value), would replace the host's automation in the store and reach the host as a plug-in
		// edit. Such a change is not published, and the parameter is taken back to the host's value in the next block.
		// A user edit (Ui) still publishes
		m_valueListeners.clear();
		m_valueListeners.reserve(m_hostParameters.size());
		for(const auto& hp : m_hostParameters)
			m_valueListeners.emplace_back(hp.parameter->onValueChanged, [this](pluginLib::Parameter* _p)
			{
				const auto origin = _p->getChangeOrigin();
				if(origin == pluginLib::Parameter::Origin::HostAutomation)
					return;
				if(origin != pluginLib::Parameter::Origin::Ui && underHostAutomation(*_p))
				{
					reapplyHostValue(*_p);
					return;
				}
				publishParameter(*_p);
			});

		// host to device outside process(), and a restored host state applied to the parameters (Reconcile)
		m_indexOfId.clear();
		for(size_t i = 0; i < m_hostParameters.size(); ++i)
			m_indexOfId[m_hostParameters[i].id] = i;
		m_hostWriteListener = _store.add_listener([this](const pulp::state::ParamID _id, const float _value) { applyHostWrite(_id, _value); },
			pulp::state::ListenerThread::Main, pulp::state::ListenerRestoreBehavior::Reconcile);
	}

	bool GmFormatProcessor::auValueText(const uint32_t _id, const float _au, std::string& _text) const
	{
		const HostParameter* hp = nullptr;
		const auto it = m_indexOfId.find(_id);
		if(it != m_indexOfId.end())
			hp = &m_hostParameters[it->second];
		else
		{
			for(const auto& h : m_hostParameters)
			{
				if(h.id == _id)
				{
					hp = &h;
					break;
				}
			}
		}
		if(!hp || !hp->parameter)
			return false;
		_text = gmAuValueText(*hp, _au);
		return true;
	}

	void GmFormatProcessor::applyHostWrite(const uint32_t _id, const float _value)
	{
		const auto it = m_indexOfId.find(_id);
		if(it == m_indexOfId.end())
			return;
		const auto& hp = m_hostParameters[it->second];
		// the store following a parameter (publishParameter) comes back here: already exchanged, nothing to apply
		if(sameValue(_value, m_exchanged[it->second].load(std::memory_order_relaxed)))
			return;
		// What reaches the device between two blocks reaches it all in the next block, so writes outside a block (a
		// stopped host's params.flush) share the per-block budget with applyHostWrites: past it a write stays in the
		// store and the next blocks apply it within their budget. A few writes still reach the parameter at once
		const bool paced = m_info.hostWritesPerSecond > 0.0;
		if(paced ? !takeBudgetCredit(1.0) : m_writesSinceBlock.load(std::memory_order_relaxed) >= hostWriteBudget(m_maxFrames))
		{
			m_hostWritesDeferred.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		if(!paced)
			m_writesSinceBlock.fetch_add(1, std::memory_order_relaxed);
		m_exchanged[it->second].store(_value, std::memory_order_relaxed);
		m_lastHostWriteMs[it->second].store(nowMs(), std::memory_order_relaxed);
		hp.parameter->setValue(toNormalised(hp, std::round(_value)));
		m_hostWritesApplied.fetch_add(1, std::memory_order_relaxed);
	}

	void GmFormatProcessor::reapplyHostValue(const pluginLib::Parameter& _p)
	{
		const auto idx = static_cast<size_t>(_p.getParameterIndex());
		if(!m_store || idx >= m_hostParameters.size() || m_hostParameters[idx].parameter != &_p)
			return;
		const auto& hp = m_hostParameters[idx];
		const auto hostValue = m_store->get_value(static_cast<pulp::state::ParamID>(hp.id));
		// applyHostWrites sets the parameter again when the store differs from what was last exchanged with it
		if(static_cast<float>(_p.getUnnormalizedValue()) != std::round(hostValue))
		{
			m_exchanged[idx].store(std::numeric_limits<float>::quiet_NaN(), std::memory_order_relaxed);
			// the store did not change, so the next block must not skip its scan for an unchanged generation
			m_scannedGeneration.store(~uint64_t(0), std::memory_order_relaxed);
		}
	}

	bool GmFormatProcessor::underHostAutomation(const pluginLib::Parameter& _p) const
	{
		const auto idx = static_cast<size_t>(_p.getParameterIndex());
		if(!m_lastHostWriteMs || idx >= m_hostParameters.size() || m_hostParameters[idx].parameter != &_p)
			return false;
		if(nowMs() - m_lastHostWriteMs[idx].load(std::memory_order_relaxed) < g_hostAutomationWindowMs)
			return true;
		// a host write the per-block budget has not applied yet: the host is driving this parameter too
		return m_store && !sameValue(m_store->get_value(static_cast<pulp::state::ParamID>(m_hostParameters[idx].id)),
			m_exchanged[idx].load(std::memory_order_relaxed));
	}

	void GmFormatProcessor::publishParameter(const pluginLib::Parameter& _p)
	{
		const auto idx = static_cast<size_t>(_p.getParameterIndex());
		if(!m_store || idx >= m_hostParameters.size() || m_hostParameters[idx].parameter != &_p)
			return;
		const auto id = static_cast<pulp::state::ParamID>(m_hostParameters[idx].id);
		const auto value = static_cast<float>(_p.getUnnormalizedValue());
		m_exchanged[idx].store(value, std::memory_order_relaxed);
		// a host write comes back here as the original framework's setValueNotifyingHost did; it is already in the store
		if(sameValue(m_store->get_value(id), value))
			return;
		m_store->set_value(id, value);
		m_pluginChangesPublished.fetch_add(1, std::memory_order_relaxed);
	}

	namespace
	{
		// Off by default: under a sustained flood of host changes (thousands of parameters automated every block) the
		// budget's slow, rotating refresh derailed one product's emulated firmware more often than sending every change
		// at once, which is what 0.1.14 did and what the stock plug-ins do. It stays for tests and for a later attempt
		std::atomic<bool> g_hostWriteBudgetEnabled{false};
	}

	void gmSetHostWriteBudgetEnabled(const bool _enabled)
	{
		g_hostWriteBudgetEnabled.store(_enabled, std::memory_order_relaxed);
	}

	bool gmHostWriteBudgetEnabled()
	{
		return g_hostWriteBudgetEnabled.load(std::memory_order_relaxed);
	}

	size_t gmHostWriteBudgetAt(const double _perSecond, const uint32_t _numSamples, const double _sampleRate)
	{
		const auto byTime = _sampleRate > 0.0 ? static_cast<size_t>(_perSecond * static_cast<double>(_numSamples) / _sampleRate) : 0;
		return std::max<size_t>(1, byTime);
	}

	bool GmFormatProcessor::takeBudgetCredit(const double _n, const bool _clamp)
	{
		auto c = m_budgetCredit.load(std::memory_order_relaxed);
		do
		{
			if(!_clamp && c < _n)
				return false;
		}
		while(!m_budgetCredit.compare_exchange_weak(c, std::max(0.0, c - _n), std::memory_order_relaxed));
		return true;
	}

	size_t GmFormatProcessor::hostWriteBudget(const uint32_t _numSamples) const
	{
		if(m_info.hostWritesPerSecond > 0.0)
			return std::max<size_t>(1, static_cast<size_t>(m_budgetCredit.load(std::memory_order_relaxed)));
		return gmHostWriteBudget(_numSamples, m_sampleRate);
	}

	size_t gmHostWriteBudget(const uint32_t _numSamples, const double _sampleRate)
	{
		if(!gmHostWriteBudgetEnabled())
			return std::numeric_limits<size_t>::max() / 2;
		const auto byTime = _sampleRate > 0.0 ? static_cast<size_t>(g_hostWritesPerSecond * static_cast<double>(_numSamples) / _sampleRate) : 0;
		return std::max(g_minHostWritesPerBlock, byTime);
	}

	void GmFormatProcessor::applyHostWrites(const uint32_t _numSamples)
	{
		if(!m_store || m_readers.size() != m_hostParameters.size())
			return;

		// writes applied outside a block since the last one reach the device with this block: they use its budget
		const auto pending = m_writesSinceBlock.exchange(0, std::memory_order_relaxed);

		// A product's own rate accrues as credit block by block, so a rate below one change a block (a validator's 32-sample
		// blocks) is kept on average instead of being rounded up to one; the credit holds at most a few changes
		if(m_info.hostWritesPerSecond > 0.0 && m_sampleRate > 0.0)
		{
			const auto cap = std::max(2.0, m_info.hostWritesPerSecond * 0.02);
			const auto add = m_info.hostWritesPerSecond * static_cast<double>(_numSamples) / m_sampleRate;
			auto c = m_budgetCredit.load(std::memory_order_relaxed);
			while(!m_budgetCredit.compare_exchange_weak(c, std::min(c + add, cap), std::memory_order_relaxed)) {}
		}

		// Every store writer advances the generation before it stores its value, so values read while the generation held
		// still, with no writer in flight before and after, are the whole truth: until the generation moves there is
		// nothing new to apply, and a block does not read thousands of parameters to find that out.
		const auto generation = m_store->state_generation();
		const bool stableBefore = m_store->state_snapshot_is_current(generation);
		if(stableBefore && m_scannedGeneration.load(std::memory_order_relaxed) == generation)
			return;

		// At most a budget of parameter changes go to the device per block; the rest wait for the next block, each
		// with its newest value. A host that changes thousands of parameters per block (every parameter at once) made
		// the emulated device's firmware jump outside its program memory and crash the host. The scan starts where
		// the previous block's budget ran out, so no parameter waits more than a few blocks
		m_hostWriteScans.fetch_add(1, std::memory_order_relaxed);
		const auto count = m_hostParameters.size();
		// A restored state (a preset, a session) is applied at once: it is one burst of what the host saved, not a sustained
		// stream, and the device must hold it the block after it is loaded
		const auto restoreRevision = m_store->state_restore_revision();
		const bool restored = restoreRevision != m_seenRestoreRevision;
		m_seenRestoreRevision = restoreRevision;
		const bool paced = m_info.hostWritesPerSecond > 0.0 && m_sampleRate > 0.0 && !restored;
		const size_t granted = restored ? std::numeric_limits<size_t>::max() / 2
			: paced ? static_cast<size_t>(m_budgetCredit.load(std::memory_order_relaxed)) : hostWriteBudget(_numSamples);
		// a paced product's writes outside a block took their credit when they were applied: they are not deducted again
		auto budget = paced ? granted : granted > pending ? granted - pending : 0;
		const auto budgetAtStart = budget;
		size_t scanned = 0;
		for(; scanned < count; ++scanned)
		{
			const auto i = (m_hostWriteCursor + scanned) % count;
			const auto& hp = m_hostParameters[i];
			const auto value = m_readers[i].get();
			if(sameValue(value, m_exchanged[i].load(std::memory_order_relaxed)))
				continue;
			if(budget == 0)
				break;
			--budget;
			m_exchanged[i].store(value, std::memory_order_relaxed);
			m_lastHostWriteMs[i].store(nowMs(), std::memory_order_relaxed);
			// the original framework's AU wrapper: the host's value, normalised, through AudioProcessorParameter::setValue
			hp.parameter->setValue(toNormalised(hp, std::round(value)));
			m_hostWritesApplied.fetch_add(1, std::memory_order_relaxed);
		}
		if(count)
			m_hostWriteCursor = (m_hostWriteCursor + scanned) % count;
		if(paced)
			takeBudgetCredit(static_cast<double>(budgetAtStart - budget), true);

		// applying a value can make the plug-in publish one (the store follows the parameter), which moves the generation:
		// then the next block looks again, as before. A scan the budget cut short is not complete either: the
		// parameters it did not reach still hold values for the device, so the next block looks again
		const bool complete = scanned == count && stableBefore && m_store->state_snapshot_is_current(generation);
		m_scannedGeneration.store(complete ? generation : ~uint64_t(0), std::memory_order_relaxed);
	}

	void GmFormatProcessor::prepare(const pulp::format::PrepareContext& _context)
	{
		processor().setPlaybackConfig(_context.sample_rate, _context.max_buffer_size);
		processor().prepareToPlay(_context.sample_rate, _context.max_buffer_size);

		m_maxFrames = static_cast<uint32_t>(std::max(0, _context.max_buffer_size));
		m_sampleRate = _context.sample_rate;
		m_scratch.assign(totalOutputChannels() * m_maxFrames, 0.0f);
		m_midi.reserve(1024);
		m_inputPointers.reserve(16);
		m_outputPointers.reserve(16);
	}

	void GmFormatProcessor::release()
	{
		if(m_processor)
			m_processor->releaseResources();
	}

	GmBlockTransport gmBlockTransport(const pulp::format::ProcessContext& _context)
	{
		GmBlockTransport t;
		t.hasBpm = _context.has_transport(pulp::format::TransportField::Tempo) && _context.tempo_bpm > 0.0;
		t.bpm = t.hasBpm ? _context.tempo_bpm : 0.0;
		t.hasPpq = _context.has_transport(pulp::format::TransportField::BeatPosition);
		t.ppqPosition = t.hasPpq ? _context.position_beats : 0.0;
		t.isPlaying = _context.is_playing;
		// as the other frontend reads the host: the loop counts when the host names its range
		if(_context.has_transport(pulp::format::TransportField::LoopRange))
		{
			t.loop.active = _context.is_looping;
			t.loop.ppqStart = _context.loop_start_beats;
			t.loop.ppqEnd = _context.loop_end_beats;
		}
		t.nonRealtime = !_context.is_realtime();
		return t;
	}

	void GmFormatProcessor::processBuses(float* const* _outputs, const size_t _outputCount, const float* const* _inputs, const size_t _inputCount,
		const uint32_t _numSamples, pulp::midi::MidiBuffer& _midiIn, pulp::midi::MidiBuffer& _midiOut,
		const pulp::format::ProcessContext& _context)
	{
		applyHostWrites(_numSamples);

		m_midi.clear();
		collectHostMidi(_midiIn, m_midi);

		pluginLib::Processor::AudioBlock block;
		block.inputs = std::span<const float* const>(_inputs, _inputCount);
		block.outputs = std::span<float* const>(_outputs, _outputCount);
		block.numSamples = _numSamples;
		const auto transport = gmBlockTransport(_context);
		block.hasBpm = transport.hasBpm;
		block.bpm = transport.bpm;
		block.hasPpq = transport.hasPpq;
		block.ppqPosition = transport.ppqPosition;
		block.isPlaying = transport.isPlaying;
		block.loop = transport.loop;
		block.nonRealtime = transport.nonRealtime;

		if(_context.is_bypassed)
			m_processor->processAudioBypassed(block, m_midi);
		else
			m_processor->processAudio(block, m_midi);

		if(m_processor->consumeHostStateChanged())
			flag_state_dirty();

		for(const auto& e : m_midi)
		{
			if(!e.sysex.empty())
				(void)_midiOut.add_sysex_copy(e.sysex.data(), e.sysex.size(), static_cast<int32_t>(e.offset));
			else if(e.a != 0)
				(void)_midiOut.add(pulp::midi::MidiEvent{choc::midi::ShortMessage(e.a, e.b, e.c), static_cast<int32_t>(e.offset), 0.0});
		}
	}

	void GmFormatProcessor::process(pulp::audio::BufferView<float>& _output, const pulp::audio::BufferView<const float>& _input,
		pulp::midi::MidiBuffer& _midiIn, pulp::midi::MidiBuffer& _midiOut, const pulp::format::ProcessContext& _context)
	{
		const auto numSamples = static_cast<uint32_t>(_output.num_samples());
		if(numSamples > m_maxFrames)
			return;	// larger than prepared: the host broke its contract, render nothing

		// the main bus is the host's; the product's other output channels render into scratch
		m_outputPointers.clear();
		for(size_t c = 0; c < _output.num_channels(); ++c)
			m_outputPointers.push_back(_output.channel_ptr(c));
		size_t k = 0;
		while(m_outputPointers.size() < totalOutputChannels() && (k + 1) * numSamples <= m_scratch.size())
			m_outputPointers.push_back(m_scratch.data() + (k++) * numSamples);
		m_inputPointers.clear();
		for(size_t c = 0; c < _input.num_channels(); ++c)
			m_inputPointers.push_back(_input.channel_ptr(c));
		processBuses(m_outputPointers.data(), m_outputPointers.size(), m_inputPointers.data(), m_inputPointers.size(),
			numSamples, _midiIn, _midiOut, _context);
	}

	void GmFormatProcessor::process(pulp::format::ProcessBuffers& _audio, pulp::midi::MidiBuffer& _midiIn, pulp::midi::MidiBuffer& _midiOut,
		const pulp::format::ProcessContext& _context)
	{
		// every output bus in order, as the original build's processBlock sees one buffer of all bus channels;
		// an inactive bus still gets channels (the product writes them) but they go nowhere
		const auto& buses = m_processor->getBusesProperties();
		uint32_t numSamples = 0;
		if(auto* main = _audio.main_output())
			numSamples = static_cast<uint32_t>(main->num_samples());
		if(numSamples > m_maxFrames)
			return;	// larger than prepared: the host broke its contract, render nothing

		m_outputPointers.clear();
		for(size_t b = 0; b < buses.outputs.size(); ++b)
		{
			auto* bus = _audio.outputs.find_by_index(b);
			for(uint32_t c = 0; c < buses.outputs[b].channels; ++c)
			{
				if(bus && bus->active() && c < bus->buffer.num_channels())
					m_outputPointers.push_back(bus->buffer.channel_ptr(c));
				else
					m_outputPointers.push_back(nullptr);
			}
		}

		// channels the host did not give a buffer render into scratch the size of a block
		size_t missing = 0;
		for(const auto* p : m_outputPointers)
			missing += p == nullptr;
		if(missing)
		{
			if(m_scratch.size() < missing * numSamples)
				return;
			size_t k = 0;
			for(auto& p : m_outputPointers)
			{
				if(!p)
					p = m_scratch.data() + (k++) * numSamples;
			}
		}

		m_inputPointers.clear();
		if(const auto* in = _audio.main_input())
		{
			for(size_t c = 0; c < in->num_channels(); ++c)
				m_inputPointers.push_back(in->channel_ptr(c));
		}

		processBuses(m_outputPointers.data(), m_outputPointers.size(), m_inputPointers.data(), m_inputPointers.size(),
			numSamples, _midiIn, _midiOut, _context);
	}

	std::vector<uint8_t> GmFormatProcessor::serialize_plugin_state() const
	{
		std::vector<uint8_t> data;
		processor().getStateInformation(data);
		// a processor without bytes of its own leaves the adapter writing the whole store
		if(!plugin_state_carries_parameters() || data.empty())
			return data;
		std::vector<GmStateValue> values;
		for(const auto& p : m_store->all_params())
		{
			const float v = m_store->get_value(p.id);
			if(v != p.range.default_value)
				values.push_back({static_cast<uint32_t>(p.id), v});
		}
		return gmAppendStateValues(std::move(data), values);
	}

	bool GmFormatProcessor::deserialize_plugin_state(const std::span<const uint8_t> _data)
	{
		// The device loads the restored patch asynchronously; its values reach the store through the parameters'
		// value-changed events (publishParameter). The store is not overwritten here with the parameters' values of
		// before the restore: a host state restored with it (pulp-state) is applied to the parameters by the
		// store's Reconcile listener instead.
		const auto split = gmSplitStateValues(_data);
		processor().setStateInformation(_data.data(), static_cast<int>(split.processorBytes));
		if(split.hasValues && m_store)
			applyStateValues(split.values);
		return true;
	}

	void GmFormatProcessor::applyStateValues(const std::vector<GmStateValue>& _values)
	{
		std::unordered_map<uint32_t, float> listed;
		listed.reserve(_values.size());
		for(const auto& v : _values)
			listed[v.id] = v.value;
		std::unordered_map<uint32_t, float> defaults;
		for(const auto& p : m_store->all_params())
			defaults[static_cast<uint32_t>(p.id)] = p.range.default_value;

		// Every parameter takes its value, those the state does not list their default, through the store's own restore: the
		// way the full store was restored, which writes the values without notifying listeners and lets the main loop reconcile
		// them (the adapter's listener applies what differs from what it last exchanged with the device). Setting the values
		// one at a time notified at once, ahead of the device taking the processor's bytes.
		auto blob = m_store->serialize();
		const auto u32 = [&blob](const size_t _at) { return gmGetU32(blob.data() + _at); };
		const bool shaped = blob.size() >= 16 && std::memcmp(blob.data(), "PULP", 4) == 0 && blob.size() == 12 + static_cast<size_t>(u32(8)) * 8 + 4;
		if(shaped)
		{
			const size_t n = u32(8);
			for(size_t i = 0; i < n; ++i)
			{
				const size_t at = 12 + i * 8;
				const uint32_t id = u32(at);
				const auto it = listed.find(id);
				const auto def = defaults.find(id);
				const float target = it != listed.end() ? it->second : def != defaults.end() ? def->second : 0.0f;
				uint32_t bits;
				std::memcpy(&bits, &target, sizeof bits);
				for(int b = 0; b < 4; ++b)
					blob[at + 4 + b] = static_cast<uint8_t>(bits >> (8 * b));
			}
			const uint32_t crc = pulp::format::plugin_state_io::crc32(std::span<const uint8_t>(blob.data(), blob.size() - 4));
			for(int b = 0; b < 4; ++b)
				blob[blob.size() - 4 + b] = static_cast<uint8_t>(crc >> (8 * b));
			if(m_store->deserialize(blob))
				return;
		}
		// a store of another shape than this release writes: one value at a time
		for(const auto& p : m_store->all_params())
		{
			const auto it = listed.find(static_cast<uint32_t>(p.id));
			const float target = it != listed.end() ? it->second : p.range.default_value;
			if(m_store->get_value(p.id) != target)
				m_store->set_value(p.id, target);
		}
	}

	void GmFormatProcessor::publishWorkgroup(void* _workgroup) noexcept
	{
		// before the processor exists there is nothing to hand it to; a context that arrives then is published again by the host
		if(!m_processor)
			return;
		m_processor->getHostAudioWorkgroup().setHostWorkgroup(_workgroup, m_sampleRate, m_maxFrames);
	}

	double GmFormatProcessor::tailTimeSeconds() const
	{
		// An AU scanner can ask for the tail before initialization. The entry point already
		// supplies this fact for the descriptor, so do not boot the product just to answer it.
		if(m_info.facts && !m_processor)
		{
			const double seconds = m_info.facts->tailSeconds;
			return (seconds < 0.0 || !(seconds < 1.0e9)) ? std::numeric_limits<double>::infinity() : seconds;
		}
		const double seconds = processor().getTailLengthSeconds();
		return (seconds < 0.0 || !(seconds < 1.0e9)) ? std::numeric_limits<double>::infinity() : seconds;
	}

	int GmFormatProcessor::latency_samples() const
	{
		return static_cast<int>(processor().getLatencySamples());
	}

	size_t GmFormatProcessor::totalOutputChannels() const
	{
		size_t channels = 0;
		for(const auto& b : processor().getBusesProperties().outputs)
			channels += b.channels;
		return channels;
	}

	const GmFormatProcessor::HostParameter* GmFormatProcessor::findHostParameter(const uint32_t _id) const
	{
		for(const auto& p : m_hostParameters)
		{
			if(p.id == _id)
				return &p;
		}
		return nullptr;
	}
}
