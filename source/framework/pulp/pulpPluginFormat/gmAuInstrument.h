#pragma once

// AU v2 instrument entry for a GmFormatProcessor product: the parameter surface in the AU units the
// original build presents (measured against the original). The store
// keeps source units; this class converts between them and AU units and reports the indexed unit
// of discrete parameters, which the SDK does not. Only the host surface is listed.
//
//   GM_AU_INSTRUMENT(MyProductAU, my_factory)                       // channels from the processor's buses
//   GM_AU_INSTRUMENT_SURFACE(MyProductAU, my_factory, kMySurface)   // channels as the original's AU reports them
// in exactly one source of the AU target. Without a surface the SDK derives the channel capabilities from the
// processor's descriptor (its input/output pairs, with the no-input rows when the input is optional); a
// GmAuChannelSurface replaces them with an original's measured capabilities and output layouts.

#include "gmFormatProcessor.h"
#include "gmAuParameterInfo.h"

#include <pulp/format/au_v2_adapter.hpp>
#include <pulp/format/au_v2_common.hpp>
#include <pulp/format/au_v2_instrument_entry.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <array>
#include <limits>
#include <type_traits>
#include <vector>

// The class-info key the processor's own state bytes go under. It is the originals' key, so an AU preset or a host session
// saved by either build loads in the other: a data-format name, never shown as text.
#define GM_CLASS_INFO_STATE_KEY CFSTR("jucePluginState")

namespace pulpPluginLib
{
	// An original AU's measured channel surface (auval): its explicit channel capabilities, and whether it
	// publishes the stereo layout family on every output element. Products without a measurement use none.
	struct GmAuChannelSurface
	{
		const AUChannelInfo* capabilities = nullptr;	// nullptr: the SDK's table from the processor's buses
		UInt32 capabilityCount = 0;
		bool stereoOutputLayouts = false;				// outputs stereo only, with the stereo layout family
		UInt32 stereoOutputElements = 0xffffffffu;		// of the output elements, how many from the first have that (default: all)
		UInt32 stereoInputElements = 0;					// of the input elements, how many from the first are stereo only with the layout family
		bool inputAllowsMono = false;					// the stereo input elements also take one channel (and list the Mono layout first)
	};

	// NodalRed2x, measured with auval: [0, 2] only, every output bus stereo, the
	// stereo layout family published on each output element.
	inline constexpr AUChannelInfo kGmNodalCapabilities[] = {{0, 2}};
	inline constexpr GmAuChannelSurface kGmNodalAuSurface{kGmNodalCapabilities, 1, true};

	// Xenia, measured (the stock 2.2.29 AU, in-process): [2, 2] only; the stereo input and the first output element are
	// stereo only with the stereo layout family; the second output element takes any channel count and publishes no layouts.
	inline constexpr AUChannelInfo kGmXeniaCapabilities[] = {{2, 2}};
	inline constexpr GmAuChannelSurface kGmXeniaAuSurface{kGmXeniaCapabilities, 1, true, 1, 1};

	// The host surface over an SDK AU base: PulpAUInstrument for an instrument, PulpAUEffect for an effect (GM_AU_EFFECT)
	template<class Base>
	class GmHostSurfaceAUT : public Base
	{
	public:
		explicit GmHostSurfaceAUT(AudioComponentInstance _ci, const GmAuChannelSurface& _surface = {})
			: Base(_ci), m_surface(_surface)
		{
			// No preset is present at the start, instrument or effect: the stock 2.2.29 AUs of Nodal, JE-8086, Vavra, Osirus,
			// OsTIrus and the effects report the present preset as number -1, "Untitled", until a host selects one
		}

		~GmHostSurfaceAUT() override
		{
			for(const auto& p : m_programs)
				CFRelease(p.presetName);
		}

