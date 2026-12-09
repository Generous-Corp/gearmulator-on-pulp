#pragma once

#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/StringUtilities.h>
#include <string>

namespace pulp_importer_native_nodal {

// Source: jucePluginEditorLib/focusedParameterTooltip.cpp. Coordinates are
// document coordinates; the skin/backend's document transform applies once.
class NodalRmlTooltip final {
 public:
  void attach(Rml::ElementDocument* document) {
    auto* label = document ? document->GetElementById("FocusedParameterTooltip") : nullptr;
    label_ = label ? label->GetObserverPtr() : Rml::ObserverPtr<Rml::Element>{};
    target_ = nullptr;
    value_.clear();
    if (!label_) return;
    label_->SetProperty(Rml::PropertyId::PointerEvents, Rml::Style::PointerEvents::None);
    label_->SetProperty(Rml::PropertyId::Position, Rml::Style::Position::Absolute);
    hide();
  }
  bool hide() {
    target_ = nullptr;
    pending_ = nullptr;
    pending_value_.clear();
    if (!label_ || label_->GetProperty(Rml::PropertyId::Visibility)->Get<Rml::Style::Visibility>() == Rml::Style::Visibility::Hidden)
      return false;
    label_->SetProperty(Rml::PropertyId::Visibility, Rml::Style::Visibility::Hidden);
    return true;
  }
  bool show(Rml::Element* target, std::string_view value) {
    if (!label_) return false;
    if (!target) return hide();
    if (!target->IsVisible(true)) {
      // A parameter change can arrive before the document applies the class
      // change that reveals the control (the Arp/LFO2 panel swap). Keep the
      // request and show it as soon as the control becomes visible.
      const bool was_visible = hide();
      pending_ = target->GetObserverPtr();
      pending_value_ = std::string(value);
      return was_visible;
    }
    const auto box = target->GetBox().GetSize();
    const auto left = target->GetAbsoluteLeft();
    const auto top = target->GetAbsoluteTop();
    const auto offset = label_->GetAttribute<float>("offsetY", 0);
    const auto height = label_->GetBox().GetSize().y;
    const auto document_height = label_->GetOwnerDocument()->GetClientHeight();
    if (label_->IsVisible() && target_ && target_.get() == target && value_ == value &&
        left_ == left && top_ == top && box_ == box && offset_ == offset &&
        height_ == height && document_height_ == document_height)
      return false;
    value_ = value;
    target_ = target->GetObserverPtr();
    left_ = left; top_ = top; box_ = box; offset_ = offset;
    height_ = height; document_height_ = document_height;
    const float width = static_cast<float>(Rml::ElementUtilities::GetStringWidth(label_.get(), value_)) + 8;
    const float x = left + box.x * .5f - width * .5f;
    float y = top + box.y + offset;
    if (y + height > document_height) y = document_height - height;
    label_->SetProperty(Rml::PropertyId::Left, Rml::Property(x, Rml::Unit::PX));
    label_->SetProperty(Rml::PropertyId::Top, Rml::Property(y, Rml::Unit::PX));
    label_->SetProperty(Rml::PropertyId::Width, Rml::Property(width, Rml::Unit::PX));
    label_->SetInnerRML(Rml::StringUtilities::EncodeRml(value_));
    label_->SetProperty(Rml::PropertyId::Visibility, Rml::Style::Visibility::Visible);
    return true;
  }
  // Retries a request whose control was not yet visible; true when it showed.
  bool retry_pending() {
    if (!pending_) return false;
    auto* target = pending_.get();
    if (!target->IsVisible(true)) return false;
    const std::string value = pending_value_;
    pending_ = nullptr;
    pending_value_.clear();
    return show(target, value);
  }
 private:
  Rml::ObserverPtr<Rml::Element> label_, target_, pending_;
  std::string pending_value_;
  std::string value_;
  Rml::Vector2f box_;
  float left_ = 0, top_ = 0, offset_ = 0, height_ = 0, document_height_ = 0;
};
} // namespace pulp_importer_native_nodal
