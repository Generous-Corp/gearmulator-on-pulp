#pragma once
#include "nodal_test_hooks.hpp"
#include "nodal_rml_midi_menu.hpp"
#include "nodal_rml_page_combo.hpp"

#include <pulp/view/rmlui_backend.hpp>
#include "nodal_rml_knob.hpp"

#include <RmlUi/Core/ElementInstancer.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/PropertyDefinition.h>
#include <RmlUi/Core/StyleSheetSpecification.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <fstream>
#include <memory>
#include <limits>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "nodal_rml_host_access.hpp"
#include "nodal_rml_combo_text.hpp"
#include "nodal_rml_special_button.hpp"
#include "nodal_rml_vm_map.hpp"

namespace pulp_importer_native_nodal {

// The public Pulp backend deliberately keeps RmlUi headers out of its ABI. This
// adapter is the product-side implementation of that boundary for the upstream
// RmlUi build. It registers the source vocabulary before the document loads and
// owns every instancer until Backend::close() has called Rml::Shutdown().
class NodalRmlExtensionHost final : public pulp::view::rmlui::ExtensionHost {
 public:
  explicit NodalRmlExtensionHost(NodalRmlHostAccess& access) : access_(access) {}

  // The source `button_store` opens a host-owned menu.  RmlUi itself does not
  // know about Pulp's ContextMenu tree, so the product view supplies this
  // UI-thread callback before loading the document.  Returning false keeps a
  // missing menu fail-closed and leaves the source button unacknowledged.
  using StoreMenuPresenter = std::function<bool()>;
  void set_store_menu_presenter(StoreMenuPresenter presenter);
  bool popup_active() const { return *open_popups_ != 0; }

  // Pulp's Backend tears down the process-global RmlUi factory on close and
  // may later reopen the same view. The concrete host therefore resets its
  // non-owning registrations before each Backend::open() lifecycle.
  void reset_for_open() {
    registered_properties_.clear();
    registered_instancers_.clear();
    instancers_.clear();
  }

  pulp::view::rmlui::Status register_custom_property(
      pulp::view::rmlui::CustomPropertyRegistration registration) override {
    if (registration.name.empty() || registration.parser.empty() ||
        registration.default_value.empty())
      return pulp::view::rmlui::Status::rejected;
    if (registered_properties_.contains(registration.name))
      return pulp::view::rmlui::Status::ok;
    if (Rml::StyleSheetSpecification::GetProperty(registration.name.c_str()) != nullptr)
      return pulp::view::rmlui::Status::rejected;
    if (Rml::StyleSheetSpecification::GetParser(registration.parser.c_str()) == nullptr)
      return pulp::view::rmlui::Status::rejected;
    auto& definition = Rml::StyleSheetSpecification::RegisterProperty(
        registration.name.c_str(), registration.default_value.c_str(),
        registration.inherited);
    definition.AddParser(registration.parser.c_str());
    registered_properties_.insert(std::move(registration.name));
    return pulp::view::rmlui::Status::ok;
  }

  pulp::view::rmlui::Status register_element_instancer(
      pulp::view::rmlui::ElementInstancerRegistration registration) override {
    if (registration.name.empty() || registered_instancers_.contains(registration.name))
      return pulp::view::rmlui::Status::rejected;
    // RmlUi's factory returns the wildcard instancer for any unknown tag, so
    // GetElementInstancer() cannot distinguish a built-in exact registration
    // from the fallback.  Source skins intentionally replace that fallback
    // with the product-aware instancer; duplicate declarations are rejected by
    // registered_instancers_ above.
    auto instancer = std::make_unique<CompatInstancer>(access_, store_menu_presenter_, open_popups_);
    Rml::Factory::RegisterElementInstancer(registration.name.c_str(), instancer.get());
    registered_instancers_.insert(registration.name);
    instancers_.push_back(std::move(instancer));
    return pulp::view::rmlui::Status::ok;
  }

