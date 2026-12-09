#pragma once

// What the RmlUi view needs from the patch manager page, without depending on
// the patch database: a per-frame tick and the values the patch manager
// template binds (data-model "patchmanager"). The product supplies the page
// through NodalRmlHostAccess::rml_patch_manager_page(); hosts without one keep
// their legacy behaviour.

#include "nodal_menu_model.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace pulp_importer_native_nodal {

class NodalRmlPatchManagerPage {
 public:
  virtual ~NodalRmlPatchManagerPage() = default;
  // true when the tick changed the document, so that a frame is needed
  virtual bool tick(double now_seconds) = 0;
  // changes whenever a bound value changes
  virtual uint64_t model_generation() const = 0;
  // patchName, patchDatasource, patchCategories, patchTags, status; nullptr otherwise
  virtual const std::string* model_field(std::string_view name) const = 0;

  // A click the opt-in test probe wants delivered the way the host delivers
  // one (through the view's pointer handlers, so the input router sees it
  // too), in view coordinates. False when none is pending.
  // view coordinates; `context`: a right-click, delivered as the host's context press
  struct ProbeClick { float x = 0, y = 0; bool context = false; };
  virtual bool take_probe_click(ProbeClick&) { return false; }
  // a menu, colour picker or in-place editor of the page is open: pointer input belongs to the document
  virtual bool overlay_active() const { return false; }

  // Files dragged in from outside the editor (the host's drop target), at view coordinates: a drag
  // enters or moves, leaves, or drops. False: the page takes no file drags.
  enum class FileDrag { over, exit, drop };
  virtual bool file_drag(FileDrag, const std::vector<std::string>& /*files*/, int /*x*/, int /*y*/) { return false; }
  // A drag in the document whose pointer has left the editor, at view coordinates: when what it carries
  // can leave as files (patches), they are written and returned, once per drag, for the host's outbound
  // file drag. False otherwise.
  virtual bool drag_out(int /*x*/, int /*y*/, std::vector<std::string>& /*files*/, std::string& /*name*/) { return false; }
  // The Store button's menu at a point of the document (view coordinates), with the database's user banks.
  // False: the page has none, the editor's own Store menu applies.
  virtual bool open_store_menu(float /*x*/, float /*y*/) { return false; }
  // Open a menu of the editor at a point of the document (view coordinates),
  // styled and cascading like the page's own menus; `run` receives the entry
  // the user chooses. False when the page cannot present one.
  virtual bool open_menu(const NodalMenuModel&, float /*x*/, float /*y*/,
                         std::function<void(const NodalMenuAction&)> /*run*/) {
    return false;
  }
};

}  // namespace pulp_importer_native_nodal
