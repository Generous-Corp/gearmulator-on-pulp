#include <pulp/format/clap_entry.hpp>
#include <pulp/format/processor.hpp>
#include <memory>

namespace pulp_importer_native_nodal {
std::unique_ptr<pulp::format::Processor> create_native_nodal_proof();
}

PULP_CLAP_PLUGIN(pulp_importer_native_nodal::create_native_nodal_proof)
