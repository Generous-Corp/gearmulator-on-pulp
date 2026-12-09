#include <pulp/format/processor.hpp>
#include <pulp/format/vst3_entry.hpp>

#include <memory>

namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
}

static const Steinberg::FUID NativeNodalRmlProofUID(
    0x50554C50, 0x4E4E5231, 0x00000001, 0x00000001);

PULP_VST3_PLUGIN(NativeNodalRmlProofUID, "Native Nodal RmlUi Proof",
                 Steinberg::Vst::PlugType::kInstrument, "Pulp Importer Proof",
                 "0.1.0", "https://github.com/Generous-Corp/pulp",
                 pulp_importer_native_nodal::create_native_nodal_proof)