 private:
  class CompatElement final : public Rml::Element, public Rml::EventListener {
   public:
    CompatElement(const Rml::String& tag, NodalRmlHostAccess& access,
                  StoreMenuPresenter store_menu_presenter, std::shared_ptr<unsigned> open_popups)
        : Rml::Element(tag), access_(access),
          store_menu_presenter_(std::move(store_menu_presenter)),
          open_popups_(std::move(open_popups)) {
      AddEventListener(Rml::EventId::Click, this);
      if (tag == "knob") {
        AddEventListener(Rml::EventId::Mousedown, this);
        AddEventListener(Rml::EventId::Drag, this);
        AddEventListener(Rml::EventId::Mouseup, this);
        AddEventListener(Rml::EventId::Dragend, this);
        AddEventListener(Rml::EventId::Mousescroll, this);
        AddEventListener(Rml::EventId::Dblclick, this);
      }
    }
    ~CompatElement() override {
      RemoveEventListener(Rml::EventId::Click, this);
      if (GetTagName() == "knob") {
        RemoveEventListener(Rml::EventId::Mousedown, this);
        RemoveEventListener(Rml::EventId::Drag, this);
        RemoveEventListener(Rml::EventId::Mouseup, this);
        RemoveEventListener(Rml::EventId::Dragend, this);
        RemoveEventListener(Rml::EventId::Mousescroll, this);
        RemoveEventListener(Rml::EventId::Dblclick, this);
        // A page switch reopens the document mid-drag; the host must still
        // see the gesture close.
        end_knob_gesture();
      }
      close_combo_popup();
      if (combo_popup_) combo_popup_->RemoveEventListener(Rml::EventId::Click, this);
      // A page's combo goes with its page (a rebuilt row); its popup outlives it in
      // the window and is removed the next time a page combo opens one.
      if (combo_popup_ && page_options()) combo_popup_->SetAttribute("data-pulp-orphan", 1);
    }

    void OnUpdate() override {
      Rml::Element::OnUpdate();
      if (GetTagName() == "button") {
        const auto parameter = GetAttribute<Rml::String>("param", "");
        if (parameter.empty()) {
          if (const auto feedback = nodal_rml_special_button_feedback(access_, GetId())) {
            SetPseudoClass("checked", feedback->checked);
            if (feedback->opacity)
              SetProperty(Rml::PropertyId::Opacity,
                          Rml::Property(*feedback->opacity, Rml::Unit::NUMBER));
          }
          return;
        }
        if (const auto value = access_.rml_read_visual_parameter(parameter)) {
          // Match upstream ElemButton::onChangeValue/getValueOn. Radio
          // selectors author valueOn; ordinary toggles default to 1/0.
          // Feedback changes visuals only, never writes back to the DSP.
          const auto authored_on_text = GetAttribute<Rml::String>("valueOn", "");
          const auto authored_off_text = GetAttribute<Rml::String>("valueOff", "");
          const int authored_on = authored_on_text.empty() ? -1 : std::atoi(authored_on_text.c_str());
          const int authored_off = authored_off_text.empty() ? -1 : std::atoi(authored_off_text.c_str());
          const int value_on = authored_on == -1 && authored_off == -1 ? 1 : authored_on;
          SetAttribute("value", *value);
          SetPseudoClass("checked", *value == value_on);
        }
        return;
      }
      if (GetTagName() == "list") {
        if (!HasAttribute("data-pm")) materialize_browser_rows();
        return;
      }
      if (GetTagName() == "combo") {
        if (const auto direction = NodalRmlMidiMenu::direction(GetId())) {
          const auto state = access_.rml_midi_ports(*direction, false);
          const auto text = Rml::StringUtilities::EncodeRml(NodalRmlMidiMenu::display(state));
          for (int i = 0; i < GetNumChildren(); ++i) {
            auto* child = GetChild(i);
            if (child->GetTagName() == "combotext" && child->GetInnerRML() != text)
              child->SetInnerRML(text);
          }
          return;
        }
        const auto parameter = combo_binding();
        if (parameter.empty()) return;
        const auto value = access_.rml_read_parameter(parameter);
        if (!value) return;
        const auto text = nodal_rml_combo_text(parameter, *value);
        if (text.empty()) return;
        SetAttribute("value", *value);
        for (int i = 0; i < GetNumChildren(); ++i) {
          auto* child = GetChild(i);
          if (child->GetTagName() == "combotext")
            child->SetInnerRML(Rml::StringUtilities::EncodeRml(text));
        }
        return;
      }
      if (GetTagName() != "knob") return;
      // During a live drag the AU host write is authoritative for the input
      // path, while the model snapshot may still be one publication behind.
      // Do not overwrite the freshly rendered gesture frame with that stale
      // snapshot; the normal feedback path resumes on mouse-up.
      if (!active_gesture_parameter_.empty()) return;
      vm_knob_.update(*this, access_);
      if (vm_knob_.sensitivity()) return;
      const auto parameter = nodal_knob_binding(*this);
      if (parameter.empty()) return;
      if (const auto value = access_.rml_read_parameter(parameter)) {
        SetAttribute("value", static_cast<float>(*value));
        update_nodal_knob_sprite(*this, *value);
      }
    }