		// The host's preset menu, as the original's AU presents it. A product with one program (the instruments; re-measured on
		// the stock 2.2.29 AUs of Nodal, JE-8086, Vavra, Osirus and OsTIrus with tools/pulp/effects/au_effect_probe): one
		// factory preset, number 0, "default", and no present preset until a host selects it ([-1] "Untitled" at the start);
		// selecting it changes nothing else (the patches live in the browser and the device banks). A product with programs (the
		// effects' factory memories) lists them, numbered from 0, and selecting one selects that program.
		OSStatus GetPresets(CFArrayRef* _outData) const override
		{
			if(!_outData)
				return noErr;
			// Every instrument using this AU class has the framework's single default
			// program. A scanner asking for its menu need not construct the processor.
			if constexpr(std::is_same_v<Base, pulp::format::au::PulpAUEffect>)
				loadPrograms();
			const auto count = m_programs.empty() ? 1 : m_programs.size();
			auto* presets = CFArrayCreateMutable(nullptr, static_cast<CFIndex>(count), nullptr);
			if(m_programs.empty())
				CFArrayAppendValue(presets, &m_defaultPreset);
			for(const auto& p : m_programs)
				CFArrayAppendValue(presets, &p);
			*_outData = presets;
			return noErr;
		}

		OSStatus NewFactoryPresetSet(const AUPreset& _preset) override
		{
			if constexpr(std::is_same_v<Base, pulp::format::au::PulpAUEffect>)
				loadPrograms();
			if(m_programs.empty())
			{
				if(_preset.presetNumber != m_defaultPreset.presetNumber)
					return kAudioUnitErr_InvalidPropertyValue;
				this->SetAFactoryPresetAsCurrent(m_defaultPreset);
				return noErr;
			}
			if(_preset.presetNumber < 0 || static_cast<size_t>(_preset.presetNumber) >= m_programs.size())
				return kAudioUnitErr_InvalidPropertyValue;
			if(auto* gm = gmProcessor())
				gm->getGmProcessor().setCurrentProgram(_preset.presetNumber);
			this->SetAFactoryPresetAsCurrent(m_programs[static_cast<size_t>(_preset.presetNumber)]);
			return noErr;
		}

		// Channels: the original's measured capabilities when the product has them, else the SDK's
		// (derived from the processor's buses). With stereo output layouts, a stream format with another
		// output channel count is refused.
		UInt32 SupportedNumChannels(const AUChannelInfo** _outInfo) override
		{
			if(!m_surface.capabilities)
				return Base::SupportedNumChannels(_outInfo);
			if(_outInfo)
				*_outInfo = m_surface.capabilities;
			return m_surface.capabilityCount;
		}

		bool ValidFormat(AudioUnitScope _scope, AudioUnitElement _element, const AudioStreamBasicDescription& _format) override
		{
			if(publishesStereoLayouts(_scope, _element) && _format.mChannelsPerFrame != 2
				&& !(_scope == kAudioUnitScope_Input && m_surface.inputAllowsMono && _format.mChannelsPerFrame == 1))
				return false;
			return Base::ValidFormat(_scope, _element, _format);
		}

		// Output channel layouts, when the original publishes the stereo family (Stereo, StereoHeadphones,
		// MatrixStereo, Binaural): writable, Stereo until a host picks another. Otherwise the SDK's.
		std::vector<AudioChannelLayoutTag> GetChannelLayoutTags(AudioUnitScope _scope, AudioUnitElement _element) override
		{
			if(!publishesStereoLayouts(_scope, _element))
				return Base::GetChannelLayoutTags(_scope, _element);
			std::vector<AudioChannelLayoutTag> tags;
			if(_scope == kAudioUnitScope_Input && m_surface.inputAllowsMono)
				tags.push_back(kAudioChannelLayoutTag_Mono);
			tags.insert(tags.end(), {kAudioChannelLayoutTag_Stereo, kAudioChannelLayoutTag_StereoHeadphones,
				kAudioChannelLayoutTag_MatrixStereo, kAudioChannelLayoutTag_Binaural});
			return tags;
		}

