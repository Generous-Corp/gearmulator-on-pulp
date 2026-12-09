#pragma once
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>

namespace pulp_importer_native_nodal {
// Matches TUS RmlComponent::dispatchFrameEvent. Dynamic listeners alone do not
// opt in: the source gates dispatch on the body's onframe attribute.
class NodalLuaFrameEvents final {
public:
  static bool listening(Rml::Context *context) {
    if (!context)
      return false;
    for (int i = 0; i < context->GetNumDocuments(); ++i) {
      auto *document = context->GetDocument(i);
      if (document && document->HasAttribute("onframe"))
        return true;
    }
    return false;
  }
  void reset() { last_time_ = 0; }
  void dispatch(Rml::Context *context, double time) {
    if (!context) {
      reset();
      return;
    }
    Rml::Dictionary parameters;
    bool prepared = false;
    for (int i = 0; i < context->GetNumDocuments(); ++i) {
      auto *document = context->GetDocument(i);
      if (!document || !document->HasAttribute("onframe"))
        continue;
      if (!prepared) {
        parameters["time"] = time;
        parameters["delta"] = last_time_ > 0 ? time - last_time_ : 0.0;
        last_time_ = time;
        prepared = true;
      }
      document->DispatchEvent("frame", parameters, false, false);
    }
    if (!prepared)
      reset();
  }

private:
  double last_time_ = 0;
};
} // namespace pulp_importer_native_nodal