    void materialize_browser_rows() {
      const auto catalog = access_.rml_browser_catalog();
      if (catalog.generation == browser_generation_) return;
      Rml::Element* template_entry = nullptr;
      for (int i = 0; i < GetNumChildren(); ++i) {
        auto* child = GetChild(i);
        if (child->GetTagName() == "listentry" &&
            !child->GetAttribute<bool>("data-pulp-generated", false)) {
          template_entry = child;
          break;
        }
      }
      if (template_entry == nullptr) return;
      template_entry->SetAttribute("data-pulp-template", "1");
      template_entry->SetProperty(Rml::PropertyId::Display,
                                  Rml::Property(Rml::Style::Display::None));
      for (int i = GetNumChildren() - 1; i >= 0; --i) {
        auto* child = GetChild(i);
        if (child->GetAttribute<bool>("data-pulp-generated", false))
          RemoveChild(child);
      }
      for (const auto& row : catalog.rows) {
        auto entry = template_entry->Clone();
        entry->SetAttribute("data-pulp-generated", true);
        entry->SetAttribute("data-row", row.row);
        entry->SetAttribute("data-performance", row.performance);
        entry->SetAttribute("data-source", row.datasource);
        entry->SetAttribute("data-categories", row.categories);
        entry->SetAttribute("data-tags", row.tags);
        entry->RemoveProperty(Rml::PropertyId::Display);
        if (auto* name = entry->GetElementById("name"))
          name->SetInnerRML(Rml::StringUtilities::EncodeRml(row.name));
        AppendChild(std::move(entry));
      }
      browser_generation_ = catalog.generation;
    }

    void OnChildAdd(Rml::Element* child) override {
      Rml::Element::OnChildAdd(child);
      if (GetTagName() == "button" && child->GetTagName() == "buttonhittest")
        hit_test_element_ = child;
    }

    void OnChildRemove(Rml::Element* child) override {
      Rml::Element::OnChildRemove(child);
      if (child == hit_test_element_) hit_test_element_ = nullptr;
    }

    bool IsPointWithinElement(Rml::Vector2f point) override {
      if (hit_test_element_) return hit_test_element_->IsPointWithinElement(point);
      return Rml::Element::IsPointWithinElement(point);
    }

