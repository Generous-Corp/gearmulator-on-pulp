# pulp_patchmanager_ui: P0 baseline patch manager UI

The browser UI of the Usual Suspects patch manager on Pulp's RmlUi (6.1), for
every product that uses gearmulator's patch database. It is the **P0 baseline**:
in P3 it is replaced file for file by gearmulator's own `patchmanagerUiRml` and
`juceRmlUi` tree/list elements compiled on their RmlUi fork (decision L1). Until
then it mirrors their class split and names, and implements
`usual-suspects-port/specs/patch-manager-behavior-spec.md` sections 3 to 7.

It is thin by rule: every state, search, count, sort, filter, activation,
prev/next and the per-part state come from the upstream patch database and
`pluginLib::patchManager::PatchManager` (built without framework through the fork's
patches/upstream). This module only renders and routes input.

| File | Upstream counterpart |
|---|---|
| `rml_tree.*` | `juceRmlUi/rmlTree`, `rmlTreeNode` (tree model) |
| `rml_elem_tree.*` | `juceRmlUi/rmlElemTree`, `rmlElemTreeNode` (DOM clones of the first `<treenode>`) |
| `rml_list.*` | `juceRmlUi/rmlList`, `rmlListEntry` (selection model) |
| `rml_elem_list.*` | `juceRmlUi/rmlElemList`, `rmlElemListEntry` (virtualised rows) |
| `tree.*`, `tree_node.*`, `group_tree_node.*`, `datasource_tree_node.*`, `tag_tree_node.*` | `patchmanagerUiRml/tree`, `treeNode`, `groupTreeNode`, `datasourceTreeNode`, `tagTreeNode` |
| `list_model.*` | `patchmanagerUiRml/listmodel`, `listitem` |
| `info.*`, `status.*`, `data_model.*` | `patchmanagerUiRml/info`, `status`, `patchmanagerDataModel` |
| `patchmanager_ui_rml.*` | `patchmanagerUiRml/patchmanagerUiRml` plus the UI half of `jucePluginEditorLib/patchmanager/patchmanager` (attach) |

Differences that follow from the platform, not from choice: the RmlUi elements
are the document's own (no custom element classes); controllers attach to them as
event listeners. Elements this module owns carry `data-pm="1"` so product glue
leaves them alone. Product specifics (group list, tag group names, activation)
come from the product's `PatchManager` subclass and `Config`, never from here.

At the P0 repo move this directory goes to gearmulator-pulp
`source/framework/pulp/pulpPatchManagerUi/`.

## Platform limits (P4)

The patch manager's `processPending()` runs on the host's main thread through
Pulp's plug-in main-thread dispatcher (`nodal_main_thread_driver.*`). That
dispatcher has a plug-in backend only on macOS. On Windows and Linux,
`processPending()` (database loading results, MIDI-bank program changes the
database could not serve directly) runs only while an editor is open and
ticking this UI. A Processor-level main-thread hook in the SDK, or a backend
for those platforms, closes this; it is tracked as a P4 item.
