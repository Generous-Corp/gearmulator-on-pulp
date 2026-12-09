#pragma once

#include "rml_control_action.hpp"
#include "rml_api_compat.hpp"

#include <RmlUi/Core/ElementInstancer.h>
#include <RmlUi/Core/EventListener.h>

#include <charconv>
#include <functional>
#include <limits>
#include <string_view>

namespace pulp::rml {

// A source-compatible element shell. It deliberately preserves authored
// attributes and DOM identity while product-specific interaction semantics are
// supplied by the separate typed control bridge.
class CompatElement final : public Rml::Element, public Rml::EventListener {
public:
#if defined(PULP_RML_RUNTIME_GLOBAL_API)
  CompatElement(const Rml::String& tag,
#else
  CompatElement(Rml::CoreInstance& core, const Rml::String& tag,
#endif
                pulp_importer_rml::ControlActionCallback action = {},
                pulp_importer_rml::ControlValueReader reader = {},
                pulp_importer_rml::ButtonActionCallback button_action = {},
                pulp_importer_rml::TabActionCallback tab_action = {})
#if defined(PULP_RML_RUNTIME_GLOBAL_API)
      : Rml::Element(tag), action_(std::move(action)),
#else
      : Rml::Element(core, tag), action_(std::move(action)),
#endif
        reader_(std::move(reader)), button_action_(std::move(button_action)),
        tab_action_(std::move(tab_action)) {
    AddEventListener(Rml::EventId::Click, this);
  }
  ~CompatElement() override { RemoveEventListener(Rml::EventId::Click, this); }
  void OnChildAdd(Rml::Element* child) override {
    Rml::Element::OnChildAdd(child);
    if (GetTagName() == "button" && child && child->GetTagName() == "buttonhittest")
      hit_test_element_ = child;
  }
  void OnChildRemove(Rml::Element* child) override {
    Rml::Element::OnChildRemove(child);
    if (child == hit_test_element_) hit_test_element_ = nullptr;
  }
  bool IsPointWithinElement(Rml::Vector2f point) override {
    return hit_test_element_ ? hit_test_element_->IsPointWithinElement(point)
                             : Rml::Element::IsPointWithinElement(point);
  }
  void SyncControlValue() {
    if (!reader_ || GetTagName() != "button" || !HasAttribute("param") ||
        !HasAttribute("valueOn"))
      return;
    const auto value = reader_(GetAttribute<Rml::String>("param", ""));
    if (!value) {
      SetAttribute("value", "");
      SetPseudoClass("checked", false);
      return;
    }
    const auto on = GetAttribute<Rml::String>("valueOn", "1");
    SetAttribute("value", std::to_string(*value).c_str());
    int on_value = 0;
    if (parse_integer(on, on_value)) SetPseudoClass("checked", *value == on_value);
  }
  void ProcessEvent(Rml::Event& event) override {
    if (event == Rml::EventId::Click) {
      SetAttribute("data-last-event", "click");
      // This is a per-dispatch acknowledgement.  Clear it before every
      // event so a rejected declarative action cannot inherit an earlier
      // successful click.
      RemoveAttribute("data-action-accepted");
      // A number of Usual Suspects skins use a declarative
      // `data-event-click="partCurrent.Param_value = N"` attribute rather
      // than a product-specific native listener. RmlUi can evaluate the
      // expression through a bound data model; when a typed product callback
      // is installed, route the narrow assignment through that authoritative
      // seam instead. Keeping this parser deliberately small avoids turning
      // arbitrary skin text into an unbounded scripting surface.
      bool handled_declarative_assignment = false;
      if (action_ && HasAttribute("data-event-click")) {
        const auto expression = GetAttribute<Rml::String>("data-event-click", "");
        const auto equals = expression.find('=');
        if (equals != Rml::String::npos) {
          auto lhs = expression.substr(0, equals);
          auto rhs = expression.substr(equals + 1);
          const auto trim = [](Rml::String& text) {
            const auto first = text.find_first_not_of(" \t\r\n");
            const auto last = text.find_last_not_of(" \t\r\n");
            text = first == Rml::String::npos ? Rml::String{}
                                              : text.substr(first, last - first + 1);
          };
          trim(lhs);
          trim(rhs);
          const auto dot = lhs.find_last_of('.');
          const bool qualified = dot != Rml::String::npos;
          // A qualified assignment is only valid for the source's current
          // part model. Never silently retarget another part/object to the
          // host's current part. Bare parameter assignments are also used by
          // existing skins and are intentionally accepted.
          const bool valid_prefix = !qualified || lhs.substr(0, dot) == "partCurrent";
          if (valid_prefix && (!qualified || dot + 1 < lhs.size())) {
            auto parameter = qualified ? lhs.substr(dot + 1) : lhs;
            constexpr std::string_view suffix = "_value";
            if (parameter.size() > suffix.size() &&
                parameter.compare(parameter.size() - suffix.size(), suffix.size(), suffix.data(),
                                   suffix.size()) == 0)
              parameter.resize(parameter.size() - suffix.size());
            int requested = 0;
            const bool parsed = parse_integer(rhs, requested);
            if (parsed) {
              handled_declarative_assignment = true;
              const bool accepted = action_(
                  pulp_importer_rml::ControlAction{parameter, requested});
              if (accepted) SetAttribute("data-action-accepted", "1");
            }
          }
        }
      }
      // RmlUi's DataControllerEvent also observes data-event-click and would
      // invoke a bound setter a second time. The typed action above is the
      // authoritative product route for this narrow assignment form; stop
      // dispatch after recognizing it so one click produces one host write.
      if (handled_declarative_assignment) event.StopImmediatePropagation();
      if (GetTagName() == "combo") {
        const auto current = GetAttribute<Rml::String>("data-open", "0");
        SetAttribute("data-open", current == "1" ? "0" : "1");
      }
      if (HasAttribute("tabbutton")) {
        const auto page = GetAttribute<Rml::String>("tabbutton", "");
        const auto group = GetAttribute<Rml::String>("tabgroup", "");
        const bool accepted = tab_action_ && !group.empty() && !page.empty() &&
                              tab_action_(group, page);
        RemoveAttribute("data-tab-accepted");
        RemoveAttribute("data-tab-selected");
        if (accepted) {
          SetAttribute("data-tab-selected", page);
          SetAttribute("data-tab-accepted", "1");
        }
      }
      const bool tab_action_present = HasAttribute("tabbutton") && tab_action_;
      if (button_action_ && !tab_action_present && GetTagName() == "button" && HasAttribute("id")) {
        const auto id = GetAttribute<Rml::String>("id", "");
        // The marker is a per-click acknowledgement. Clear it before every
        // dispatch so a later rejected/unknown ID cannot retain stale
        // acceptance from an earlier click.
        RemoveAttribute("data-action-accepted");
        if (button_action_(id)) SetAttribute("data-action-accepted", "1");
      }
      // Usual Suspects buttons author these values in RCSS. Keep the HTML
      // attributes as a compatibility fallback for older skins. The
      // registered valueOff default is -1, which lets us distinguish a
      // button without toggle semantics from one whose CSS explicitly uses
      // zero as its off value.
      const auto css_on = GetProperty<int>("valueOn");
      const auto css_off = GetProperty<int>("valueOff");
      const bool css_toggle = GetTagName() == "button" &&
                              GetProperty<int>("isToggle") != 0 && css_off != -1;
      const bool attr_toggle = GetTagName() == "button" &&
                               HasAttribute("valueOn") && HasAttribute("valueOff");
      // The Usual Suspects source uses `param` + `valueOn` and relies on the
      // product's discrete parameter semantics; it does not author a
      // valueOff property in RML or RCSS. Treat that exact shape as a product
      // action and use zero as its explicit off value.
      const bool product_action = GetTagName() == "button" &&
                                  HasAttribute("param") && HasAttribute("valueOn") &&
                                  !HasAttribute("valueOff") && !css_toggle;
      if (css_toggle || attr_toggle || product_action) {
        const auto on = css_toggle
                            ? Rml::String(std::to_string(css_on).c_str())
                            : GetAttribute<Rml::String>("valueOn", "1");
        const auto off = css_toggle
                             ? Rml::String(std::to_string(css_off).c_str())
                             : GetAttribute<Rml::String>("valueOff", "0");
        const auto current = GetAttribute<Rml::String>("value", off);
        const bool checked = current != on;
        // Source-authored product actions are committed only after the host
        // has accepted the typed request and read back authoritative state.
        // A rejected/unknown/out-of-range action therefore cannot leave a
        // misleading checked pseudo-class behind.
        bool accepted = true;
        // Preserve the existing CSS/attribute toggle contract while also
        // accepting the source-authored `param` + `valueOn` shape.
        if (action_ && HasAttribute("param") &&
            (css_toggle || attr_toggle || product_action)) {
          const auto parameter = GetAttribute<Rml::String>("param", "");
          int requested = 0;
          // Nodal's source-authored `param` + `valueOn` buttons are
          // positive-only selectors: repeated clicks write valueOn again and
          // do not clear the selection. Only CSS or explicit valueOff
          // buttons have an off transition.
          const auto requested_text = product_action ? on : (checked ? on : off);
          if (!parse_integer(requested_text, requested)) {
            accepted = false;
          } else {
            accepted = action_(pulp_importer_rml::ControlAction{parameter, requested});
          }
        }
        if (accepted) {
          const bool next_checked = product_action || checked;
          SetAttribute("value", next_checked ? on : off);
          SetPseudoClass("checked", next_checked);
        }
      }
    }
  }

private:
  static bool parse_integer(const Rml::String& text, int& value) {
    if (text.empty()) return false;
    const char* first = text.data();
    const char* last = first + text.size();
    const auto result = std::from_chars(first, last, value);
    return result.ec == std::errc{} && result.ptr == last;
  }

  Rml::Element* hit_test_element_ = nullptr;
  pulp_importer_rml::ControlActionCallback action_;
  pulp_importer_rml::ControlValueReader reader_;
  pulp_importer_rml::ButtonActionCallback button_action_;
  pulp_importer_rml::TabActionCallback tab_action_;
};

// Keep the public instancer shape used by existing hosts, while allowing an
// opt-in product callback for source-authored controls.  The callback is
// copied into each element and is never global, so multiple plugin instances
// may use different native state safely.
class CompatInstancer final : public Rml::ElementInstancer {
public:
  explicit CompatInstancer(pulp_importer_rml::ControlActionCallback action = {},
                           pulp_importer_rml::ControlValueReader reader = {},
                           pulp_importer_rml::ButtonActionCallback button_action = {},
                           pulp_importer_rml::TabActionCallback tab_action = {})
      : action_(std::move(action)), reader_(std::move(reader)),
        button_action_(std::move(button_action)), tab_action_(std::move(tab_action)) {}

#if defined(PULP_RML_RUNTIME_GLOBAL_API)
  Rml::ElementPtr InstanceElement(Rml::Element*, const Rml::String& tag,
                                  const Rml::XMLAttributes&) override {
    return Rml::ElementPtr(new CompatElement(tag, action_, reader_, button_action_, tab_action_));
  }
#else
  Rml::ElementPtr InstanceElement(Rml::CoreInstance& instance, Rml::Element*,
                                  const Rml::String& tag, const Rml::XMLAttributes&) override {
    return Rml::ElementPtr(
        new CompatElement(instance, tag, action_, reader_, button_action_, tab_action_));
  }

#endif
  void ReleaseElement(
#if !defined(PULP_RML_RUNTIME_GLOBAL_API)
      Rml::CoreInstance&,
#endif
      Rml::Element* element) override {
    delete element;
  }

private:
  pulp_importer_rml::ControlActionCallback action_;
  pulp_importer_rml::ControlValueReader reader_;
  pulp_importer_rml::ButtonActionCallback button_action_;
  pulp_importer_rml::TabActionCallback tab_action_;
};

}  // namespace pulp::rml