    void ProcessEvent(Rml::Event& event) override {
      // Elements the patch manager UI owns (pulp_patchmanager_ui marks them
      // data-pm) route their own input; the product glue stays out.
      if (HasAttribute("data-pm")) return;
      if (GetTagName() == "knob") {
        vm_knob_.bind(*this);
        if (!vm_knob_.enabled(access_)) return;
      }
      if (popup_open_ && event == Rml::EventId::Keydown &&
          event.GetParameter<int>("key_identifier", Rml::Input::KI_UNKNOWN) ==
              Rml::Input::KI_ESCAPE) {
        close_combo_popup();
        event.StopImmediatePropagation();
        return;
      }
      if (popup_open_ && (event == Rml::EventId::Click ||
                          event == Rml::EventId::Mousedown) &&
          event.GetCurrentElement() == combo_popup_parent_.get()) {
        auto* target = event.GetTargetElement();
        while (target && target != combo_popup_.get()) target = target->GetParentNode();
        // Match upstream Menu::ProcessEvent: dismiss on outside down and
        // allow that gesture to continue to its original target.
        if (!target && event == Rml::EventId::Mousedown) close_combo_popup();
        return;
      }
      if (event == Rml::EventId::Mousedown && GetTagName() == "knob") {
        drag_start_ = event.GetUnprojectedMouseScreenPos();
        drag_value_ = GetAttribute<float>("value", 0.0f);
        end_knob_gesture();
        active_gesture_parameter_ = nodal_knob_binding(*this);
        if (!active_gesture_parameter_.empty())
          access_.rml_begin_parameter_gesture(active_gesture_parameter_);
        return;
      }
      // RmlUi sends Mouseup to the element under the pointer, so a drag
      // released outside the knob only reaches it as Dragend (dispatched to
      // the drag element). Either one closes the gesture; the second is a
      // no-op.
      if ((event == Rml::EventId::Mouseup || event == Rml::EventId::Dragend) &&
          GetTagName() == "knob") {
        end_knob_gesture();
        return;
      }
      if (event == Rml::EventId::Drag && GetTagName() == "knob") {
        const auto parameter = nodal_knob_binding(*this);
        if (parameter.empty()) return;
        const auto point = event.GetUnprojectedMouseScreenPos();
        const auto min = GetAttribute<float>("min", static_cast<float>(nodal_knob_min(parameter)));
        const auto max = GetAttribute<float>("max", static_cast<float>(nodal_knob_max(parameter)));
        const auto range = max - min;
        if (range <= 0.0f) return;
        const auto speed = std::max(0.001f, GetAttribute<float>("speed", 150.0f));
        const auto modifier = knob_modifier(event);
        const auto value = std::clamp(
            drag_value_ + ((point.x - drag_start_.x) -
                           (point.y - drag_start_.y)) * range * modifier / speed,
            min, max);
        const auto integer_value = static_cast<int>(std::lround(value));
        if (vm_knob_.write(access_, parameter, integer_value)) {
          SetAttribute("value", value);
          // The routed AU write is intentionally independent of the model
          // publication clock. Update the visible sprite in the same input
          // turn so rapid drags do not wait for a later model-generation
          // tick (which made the RmlUi knob visibly lag the original AU).
          update_nodal_knob_sprite(*this, integer_value);
        }
        return;
      }
      if (event == Rml::EventId::Mousescroll && GetTagName() == "knob") {
        const auto parameter = nodal_knob_binding(*this);
        if (parameter.empty()) return;
        const auto min = GetAttribute<float>("min", static_cast<float>(nodal_knob_min(parameter)));
        const auto max = GetAttribute<float>("max", static_cast<float>(nodal_knob_max(parameter)));
        const auto range = max - min;
        if (range <= 0.0f) return;
        const auto wheel = event.GetParameter<float>("wheel_delta_y", 0.0f);
        if (wheel == 0.0f) return;
        const auto current = GetAttribute<float>("value", min);
        // Trackpad/two-finger wheel deltas arrive normalized by the view
        // bridge. The original framework control advances at this 16-unit scale;
        // 32 made the imported knob feel approximately half-speed.
        const auto step = range > 32.0f && !event.GetParameter<int>("ctrl_key", 0)
                              ? range * wheel / 16.0f
                              : (wheel > 0.0f ? 1.0f : -1.0f);
        const auto value = std::clamp(current - step, min, max);
        if (vm_knob_.write(access_, parameter, static_cast<int>(std::lround(value)))) {
          SetAttribute("value", value);
          update_nodal_knob_sprite(*this, static_cast<int>(std::lround(value)));
          event.StopPropagation();
        }
        return;
      }
      if (event == Rml::EventId::Dblclick && GetTagName() == "knob") {
        const auto parameter = nodal_knob_binding(*this);
        if (parameter.empty()) return;
        const auto value = GetAttribute<float>("default", static_cast<float>(nodal_knob_default(parameter)));
        if (vm_knob_.write(access_, parameter, static_cast<int>(std::lround(value))))
          SetAttribute("value", value);
        return;
      }
      if (event != Rml::EventId::Click) return;
      // Upstream PartLed calls disableClick(): these indicate MIDI channel
      // activity/configuration and are not independent part-enable switches.
      if (GetTagName() == "button" && nodal_rml_channel_lamp(GetId())) {
        event.StopImmediatePropagation();
        return;
      }
      // Source custom controls all participate in the same click contract.
      // Preserve a per-dispatch marker so list/listentry and combo adapters
      // can be verified without inventing product selection semantics here.
      SetAttribute("data-last-event", "click");
      if (GetTagName() == "combo") {
        // The source combo is a custom RmlUi element.  Preserve its menu
        // contract in the DOM so the popup is painted by the active RmlUi
        // renderer and inherits the supplied skin's .menubox/.menuitem
        // styles.  The compatibility router deliberately leaves combo hits
        // to this element so a second click reaches the generated item.
        if (event.GetCurrentElement() == combo_popup_.get()) {
          auto* item = event.GetTargetElement();
          while (item && item != combo_popup_.get() &&
                 !item->HasAttribute("data-pulp-combo-value")) item = item->GetParentNode();
          if (item && item != combo_popup_.get()) {
            const int selected = item->GetAttribute<int>("data-pulp-combo-value", -1);
            if (page_options()) {
              // A combo a page fills (nodal_rml_page_combo): the page hears the choice.
              close_combo_popup();
              if (selected >= 0) nodal_rml_page_combo_select(*this, selected);
              event.StopPropagation();
              return;
            }
            if (const auto direction = NodalRmlMidiMenu::direction(GetId())) {
              if (selected >= 0 && !midi_menu_.select(access_, selected)) {
                const auto state = access_.rml_midi_ports(*direction, false);
                const auto message = state.error.empty() ? "Failed to open MIDI device." : state.error;
                // Visible warning, dismissed by acknowledgement or outside
                // click. The authoritative selector already reads <none>.
                combo_popup_->SetInnerRML("<div class='menucolumn'><div class='menuitem' data-pulp-combo-value='-1'>" +
                    Rml::StringUtilities::EncodeRml(message) + " (click to dismiss)</div></div>");
                SetAttribute("data-midi-error", message);
                event.StopPropagation();
                return;
              }
              RemoveAttribute("data-midi-error");
              close_combo_popup();
              event.StopPropagation();
              return;
            }
            const auto parameter = combo_binding();
            if (selected >= 0 && !parameter.empty()) {
              // Combos are discrete parameter controls too.  They used to
              // write the value directly, bypassing AU Touch/Release and
              // therefore could not be recorded as automation.
              access_.rml_begin_parameter_gesture(parameter);
              const bool accepted = access_.rml_write_parameter(parameter, selected);
              access_.rml_end_parameter_gesture(parameter);
              if (accepted) SetAttribute("value", selected);
            }
            close_combo_popup();
          }
        } else if (popup_open_) {
          close_combo_popup();
        } else {
          open_combo_popup();
        }
        event.StopPropagation();
        return;
      }
      const auto tab_group = GetAttribute<Rml::String>("tabgroup", "");
      const auto tab_button = GetAttribute<Rml::String>("tabbutton", "");
      if (tab_group == "pages" && !tab_button.empty()) {
        int page = 0;
        if (!parse_nonnegative(tab_button, page) || page > 255 ||
            !access_.rml_select_page(static_cast<uint8_t>(page)))
          access_.rml_log(NodalRmlLogType::Warning, "rejected page action");
        else
          event.StopPropagation();
        return;
      }
      // Patch-manager rows are materialized by the product model with an
      // opaque data-row attribute.  Route the click through the same
      // authoritative browser seam as PresetNext/PresetPrev; a missing or
      // malformed row is rejected without changing selection.
      if (GetTagName() == "listentry") {
        const auto encoded_row = GetAttribute<Rml::String>("data-row", "");
        int row = 0;
        if (parse_nonnegative(encoded_row, row) &&
            access_.rml_select_row(static_cast<uint32_t>(row),
                                  access_.rml_program_mode())) {
          SetAttribute("data-action-accepted", "1");
          event.StopPropagation();
        } else {
          access_.rml_log(NodalRmlLogType::Warning, "rejected browser row action");
        }
        return;
      }
      const auto action = GetAttribute<Rml::String>("action", "");
      const auto id = GetAttribute<Rml::String>("id", "");
      const auto button_action = !action.empty() ? action : id;
      if (GetAttribute<Rml::String>("param", "").empty() &&
          !button_action.empty()) {
        const bool accepted = button_action == "button_store" && store_menu_presenter_
                                  ? store_menu_presenter_()
                                  : access_.rml_button_action(button_action);
        RemoveAttribute("data-action-accepted");
        if (accepted) {
          SetAttribute("data-action-accepted", "1");
          event.StopPropagation();
        }
        return;
      }
      const auto parameter = GetAttribute<Rml::String>("param", "");
      if (parameter.empty()) return;
      auto value = GetAttribute<Rml::String>("valueOn", "1");
      if (GetAttribute<bool>("isToggle", false)) {
        const auto current = GetAttribute<int>("value", -1);
        const auto value_on = GetAttribute<int>("valueOn", 1);
        // Usual Suspects' single-pill toggles omit valueOff because the original framework's
        // ToggleButton supplies the implicit zero state. Preserve that source
        // behavior for valueOn=1 while leaving mutually exclusive selector
        // buttons (valueOn > 1) as one-way choices.
        const auto value_off = GetAttribute<int>(
            "valueOff", value_on == 1 ? 0 : -1);
        if (current == value_on && value_off >= 0)
          value = std::to_string(value_off);
      }
      int parsed = 0;
      if (!parse_integer(value, parsed))
        access_.rml_log(NodalRmlLogType::Warning, "rejected parameter action");
      else {
        access_.rml_begin_parameter_gesture(parameter);
        const bool accepted = access_.rml_write_parameter(parameter, parsed);
        access_.rml_end_parameter_gesture(parameter);
        if (!accepted) {
          access_.rml_log(NodalRmlLogType::Warning, "rejected parameter action");
          return;
        }
        SetAttribute("value", parsed);
        event.StopPropagation();
      }
    }

