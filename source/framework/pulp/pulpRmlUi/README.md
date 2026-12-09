# Framework-free RmlUi/Lua runtime bootstrap

This is a deliberately small compatibility seam, independent of the Native
Nodal editor. CMake pins the MIT `dsp56300/RmlUi` fork at
`e5cedce766a111d0ce4abd38f32fcb56f293c326` and fetches Lua 5.4.7 from its
official release archive (SHA-256
`9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30`). It
provides Pulp-owned file, system, and render interfaces, loads an unchanged RML
document plus a linked RCSS file, runs the RmlUi Lua plugin, updates the
context, and records copied vertices, indices, translations, texture handles,
and scissor state in a deterministic private frame contract. It verifies
resource lifetime and render submission, not pixel rasterization or Skia/Dawn
integration. The file provider accepts the skin root plus explicitly
authorized shared roots; a logical path resolving in more than one root is
rejected unless the caller explicitly opts into the source-compatible ordered
disk/embedded precedence. `FrameRecorder` deliberately rejects advanced transforms, layers,
filters, and shaders with typed diagnostics instead of pretending to support
them.

```sh
cmake -S source/framework/pulp/pulpRmlUi -B build/rml-runtime -DCMAKE_BUILD_TYPE=Release
cmake --build build/rml-runtime --target pulp_rml_runtime_bootstrap
ctest --test-dir build/rml-runtime --output-on-failure
```

The executable runs two independent `Rml::CoreInstance` values concurrently,
then two contexts sharing one `CoreInstance` to match the Gearmulator editor
topology. Separate cores isolate Lua globals; shared-core contexts deliberately
observe the same Lua counter while retaining separate DOMs. Both cases are
removed and reopened to prove lifecycle behavior. The fixture
also shuts down one instance while the peer continues updating, rendering, and
reopening successfully.
The authored fixture contains no Gearmulator source, skin, asset, or ROM. The
fixture file provider enforces path containment and multi-root ambiguity guards.
This
proves lifecycle/isolation and the private render contract, not existing Usual
Suspects skin or Lua API compatibility. The Nodal package still requires its
ten custom element instancers, source-compatible bindings/actions, and a
complete authorized asset root before it can be used as an unchanged-skin
fixture. The fixture now dispatches click events through the source-compatible
element shells and verifies event markers; this proves DOM event plumbing only,
not host parameter writes.

The `pulp_rml_frame_recorder_contract` test is the deterministic receipt for
positive geometry/texture/scissor handling and typed negatives for stale
geometry, stale textures, unsupported transforms, teardown, and two independent
contexts. This target is private and default-off; it is not linked by any
shipping plugin target.

`rml_product_host_adapter.hpp` adds a private renderer-neutral publication seam
for an opt-in product host. A validated product snapshot is copied into the
direct `partCurrent` and PatchManager fields (`patchName`, `patchDatasource`,
`patchCategories`, `patchTags`, and `status`) through one complete replacement
callback. An explicit empty selection clears all PatchManager fields while
retaining the current part and parameter readback, matching the product's
`Info::setPatch(nullptr)` behavior. Setter and current-part rebind callbacks
require authoritative post-write snapshots and carry gesture phases. The seam
is tested in isolation and is not linked by shipping AU/CLAP targets; it does
not claim host, audio, ROM, unchanged-skin, or Lua product-action parity.

The opt-in `native_nodal_rml_host_probe` also accepts
`PULP_NODAL_RML_ROOT` and `PULP_NODAL_RML_ENTRY` for an operator-supplied
external skin tree. External mode never installs fixture models or Lua globals
into that document; it fails closed until shared asset roots, custom element
instancers, and authoritative product callbacks are registered. A successful
fixture probe remains a host-bridge check, not unchanged-skin proof.

## Operator-ROM host probe

The private Nodal host probe is run only with operator-supplied firmware. From
the importer checkout, set `PULP_NODAL_ROM` to the authorized 524,288-byte ROM
and run:

```sh
PULP_NODAL_ROM=/path/to/operator/nodal.rom \
  spike/hybrid/verify_compatibility.sh
```

The default command reports static/runtime compatibility and keeps the
external-skin result typed as `RML_COMPATIBILITY_EXTERNAL_UNVERIFIED`. A release
or product-parity gate must fail closed until that skin is proven by setting
`PULP_REQUIRE_EXTERNAL_SKIN=1`; an unverified external skin then exits 13.

The verifier reports `NODAL_RML_OPERATOR_PROBE_PASS` only after the native
processor owns the ROM, publishes the snapshot before document load, and
passes the probe's authoritative readback checks. It reports an explicit
unavailable status when the ROM is absent. ROM bytes must remain outside the
repository and release artifacts.