		UInt32 GetAudioChannelLayout(AudioUnitScope _scope, AudioUnitElement _element, AudioChannelLayout* _outLayout, bool& _outWritable) override
		{
			if(!publishesStereoLayouts(_scope, _element))
				return Base::GetAudioChannelLayout(_scope, _element, _outLayout, _outWritable);
			_outWritable = true;
			// a layout without channel descriptions: the 12 bytes up to them, as the original's AU reports it
			constexpr UInt32 layoutSize = static_cast<UInt32>(offsetof(AudioChannelLayout, mChannelDescriptions));
			if(_outLayout)
			{
				std::memset(_outLayout, 0, layoutSize);
				auto tag = layoutTag(_scope, _element);
				// the layout follows the stream format, as the original's AU does: a layout of another channel count
				// than the format (a host changed the format after choosing a layout) reads as the default one
				const UInt32 channels = Base::GetStreamFormat(_scope, _element).mChannelsPerFrame;
				if(_scope == kAudioUnitScope_Input && m_surface.inputAllowsMono && channels == 1)
					tag = kAudioChannelLayoutTag_Mono;
				else if(layoutChannels(tag) != channels && channels == 2)
					tag = kAudioChannelLayoutTag_Stereo;
				_outLayout->mChannelLayoutTag = tag;
			}
			return layoutSize;
		}

		OSStatus SetAudioChannelLayout(AudioUnitScope _scope, AudioUnitElement _element, const AudioChannelLayout* _layout) override
		{
			if(!publishesStereoLayouts(_scope, _element))
				return Base::SetAudioChannelLayout(_scope, _element, _layout);
			const auto tags = GetChannelLayoutTags(_scope, _element);
			if(!_layout || std::find(tags.begin(), tags.end(), _layout->mChannelLayoutTag) == tags.end())
				return kAudioUnitErr_FormatNotSupported;
			// a layout is for the channel count the element has now; the original's AU refuses any other
			if(layoutChannels(_layout->mChannelLayoutTag) != Base::GetStreamFormat(_scope, _element).mChannelsPerFrame)
				return kAudioUnitErr_InvalidPropertyValue;
			layoutTag(_scope, _element) = _layout->mChannelLayoutTag;
			return noErr;
		}

		OSStatus RemoveAudioChannelLayout(AudioUnitScope _scope, AudioUnitElement _element) override
		{
			if(!publishesStereoLayouts(_scope, _element))
				return Base::RemoveAudioChannelLayout(_scope, _element);
			layoutTag(_scope, _element) = kAudioChannelLayoutTag_Stereo;
			return noErr;
		}

		// State keys. The original's class info carries its processor's state as jucePluginState; ours writes the same
		// processor bytes under that key, and Pulp's compact blob (pulp-state-v2) holds the parameters only, because the
		// processor says its own bytes are the complete state (class_info_owns_plugin_state), so a preset saved by either
		// loads in the other and the class info is the size of the original's.
		// Restore: a class info of an earlier version has pulp-state, which carries the processor's bytes as well, and the
		// base restores all of it. Otherwise the base restores the parameters (pulp-state-v2, or the original's own keys),
		// then the processor's state comes from jucePluginState. Only the key name is shared with framework builds: no framework code
		// is involved.
		OSStatus SaveState(CFPropertyListRef* _outData) override
		{
			const OSStatus status = Base::SaveState(_outData);
			if(status != noErr || !_outData || !*_outData || CFGetTypeID(*_outData) != CFDictionaryGetTypeID())
				return status;
			auto* gm = gmProcessor();
			if(!gm)
				return status;
			const auto bytes = gm->serialize_plugin_state();
			CFMutableDictionaryRef dict = CFDictionaryCreateMutableCopy(nullptr, 0, static_cast<CFDictionaryRef>(*_outData));
			CFDataRef data = CFDataCreate(nullptr, bytes.data(), static_cast<CFIndex>(bytes.size()));
			CFDictionarySetValue(dict, GM_CLASS_INFO_STATE_KEY, data);
			CFRelease(data);
			CFRelease(*_outData);
			*_outData = dict;
			return noErr;
		}