   private:
    NodalRmlMidiMenu midi_menu_;
    std::string combo_binding() const {
      return nodal_rml_combo_binding(GetAttribute<Rml::String>("param", ""), GetId());
    }

    static int combo_maximum(std::string_view parameter) {
      const auto id = nodal_rml_performance_id(parameter);
      const auto it = std::find_if(
          kNodalPerformanceManifest.begin(), kNodalPerformanceManifest.end(),
          [&id](const auto& spec) { return id == spec.id; });
      if (it == kNodalPerformanceManifest.end()) return -1;
      return static_cast<int>(std::lround(it->max_value));
    }

    void close_combo_popup() {
      if (!popup_open_) return;
      popup_open_ = false;
      --*open_popups_;
      if (combo_popup_) combo_popup_->SetProperty("display", "none");
      if (combo_popup_parent_) {
        combo_popup_parent_->RemoveEventListener(Rml::EventId::Click, this, true);
        combo_popup_parent_->RemoveEventListener(Rml::EventId::Mousedown, this, true);
        combo_popup_parent_->RemoveEventListener(Rml::EventId::Keydown, this, true);
      }
      SetAttribute("data-open", "0");
    }

    void show_combo_popup() {
      if (!combo_popup_ || !combo_popup_parent_) return;
      const auto parameter = combo_binding();
      const int current = page_options() ? GetAttribute<int>("data-pulp-selected", -1) :
          NodalRmlMidiMenu::direction(GetId()) ? midi_menu_.selected(access_) :
          access_.rml_read_parameter(parameter).value_or(0);
      for (int c = 0; c < combo_popup_->GetNumChildren(); ++c) {
        auto* column = combo_popup_->GetChild(c);
        for (int i = 0; i < column->GetNumChildren(); ++i) {
          auto* item = column->GetChild(i);
          item->SetPseudoClass("checked", item->GetAttribute<int>("data-pulp-combo-value", -1) == current);
        }
      }
      combo_popup_->SetProperty("left", std::to_string(GetAbsoluteLeft() - combo_popup_parent_->GetAbsoluteLeft()) + "px");
      combo_popup_->SetProperty("top", std::to_string(GetAbsoluteTop() - combo_popup_parent_->GetAbsoluteTop()) + "px");
      combo_popup_->RemoveProperty("display");
      // Match the source menu's measured placement. Project the viewport into
      // document layout coordinates so a fitted body's scale is respected.
      // This runs only when opening from an input event, outside OnUpdate.
      if (auto* context = GetContext()) {
        context->Update();
        Rml::Vector2f low{0, 0};
        Rml::Vector2f high(context->GetDimensions());
        if (combo_popup_parent_->Project(low) && combo_popup_parent_->Project(high)) {
          const float origin_x = combo_popup_parent_->GetAbsoluteLeft();
          const float origin_y = combo_popup_parent_->GetAbsoluteTop();
          const float min_x = low.x - origin_x;
          const float min_y = low.y - origin_y;
          const float max_x = std::max(min_x, high.x - origin_x - combo_popup_->GetOffsetWidth());
          const float max_y = std::max(min_y, high.y - origin_y - combo_popup_->GetOffsetHeight());
          combo_popup_->SetProperty("left", std::to_string(std::clamp(GetAbsoluteLeft() - origin_x, min_x, max_x)) + "px");
          combo_popup_->SetProperty("top", std::to_string(std::clamp(GetAbsoluteTop() - origin_y, min_y, max_y)) + "px");
        }
      }
      combo_popup_parent_->AddEventListener(Rml::EventId::Click, this, true);
      combo_popup_parent_->AddEventListener(Rml::EventId::Mousedown, this, true);
      combo_popup_parent_->AddEventListener(Rml::EventId::Keydown, this, true);
      popup_open_ = true;
      ++*open_popups_;
      SetAttribute("data-open", "1");
    }

