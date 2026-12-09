// Native Nodal AU v2 instrument entry point. The class token is selected by
// the target so the native rollback and opt-in RmlUi candidate can share the
// same processor factory without exporting duplicate AU symbols.

#include <pulp/format/au_v2_instrument_entry.hpp>
#include <pulp/format/processor.hpp>
#include <pulp/format/au_v2_common.hpp>
#include <memory>

#include "nodal_host_surface.hpp"

namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
void configure_native_nodal_focus_origin(pulp::format::Processor&, bool (*)() noexcept);
std::unique_ptr<pulp::format::Processor> create_native_nodal_au_proof() {
  auto processor = create_native_nodal_proof();
  configure_native_nodal_focus_origin(*processor, &pulp::format::au::host_is_writing_param);
  return processor;
}

// Presents the source plug-in's AU parameter surface. The StateStore keeps
// source units; AU hosts see what the original presented: only the host
// surface in the parameter list, discrete parameters as zero-based indices
// with value strings, all others normalized to 0..1, and source text both
// ways. Editor parameters stay addressable by ID for older sessions.
//
// The SDK serves the value text (ParameterStringFromValue,
// ParameterValueFromString, ParameterValueStrings) in source units from the
// parameters' own text functions; this class converts between those units and
// the AU units hosts see, and reports the indexed unit the SDK does not.
class NodalHostSurfaceAU : public pulp::format::au::PulpAUInstrument {
 public:
  explicit NodalHostSurfaceAU(AudioComponentInstance ci) : PulpAUInstrument(ci) {}

  OSStatus GetParameterList(AudioUnitScope scope, AudioUnitParameterID* list,
                            UInt32& count) override {
    if (scope != kAudioUnitScope_Global) return PulpAUInstrument::GetParameterList(scope, list, count);
    count = static_cast<UInt32>(kNodalHostSurface.size());
    if (list)
      for (std::size_t i = 0; i < kNodalHostSurface.size(); ++i) list[i] = kNodalHostSurface[i].id;
    return noErr;
  }

  OSStatus GetParameterInfo(AudioUnitScope scope, AudioUnitParameterID id,
                            AudioUnitParameterInfo& info) override {
    const OSStatus status = PulpAUInstrument::GetParameterInfo(scope, id, info);
    const auto* spec = scope == kAudioUnitScope_Global ? nodal_host_parameter(id) : nullptr;
    if (status != noErr || !spec) return status;
    info.minValue = 0.0f;
    info.maxValue = nodal_host_au_maximum(*spec);
    info.defaultValue = nodal_host_to_au(*spec, static_cast<float>(spec->default_value));
    info.unit = spec->is_discrete ? kAudioUnitParameterUnit_Indexed : kAudioUnitParameterUnit_Generic;
    info.flags |= kAudioUnitParameterFlag_IsHighResolution |
                  kAudioUnitParameterFlag_CFNameRelease;
    if (!spec->is_discrete) info.flags |= kAudioUnitParameterFlag_CanRamp;
    return noErr;
  }

  OSStatus GetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element,
                        Float32& value) override {
    const OSStatus status = PulpAUInstrument::GetParameter(id, scope, element, value);
    if (status == noErr && scope == kAudioUnitScope_Global)
      if (const auto* spec = nodal_host_parameter(id)) value = nodal_host_to_au(*spec, value);
    return status;
  }

  OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element,
                        Float32 value, UInt32 offset) override {
    if (scope == kAudioUnitScope_Global)
      if (const auto* spec = nodal_host_parameter(id))
        value = static_cast<Float32>(nodal_host_from_au(*spec, value));
    return PulpAUInstrument::SetParameter(id, scope, element, value, offset);
  }

  OSStatus GetProperty(AudioUnitPropertyID property, AudioUnitScope scope, AudioUnitElement element,
                       void* data) override {
    // The SDK answers in source units; hosts ask in AU units.
    if (property == kAudioUnitProperty_ParameterStringFromValue && scope == kAudioUnitScope_Global && data) {
      auto* request = static_cast<AudioUnitParameterStringFromValue*>(data);
      const auto* spec = nodal_host_parameter(request->inParamID);
      if (spec && request->inValue) {
        const AudioUnitParameterValue source = static_cast<AudioUnitParameterValue>(
            nodal_host_from_au(*spec, *request->inValue));
        const AudioUnitParameterValue* host_value = request->inValue;
        request->inValue = &source;
        const OSStatus status = PulpAUInstrument::GetProperty(property, scope, element, data);
        request->inValue = host_value;
        return status;
      }
    }
    const OSStatus status = PulpAUInstrument::GetProperty(property, scope, element, data);
    if (property == kAudioUnitProperty_ParameterValueFromString && status == noErr && data) {
      auto* request = static_cast<AudioUnitParameterValueFromString*>(data);
      if (const auto* spec = nodal_host_parameter(request->inParamID))
        request->outValue = nodal_host_to_au(*spec, request->outValue);
    }
    return status;
  }
};
}  // namespace pulp_importer_native_nodal

#ifndef NODAL_AU_ENTRY_CLASS
#define NODAL_AU_ENTRY_CLASS NativeNodalProofAU
#endif

// PULP_AU_INSTRUMENT with the host-surface adapter as the base class. The
// extra macro level expands NODAL_AU_ENTRY_CLASS before the SDK pastes the
// factory symbol name from it.
#define NODAL_AU_INSTRUMENT(ClassName, factory_fn)                                  \
  PULP_REGISTER_PLUGIN(factory_fn)                                                  \
  class ClassName : public pulp_importer_native_nodal::NodalHostSurfaceAU {        \
   public:                                                                          \
    explicit ClassName(AudioComponentInstance ci) : NodalHostSurfaceAU(ci) {}       \
  };                                                                                \
  AUSDK_COMPONENT_ENTRY(ausdk::AUMusicDeviceFactory, ClassName)

NODAL_AU_INSTRUMENT(NODAL_AU_ENTRY_CLASS,
                    pulp_importer_native_nodal::create_native_nodal_au_proof)