		OSStatus RestoreState(CFPropertyListRef _plist) override
		{
			if(!_plist || CFGetTypeID(_plist) != CFDictionaryGetTypeID())
				return Base::RestoreState(_plist);
			const auto dict = static_cast<CFDictionaryRef>(_plist);
			if(CFDictionaryContainsKey(dict, CFSTR("pulp-state")))
				return Base::RestoreState(_plist);
			const auto legacy = CFDictionaryGetValue(dict, GM_CLASS_INFO_STATE_KEY);
			const bool hasCompact = CFDictionaryContainsKey(dict, CFSTR("pulp-state-v2"));
			const bool hasProcessorBytes = legacy && CFGetTypeID(legacy) == CFDataGetTypeID();
			if(!hasCompact && !hasProcessorBytes)
			{
				std::fprintf(stderr, "AU class info has neither pulp-state, pulp-state-v2 nor the processor state key; nothing restored\n");
				return kAudioUnitErr_InvalidPropertyValue;
			}
			// the class info's own keys (parameter data, name) as the base restores them, then the
			// processor's state from the original's key. The processor serializes its own state
			// access, as it does when a framework host sets state while rendering.
			const OSStatus status = Base::RestoreState(_plist);
			if(status != noErr || !hasProcessorBytes)
				return status;
			auto* gm = gmProcessor();
			if(!gm)
				return kAudioUnitErr_Uninitialized;
			const auto data = static_cast<CFDataRef>(legacy);
			const std::span<const uint8_t> bytes(CFDataGetBytePtr(data), static_cast<size_t>(CFDataGetLength(data)));
			return gm->deserialize_plugin_state(bytes) ? noErr : kAudioUnitErr_InvalidPropertyValue;
		}

		// An effect's tail in seconds, as the original reports it (a stock AU gives the processor's tail length at any rate:
		// CandyVerb 100 s, DigiSpace 10 s, the OL-3S and Triplex-330s infinite). The SDK converts the descriptor's tail in
		// samples with the unit's current rate, which the descriptor cannot know, so an effect answers from its processor.
		Float64 GetTailTime() override
		{
			if constexpr(std::is_same_v<Base, pulp::format::au::PulpAUEffect>)
			{
				if(auto* gm = gmProcessor())
					return gm->tailTimeSeconds();
			}
			return Base::GetTailTime();
		}

		OSStatus GetParameterList(AudioUnitScope _scope, AudioUnitParameterID* _list, UInt32& _count) override
		{
			if(_scope != kAudioUnitScope_Global)
				return Base::GetParameterList(_scope, _list, _count);
			// the original's AU lists its parameters by ascending id, not in registration order (measured)
			const auto& ids = gmHostSurfaceIdsInAuOrder();
			_count = static_cast<UInt32>(ids.size());
			if(_list)
			{
				for(size_t i = 0; i < ids.size(); ++i)
					_list[i] = ids[i];
			}
			return noErr;
		}

		OSStatus GetParameterInfo(AudioUnitScope _scope, AudioUnitParameterID _id, AudioUnitParameterInfo& _info) override
		{
			const OSStatus status = Base::GetParameterInfo(_scope, _id, _info);
			const auto* p = _scope == kAudioUnitScope_Global ? gmHostSurfaceParameter(_id) : nullptr;
			if(status != noErr || !p)
				return status;
			_info.minValue = 0.0f;
			_info.maxValue = auMaximum(*p);
			_info.defaultValue = sourceToAu(*p, static_cast<float>(p->defaultValue));
			pulpPluginLib::gmApplyAuParameterTraits(_info, {p->discrete, p->boolean, p->meta});
			return noErr;
		}

		OSStatus GetParameter(AudioUnitParameterID _id, AudioUnitScope _scope, AudioUnitElement _element, Float32& _value) override
		{
			const OSStatus status = Base::GetParameter(_id, _scope, _element, _value);
			if(status == noErr && _scope == kAudioUnitScope_Global)
			{
				if(const auto* p = gmHostSurfaceParameter(_id))
					_value = sourceToAu(*p, _value);
			}
			return status;
		}