    bool page_options() const { return HasAttribute("data-pulp-options"); }

    void open_combo_popup() {
      const auto midi_direction = NodalRmlMidiMenu::direction(GetId());
      const auto options = page_options() ? nodal_rml_page_combo_options(*this) : std::vector<std::string>{};
      if (midi_direction || page_options()) {
        if (midi_direction) midi_menu_.open(access_, *midi_direction);
        if (combo_popup_ && combo_popup_parent_) {
          combo_popup_->RemoveEventListener(Rml::EventId::Click, this);
          combo_popup_parent_->RemoveChild(combo_popup_.get());
          combo_popup_ = nullptr;
        }
      }
      if (combo_popup_) { show_combo_popup(); return; }
      if (!GetOwnerDocument()) return;
      const auto parameter = combo_binding();
      if (parameter.empty() && !midi_direction && !page_options()) return;
      const auto maximum = page_options() ? static_cast<int>(options.size()) - 1 :
                           midi_direction ? midi_menu_.maximum() : combo_maximum(parameter);
      if (maximum < 0) return;
      const auto current = page_options() ? GetAttribute<int>("data-pulp-selected", -1) :
          midi_direction ? midi_menu_.selected(access_) :
          access_.rml_read_parameter(parameter).value_or(0);
      auto popup = GetOwnerDocument()->CreateElement("div");
      popup->SetClass("menubox", true);
      popup->SetClass("dialogbox", true);
      popup->SetProperty("position", "absolute");
      // The document owns the menu, avoiding page-panel clipping. Its position
      // is refreshed on each open; lifetime is tracked by observer pointers.
      popup->AddEventListener(Rml::EventId::Click, this);

      const auto* column_property = GetProperty("items-per-column");
      const int items_per_column = std::clamp(GetAttribute<int>(
          "items-per-column", column_property ? column_property->Get<int>() : 16), 1, 128);
      Rml::Element* column = nullptr;
      std::vector<std::string> labels;
      labels.reserve(static_cast<std::size_t>(maximum + 1));
      for (int value = 0; value <= maximum; ++value) {
        if (value % items_per_column == 0) {
          auto next = GetOwnerDocument()->CreateElement("div");
          next->SetClass("menucolumn", true);
          column = popup->AppendChild(std::move(next), true);
        }
        const auto text = page_options() ? options[static_cast<std::size_t>(value)] :
                          midi_direction ? midi_menu_.label(value) : nodal_rml_combo_text(parameter, value);
        if (text.empty() || column == nullptr) continue;
        labels.push_back(text);
        auto item = GetOwnerDocument()->CreateElement("div");
        item->SetClass("menuitem", true);
        item->SetAttribute("data-pulp-combo-value", value);
        item->SetPseudoClass("checked", value == current);
        item->SetInnerRML(Rml::StringUtilities::EncodeRml(text));
        column->AppendChild(std::move(item), true);
      }
      if (popup->GetNumChildren() == 0) return;
      // Keep the same opt-in receipt as the native Cocoa combo probe. This is
      // observational only and lets the RmlUi path prove the live labels it
      // rendered, including MIDI's terminal Off option.
      if (const char* path = NODAL_TEST_ENV("PULP_GUI_PROBE_COMBO_LABELS");
          path != nullptr && *path != '\0') {
        std::ofstream output(path, std::ios::app);
        if (output) {
          output << nodal_rml_performance_id(parameter) << '\t';
          for (std::size_t i = 0; i < labels.size(); ++i) {
            if (i != 0) output << '|';
            output << labels[i];
          }
          output << '\n';
        }
      }
      // A page's combo keeps its popup inside the page's window (the Settings
      // overlay), so the popup goes when the window does.
      Rml::Element* parent = GetOwnerDocument();
      if (page_options()) {
        popup->SetProperty("z-index", "10");
        for (auto* a = GetParentNode(); a; a = a->GetParentNode())
          if (a->IsClassSet("settings-parent")) { parent = a; break; }
        for (int i = parent->GetNumChildren() - 1; i >= 0; --i)
          if (parent->GetChild(i)->HasAttribute("data-pulp-orphan")) parent->RemoveChild(parent->GetChild(i));
      }
      combo_popup_parent_ = parent->GetObserverPtr();
      combo_popup_ = parent->AppendChild(std::move(popup), true)->GetObserverPtr();
      show_combo_popup();
    }

