#pragma once

// The lock and link marks on controls. A control bound to a parameter that is
// locked gets a lock mark, and one that takes part in a link a link mark, drawn
// by the shared stylesheet's `tus-parameteroverlay` classes (lock.png on the
// left, link.png on the right, tinted by the skin). The marks are plain
// elements placed over the control, so they need no renderer support. A link
// mark is fully opaque on the source of a link and half opaque on a target.

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ID.h>
#include <RmlUi/Core/Property.h>
#include <RmlUi/Core/Types.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pulp_importer_native_nodal {

struct NodalParameterOverlayState {
  bool locked = false;
  // Bit 0: the parameter is the source of a link; bit 1: the target of one.
  uint8_t link = 0;
  friend bool operator==(const NodalParameterOverlayState&, const NodalParameterOverlayState&) = default;
};

// What MIDI Learn shows over a control: nothing outside the mode; inside it,
// whether the control is unmapped, mapped (with the controller's short label),
// or waiting for a controller to move.
struct NodalMidiLearnOverlay {
  enum class Look : uint8_t { Hidden, Unbound, Bound, Listening };
  Look look = Look::Hidden;
  std::string label;
  friend bool operator==(const NodalMidiLearnOverlay&, const NodalMidiLearnOverlay&) = default;
};

// What a mark looks like for a state: whether each is shown, and the opacity of
// the link mark. Kept apart from the elements so a test can state it.
struct NodalOverlayLook {
  bool lock = false;
  bool link = false;
  float link_opacity = 1.0f;
};
inline NodalOverlayLook nodal_overlay_look(const NodalParameterOverlayState& state) {
  NodalOverlayLook look;
  look.lock = state.locked;
  look.link = state.link != 0;
  look.link_opacity = (state.link & 1) ? 1.0f : 0.5f;
  return look;
}

class NodalRmlParameterOverlays {
 public:
  using StateOf = std::function<NodalParameterOverlayState(std::string_view parameter)>;
  using LearnOf = std::function<NodalMidiLearnOverlay(std::string_view parameter)>;
  struct Component {
    Rml::Element* element = nullptr;
    std::string parameter;
  };

  // Bring the marks of every component in line with `state_of`. Cheap when
  // nothing changed: only a component whose look or place changed is touched.
  // Returns whether any element was added, moved or removed.
  bool sync(const std::vector<Component>& components, const StateOf& state_of,
            const LearnOf& learn_of = {}) {
    bool changed = false;
    for (const auto& component : components) {
      if (!component.element || component.parameter.empty()) continue;
      auto look = nodal_overlay_look(state_of(component.parameter));
      NodalMidiLearnOverlay learn;
      if (learn_of) learn = learn_of(component.parameter);
      const bool shown = component.element->IsVisible(true);
      if (!shown) {
        look.lock = look.link = false;
        learn = {};
      }
      auto it = entries_.find(component.element);
      if (it == entries_.end()) {
        if (!look.lock && !look.link && learn.look == NodalMidiLearnOverlay::Look::Hidden) continue;
        it = entries_.emplace(component.element, Entry{}).first;
      }
      changed |= apply(*component.element, it->second.lock, look.lock, 1.0f, "lock");
      changed |= apply(*component.element, it->second.link, look.link, look.link_opacity, "link");
      changed |= apply_learn(*component.element, it->second, learn);
      if (!it->second.lock.element && !it->second.link.element && !it->second.learn.element)
        entries_.erase(it);
    }
    return changed;
  }

  // The document is going away and owns the marks.
  void forget() { entries_.clear(); }

  std::size_t mark_count() const {
    std::size_t count = 0;
    for (const auto& [element, entry] : entries_)
      count += (entry.lock.element != nullptr) + (entry.link.element != nullptr) +
               (entry.learn.element != nullptr);
    return count;
  }

 private:
  struct Mark {
    Rml::Element* element = nullptr;
    float opacity = 1.0f;
  };
  struct Entry {
    Mark lock, link, learn;
    NodalMidiLearnOverlay learn_shown;
  };

  // The learn mark covers its control (the stylesheet gives it the full box) and
  // carries one of three states as a pseudo-class, with the controller's label in
  // a child; it is the only mark that takes the pointer.
  static bool apply_learn(Rml::Element& component, Entry& entry, const NodalMidiLearnOverlay& wanted) {
    using Look = NodalMidiLearnOverlay::Look;
    auto& mark = entry.learn;
    if (wanted.look == Look::Hidden) {
      if (!mark.element) return false;
      if (auto* parent = mark.element->GetParentNode()) parent->RemoveChild(mark.element);
      mark = {};
      entry.learn_shown = {};
      return true;
    }
    auto* document = component.GetOwnerDocument();
    if (!document) return false;
    bool changed = false;
    if (!mark.element) {
      auto overlay = document->CreateElement("div");
      overlay->SetAttribute("class", "tus-parameteroverlay tus-parameteroverlaytype-midilearn");
      auto label = document->CreateElement("span");
      label->SetAttribute("class", "tus-midilearn-label");
      overlay->AppendChild(std::move(label));
      // the control's width
      overlay->SetProperty(Rml::PropertyId::Left, Rml::Property(0.0f, Rml::Unit::PX));
      overlay->SetProperty(Rml::PropertyId::Top, Rml::Property(0.0f, Rml::Unit::PX));
      overlay->SetProperty(Rml::PropertyId::Width, Rml::Property(100.0f, Rml::Unit::PERCENT));
      // a strip across the top of the control, as the original's stylesheet leaves it
      overlay->SetProperty(Rml::PropertyId::Height, Rml::Property(35.0f, Rml::Unit::PX));
      overlay->SetProperty(Rml::PropertyId::MaxHeight, Rml::Property(100.0f, Rml::Unit::PERCENT));
      mark.element = component.AppendChild(std::move(overlay));
      entry.learn_shown = {};
      changed = true;
    }
    if (entry.learn_shown == wanted && !changed) return false;
    mark.element->SetPseudoClass("midi-bound", wanted.look == Look::Bound);
    mark.element->SetPseudoClass("midi-unbound", wanted.look == Look::Unbound);
    mark.element->SetPseudoClass("midi-listening", wanted.look == Look::Listening);
    if (auto* label = mark.element->GetChild(0))
      label->SetInnerRML(wanted.look == Look::Listening ? std::string("...") : wanted.label);
    entry.learn_shown = wanted;
    return true;
  }

  // A mark is a child of its control. The shared stylesheet places it at the
  // control's top left, as wide as the control, with no layout read from here,
  // which a frame in flight must not be asked for.
  static bool apply(Rml::Element& component, Mark& mark, bool wanted, float opacity,
                    const char* type) {
    if (!wanted) {
      if (!mark.element) return false;
      if (auto* parent = mark.element->GetParentNode()) parent->RemoveChild(mark.element);
      mark = {};
      return true;
    }
    auto* document = component.GetOwnerDocument();
    if (!document) return false;
    bool changed = false;
    if (!mark.element) {
      auto overlay = document->CreateElement("div");
      overlay->SetAttribute("class", std::string("tus-parameteroverlay tus-parameteroverlaytype-") + type);
      mark.element = component.AppendChild(std::move(overlay));
      mark.opacity = -1.0f;
      changed = true;
    }
    if (mark.opacity != opacity) {
      mark.element->SetProperty(Rml::PropertyId::Opacity, Rml::Property(opacity, Rml::Unit::NUMBER));
      mark.opacity = opacity;
      changed = true;
    }
    return changed;
  }

  std::unordered_map<Rml::Element*, Entry> entries_;
};

}  // namespace pulp_importer_native_nodal