		OSStatus SetParameter(AudioUnitParameterID _id, AudioUnitScope _scope, AudioUnitElement _element, Float32 _value, UInt32 _offset) override
		{
			if(_scope == kAudioUnitScope_Global)
			{
				if(const auto* p = gmHostSurfaceParameter(_id))
					_value = auToSource(*p, _value);
			}
			return Base::SetParameter(_id, _scope, _element, _value, _offset);
		}

		// value strings belong to discrete parameters only, as the originals publish them: a stepped continuous parameter
		// (declared Integer so the store snaps it to its step) lists none
		OSStatus GetParameterValueStrings(AudioUnitScope _scope, AudioUnitParameterID _id, CFArrayRef* _strings) override
		{
			if(_scope == kAudioUnitScope_Global)
			{
				if(const auto* p = gmHostSurfaceParameter(_id); p && !p->discrete)
					return kAudioUnitErr_InvalidProperty;
			}
			return Base::GetParameterValueStrings(_scope, _id, _strings);
		}

		OSStatus GetProperty(AudioUnitPropertyID _property, AudioUnitScope _scope, AudioUnitElement _element, void* _data) override
		{
			// the SDK answers in source units; hosts ask in AU units
			if(_property == kAudioUnitProperty_ParameterStringFromValue && _scope == kAudioUnitScope_Global && _data)
			{
				auto* request = static_cast<AudioUnitParameterStringFromValue*>(_data);
				const auto* p = gmHostSurfaceParameter(request->inParamID);
				if(p && request->inValue)
				{
					// the text comes from this instance's parameter, at the position the host asks about (not rounded to a source unit)
					std::string text;
					auto* gm = gmProcessor();
					if(gm && gm->auValueText(request->inParamID, *request->inValue, text))
					{
						if(const auto cf = CFStringCreateWithCString(kCFAllocatorDefault, text.c_str(), kCFStringEncodingUTF8))
						{
							request->outString = cf;	// the host releases it
							return noErr;
						}
					}
					const AudioUnitParameterValue source = auToSource(*p, *request->inValue);
					const AudioUnitParameterValue* hostValue = request->inValue;
					request->inValue = &source;
					const OSStatus status = Base::GetProperty(_property, _scope, _element, _data);
					request->inValue = hostValue;
					return status;
				}
			}
			const OSStatus status = Base::GetProperty(_property, _scope, _element, _data);
			if(_property == kAudioUnitProperty_ParameterValueFromString && status == noErr && _data)
			{
				auto* request = static_cast<AudioUnitParameterValueFromString*>(_data);
				if(const auto* p = gmHostSurfaceParameter(request->inParamID))
					request->outValue = sourceToAu(*p, request->outValue);
			}
			return status;
		}

	private:
		// the product's programs as presets, once: its program names, which never depend on firmware being present
		void loadPrograms() const
		{
			if(m_programsLoaded)
				return;
			auto* self = const_cast<GmHostSurfaceAUT*>(this);
			auto* gm = self->gmProcessor();
			if(!gm)
				return;
			self->m_programsLoaded = true;
			auto& processor = gm->getGmProcessor();
			const int count = processor.getNumPrograms();
			if(count <= 1)
				return;
			for(int i = 0; i < count; ++i)
			{
				const std::string name = processor.getProgramName(i);
				self->m_programs.push_back(AUPreset{i, CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingUTF8)});
			}
		}

		// the processor this instance hosts, through the editor-context property the SDK publishes
		GmFormatProcessor* gmProcessor()
		{
			pulp::format::au::PulpEditorContext ctx{};
			if(Base::GetProperty(pulp::format::au::kPulpEditorContextProperty, kAudioUnitScope_Global, 0, &ctx) != noErr)
				return nullptr;
			return dynamic_cast<GmFormatProcessor*>(ctx.processor);
		}

		// whether this element is stereo only and publishes the stereo layout family, as the surface says
		bool publishesStereoLayouts(const AudioUnitScope _scope, const AudioUnitElement _element) const
		{
			if(_scope == kAudioUnitScope_Output)
				return m_surface.stereoOutputLayouts && _element < m_surface.stereoOutputElements && _element < m_outputLayoutTags.size();
			if(_scope == kAudioUnitScope_Input)
				return _element < m_surface.stereoInputElements && _element < m_inputLayoutTags.size();
			return false;
		}