    static bool parse_integer(std::string_view text, int& value) {
      if (text.empty()) return false;
      const auto* first = text.data();
      const auto* last = first + text.size();
      const auto result = std::from_chars(first, last, value);
      return result.ec == std::errc{} && result.ptr == last;
    }

    static bool parse_nonnegative(std::string_view text, int& value) {
      return parse_integer(text, value) && value >= 0;
    }

    static float knob_modifier(const Rml::Event& event) {
      if (event.GetParameter<int>("shift_key", 0))
        return event.GetTargetElement()->GetAttribute<float>("speedScaleShift", 0.1f);
      if (event.GetParameter<int>("ctrl_key", 0))
        return event.GetTargetElement()->GetAttribute<float>("speedScaleCtrl", 0.2f);
      if (event.GetParameter<int>("alt_key", 0))
        return event.GetTargetElement()->GetAttribute<float>("speedScaleAlt", 0.5f);
      return 1.0f;
    }

    NodalRmlHostAccess& access_;
    NodalRmlVmKnob vm_knob_;
    StoreMenuPresenter store_menu_presenter_;
    Rml::Element* hit_test_element_ = nullptr;
    Rml::ObserverPtr<Rml::Element> combo_popup_;
    Rml::ObserverPtr<Rml::Element> combo_popup_parent_;
    std::shared_ptr<unsigned> open_popups_;
    bool popup_open_ = false;
    Rml::Vector2f drag_start_{};
    float drag_value_ = 0.0f;
    std::string active_gesture_parameter_;

