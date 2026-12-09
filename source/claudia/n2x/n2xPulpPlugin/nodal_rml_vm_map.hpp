#pragma once

#include "nodal_vm_map.hpp"
#include "nodal_rml_knob.hpp"
#include <RmlUi/Core/ElementDocument.h>

namespace pulp_importer_native_nodal {

// One pair lookup per element/document lifetime. ObserverPtr prevents a skin
// script deleting the peer from leaving a dangling element pointer.
class NodalRmlVmKnob final {
 public:
  void bind(Rml::Element& element) {
    if (initialized_ || !element.GetOwnerDocument()) return;
    initialized_ = true;
    const auto parameter = nodal_knob_binding(element);
    base_ = nodal_vm_base(parameter);
    if (base_.empty()) return;
    sensitivity_ = parameter.ends_with("Sens");
    sensitivity_name_ = base_ + "Sens";
    const auto peer_name = sensitivity_ ? base_ : base_ + "Sens";
    auto* peer = element.GetOwnerDocument()->QuerySelector("knob[param='" + peer_name + "']");
    if (!peer) { base_.clear(); return; }
    peer_ = peer->GetObserverPtr();
    if (sensitivity_) element.SetAttribute("speedScaleShift", 1.0f);
  }

  bool paired() const { return !base_.empty() && peer_; }
  bool sensitivity() const { return paired() && sensitivity_; }
  bool enabled(const NodalRmlHostAccess& access) const {
    return !paired() || sensitivity_ == access.rml_vm_map_mode();
  }

  void update(Rml::Element& element, const NodalRmlHostAccess& access) {
    bind(element);
    if (!paired()) return;
    const auto pointer_events = enabled(access) ? Rml::Style::PointerEvents::Auto
                                               : Rml::Style::PointerEvents::None;
    if (element.GetProperty<Rml::Style::PointerEvents>("pointer-events") != pointer_events)
      element.SetProperty(Rml::PropertyId::PointerEvents, Rml::Property(pointer_events));
    if (!sensitivity_) return;
    const auto base_value = access.rml_read_parameter(base_);
    const auto offset = access.rml_read_parameter(sensitivity_name_);
    if (!offset || !base_value) return;
    const auto minimum = peer_->GetAttribute<int>("min", nodal_knob_min(base_));
    const auto maximum = peer_->GetAttribute<int>("max", nodal_knob_max(base_));
    const auto value = maximum > minimum
                           ? std::clamp(*base_value + *offset, minimum, maximum) : minimum;
    set_integer(element, "min", minimum);
    set_integer(element, "max", maximum);
    set_integer(element, "default", *base_value);
    set_integer(element, "value", value);
    const float opacity = *offset != 0 ? 1.0f : 0.0f;
    if (element.GetProperty<float>("opacity") != opacity)
      element.SetProperty(Rml::PropertyId::Opacity, Rml::Property(opacity, Rml::Unit::NUMBER));
    // The paint backend does not composite opacity layers, so opacity 0 alone
    // leaves the sensitivity sprite (with its red marker) painted over the
    // base knob. Draw no sprite while the offset is zero; the element stays
    // interactive for VM Map editing, as in the source.
    if (*offset == 0) {
      if (element.HasAttribute("data-pulp-knob-frame")) {
        element.RemoveAttribute("data-pulp-knob-frame");
        element.SetProperty("decorator", "none");
      }
      return;
    }
    update_nodal_knob_sprite(element, value);
  }

  bool write(NodalRmlHostAccess& access, std::string_view parameter, int value) const {
    if (!enabled(access)) return false;
    return sensitivity() ? nodal_vm_write(access, base_, value)
                         : access.rml_write_parameter(parameter, value);
  }

 private:
  static void set_integer(Rml::Element& element, const char* attribute, int value) {
    if (!element.HasAttribute(attribute) || element.GetAttribute<int>(attribute, 0) != value)
      element.SetAttribute(attribute, value);
  }

  bool initialized_ = false;
  bool sensitivity_ = false;
  std::string base_;
  std::string sensitivity_name_;
  Rml::ObserverPtr<Rml::Element> peer_;
};

}  // namespace pulp_importer_native_nodal