		// the channel count a layout tag carries (the low 16 bits of the tags this surface lists)
		static UInt32 layoutChannels(const AudioChannelLayoutTag _tag)
		{
			return _tag & 0xffffu;
		}

		AudioChannelLayoutTag& layoutTag(const AudioUnitScope _scope, const AudioUnitElement _element)
		{
			return _scope == kAudioUnitScope_Output ? m_outputLayoutTags[_element] : m_inputLayoutTags[_element];
		}

		const GmAuChannelSurface m_surface;
		// the original's single program, as the host's preset menu shows it
		const AUPreset m_defaultPreset{0, CFSTR("default")};
		bool m_programsLoaded = false;
		std::vector<AUPreset> m_programs;
		std::array<AudioChannelLayoutTag, 2> m_outputLayoutTags{kAudioChannelLayoutTag_Stereo, kAudioChannelLayoutTag_Stereo};
		std::array<AudioChannelLayoutTag, 1> m_inputLayoutTags{kAudioChannelLayoutTag_Stereo};
	};

	// The effects' channel capabilities as the originals report them (measured, auval-style, on the CandyVerb AU): mono in
	// and stereo in, both with the stereo output, mono first.
	inline constexpr AUChannelInfo kGmEffectCapabilities[] = {{1, 2}, {2, 2}};
	inline constexpr GmAuChannelSurface kGmEffectAuSurface{kGmEffectCapabilities, 2, false};

	// The FX forms of the synths (XeniaFX and the others), measured on the stock 2.2.29 AUs: mono in and stereo in, both
	// with the stereo output; the stereo input and the one output element are stereo only with the stereo layout family.
	inline constexpr GmAuChannelSurface kGmSynthFxAuSurface{kGmEffectCapabilities, 2, true, 1, 1, true};

	using GmHostSurfaceAU = GmHostSurfaceAUT<pulp::format::au::PulpAUInstrument>;
	using GmHostSurfaceEffectAU = GmHostSurfaceAUT<pulp::format::au::PulpAUEffect>;
}

// PULP_AU_INSTRUMENT with the host-surface class as the base. The extra macro level expands the
// class name before the SDK pastes the factory symbol from it.
#define GM_AU_INSTRUMENT_SURFACE(ClassName, factory_fn, surface)                       \
	PULP_REGISTER_PLUGIN(factory_fn)                                                     \
	class ClassName : public pulpPluginLib::GmHostSurfaceAU                              \
	{                                                                                    \
	public:                                                                              \
		explicit ClassName(AudioComponentInstance _ci) : pulpPluginLib::GmHostSurfaceAU(_ci, surface) {} \
	};                                                                                   \
	AUSDK_COMPONENT_ENTRY(ausdk::AUMusicDeviceFactory, ClassName)

#define GM_AU_INSTRUMENT(ClassName, factory_fn) \
	GM_AU_INSTRUMENT_SURFACE(ClassName, factory_fn, pulpPluginLib::GmAuChannelSurface{})

// An effect: the same host surface over PulpAUEffect, registered through the MIDI-effect factory (aumf, MusicEffect: the
// stock effects take MIDI), which the bundle's component type must match.
#define GM_AU_EFFECT_SURFACE(ClassName, factory_fn, surface)                           \
	PULP_REGISTER_PLUGIN(factory_fn)                                                     \
	class ClassName : public pulpPluginLib::GmHostSurfaceEffectAU                        \
	{                                                                                    \
	public:                                                                              \
		explicit ClassName(AudioComponentInstance _ci) : pulpPluginLib::GmHostSurfaceEffectAU(_ci, surface) {} \
	};                                                                                   \
	AUSDK_COMPONENT_ENTRY(ausdk::AUMIDIEffectFactory, ClassName)

#define GM_AU_EFFECT(ClassName, factory_fn) \
	GM_AU_EFFECT_SURFACE(ClassName, factory_fn, pulpPluginLib::kGmEffectAuSurface)