    void end_knob_gesture() {
      if (active_gesture_parameter_.empty()) return;
      access_.rml_end_parameter_gesture(active_gesture_parameter_);
      active_gesture_parameter_.clear();
    }
    uint64_t browser_generation_ = std::numeric_limits<uint64_t>::max();
  };

  class CompatInstancer final : public Rml::ElementInstancer {
   public:
    CompatInstancer(NodalRmlHostAccess& access, StoreMenuPresenter presenter,
                    std::shared_ptr<unsigned> open_popups)
        : access_(access), store_menu_presenter_(std::move(presenter)),
          open_popups_(std::move(open_popups)) {}
    void set_store_menu_presenter(StoreMenuPresenter presenter) {
      store_menu_presenter_ = std::move(presenter);
    }
    Rml::ElementPtr InstanceElement(Rml::Element*, const Rml::String& tag,
                                    const Rml::XMLAttributes&) override {
      return Rml::ElementPtr(new CompatElement(tag, access_, store_menu_presenter_, open_popups_));
    }
    void ReleaseElement(Rml::Element* element) override { delete element; }

   private:
    NodalRmlHostAccess& access_;
    StoreMenuPresenter store_menu_presenter_;
    std::shared_ptr<unsigned> open_popups_;
  };

  std::shared_ptr<unsigned> open_popups_ = std::make_shared<unsigned>(0);
  NodalRmlHostAccess& access_;
  StoreMenuPresenter store_menu_presenter_;
  std::unordered_set<std::string> registered_properties_;
  std::unordered_set<std::string> registered_instancers_;
  std::vector<std::unique_ptr<CompatInstancer>> instancers_;
};

inline void NodalRmlExtensionHost::set_store_menu_presenter(
    StoreMenuPresenter presenter) {
  store_menu_presenter_ = std::move(presenter);
  for (auto& instancer : instancers_)
    instancer->set_store_menu_presenter(store_menu_presenter_);
}

inline std::vector<pulp::view::rmlui::CustomPropertyRegistration>
nodal_rml_custom_properties() {
  return {
      {"isToggle", "1", "number", false},
      {"valueOn", "1", "number", false},
      {"valueOff", "-1", "number", false},
      {"frames", "128", "number", false},
      {"speed", "0.01", "number", false},
      {"spriteprefix", "frame", "string", false},
      {"speedScaleShift", "0.1", "number", false},
      {"speedScaleCtrl", "0.2", "number", false},
      {"speedScaleAlt", "0.5", "number", false},
      {"items-per-column", "16", "number", false},
      {"indent-margin-left", "0", "length", false},
      {"indent-padding-left", "0", "length", false},
      {"stroke-width", "2dp", "length", false},
      {"stroke-outline-width", "0dp", "length", false},
      {"stroke-outline-color", "#000000", "color", false},
  };
}

inline std::vector<pulp::view::rmlui::ElementInstancerRegistration>
nodal_rml_element_instancers() {
  return {{"button"},       {"canvas"},       {"combo"},
          {"knob"},         {"list"},         {"listentry"},
          {"splitter"},     {"strokes"},      {"tree"},
          {"treenode"},     {"buttonhittest"}, {"combotext"}};
}

}  // namespace pulp_importer_native_nodal
