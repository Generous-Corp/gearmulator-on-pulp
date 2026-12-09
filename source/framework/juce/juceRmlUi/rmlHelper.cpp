#include "rmlHelper.h"

#include <cassert>

#include "Core/ElementStyle.h"

#include "rmlDragSource.h"
#include "rmlInterfaces.h"
#include "Core/Template.h"
#include "Core/TemplateCache.h"

#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/ElementInstancer.h"
#include "RmlUi/Core/ElementUtilities.h"
#include "RmlUi/Core/Event.h"
#include "RmlUi/Core/Input.h"

namespace juceRmlUi
{
	namespace helper
	{
		Rml::Vector2<float> getMousePos(const Rml::Event& _event)
		{
			const auto x = _event.GetParameter<float>("mouse_x", 0.0f);
			const auto y = _event.GetParameter<float>("mouse_y", 0.0f);

			return {x, y};
		}

		MouseButton getMouseButton(const Rml::Event& _event)
		{
			// RmlUi uses 0 for left, 1 for right, 2 for middle
			const int button = _event.GetParameter<int>("button", static_cast<int>(MouseButton::None));
			return static_cast<MouseButton>(button);
		}

		bool isContextMenu(const Rml::Event& _event)
		{
			const auto mouseButton = getMouseButton(_event);

			if (mouseButton == MouseButton::Right)
				return true;

#ifdef __APPLE__
			if (mouseButton == MouseButton::Left && getKeyModCtrl(_event))
				return true;
#endif
			return false;
		}

		Rml::Vector2f getMouseWheelDelta(const Rml::Event& _event)
		{
			return
			{
				_event.GetParameter<float>("wheel_delta_x", 0.0f),
				_event.GetParameter<float>("wheel_delta_y", 0.0f)
			};
		}

		bool isMouseWheelUp(const Rml::Event& _event)
		{
			return getMouseWheelDelta(_event).y < 0.0f;
		}

		bool isMouseWheelDown(const Rml::Event& _event)
		{
			return getMouseWheelDelta(_event).y > 0.0f;
		}

		Rml::Input::KeyIdentifier getKeyIdentifier(const Rml::Event& _event)
		{
			return static_cast<Rml::Input::KeyIdentifier>(_event.GetParameter<int>("key_identifier", Rml::Input::KI_UNKNOWN));
		}

		Rml::Input::KeyModifier getKeyModifiers(const Rml::Event& _event)
		{
			const bool ctrl = _event.GetParameter<int>("ctrl_key", 0) > 0;
			const bool shift = _event.GetParameter<int>("shift_key", 0) > 0;
			const bool alt = _event.GetParameter<int>("alt_key", 0) > 0;
			const bool meta = _event.GetParameter<int>("meta_key", 0) > 0;
			const bool capslock = _event.GetParameter<int>("caps_lock_key", 0) > 0;
			const bool numlock = _event.GetParameter<int>("num_lock_key", 0) > 0;
			const bool scrolllock = _event.GetParameter<int>("scroll_lock_key", 0) > 0;

			uint8_t mods = 0;

			if (ctrl      ) mods |= Rml::Input::KeyModifier::KM_CTRL;
			if (shift     ) mods |= Rml::Input::KeyModifier::KM_SHIFT;
			if (alt       ) mods |= Rml::Input::KeyModifier::KM_ALT;
			if (meta      ) mods |= Rml::Input::KeyModifier::KM_META;
			if (capslock  ) mods |= Rml::Input::KeyModifier::KM_CAPSLOCK;
			if (numlock   ) mods |= Rml::Input::KeyModifier::KM_NUMLOCK;
			if (scrolllock) mods |= Rml::Input::KeyModifier::KM_SCROLLLOCK;

			return static_cast<Rml::Input::KeyModifier>(mods);
		}

		bool getKeyModCtrl(const Rml::Event& _event)
		{
			return _event.GetParameter<int>("ctrl_key", 0) > 0;
		}

		bool getKeyModCommand(const Rml::Event& _event)
		{
			return _event.GetParameter<int>("meta_key", 0) > 0;
		}

		bool getKeyModShift(const Rml::Event& _event)
		{
			return _event.GetParameter<int>("shift_key", 0) > 0;
		}

		bool getKeyModAlt(const Rml::Event& _event)
		{
			return _event.GetParameter<int>("alt_key", 0) > 0;
		}

		Rml::Element* getDragElement(const Rml::Event& _event)
		{
			auto* dragElem = _event.GetParameter<void*>("drag_element", nullptr);
			return static_cast<Rml::Element*>(dragElem);
		}

		DragSource* getDragSource(const Rml::Event& _event)
		{
			auto* elem = getDragElement(_event);
			if (!elem)
				return nullptr;
			return DragSource::fromElement(elem);
		}

		bool isChildOf(const Rml::Element* _parent, const Rml::Element* _child)
		{
			if (!_parent || !_child)
				return false;
			while (_child)
			{
				if (_child == _parent)
					return true;
				_child = _child->GetParentNode();
			}
			return false;
		}

		bool changeProperty(Rml::Element* _element, Rml::PropertyId _propertyId, const Rml::Property& _property)
		{
			assert(_element);

			const auto* prop = _element->GetProperty(_propertyId);

			if (!prop || *prop != _property)
			{
				_element->SetProperty(_propertyId, _property);
				return true;
			}
			return false;
		}

		bool changeAttribute(Rml::Element* _element, const std::string& _key, const std::string& _value)
		{
			assert(_element);

			auto* existingAttrib = _element->GetAttribute(_key);

			if (existingAttrib && existingAttrib->Get<Rml::String>(_element->GetCoreInstance()) == _value)
				return false;

			_element->SetAttribute(_key, _value);
			return true;
		}

		Rml::ElementPtr clone(const Rml::Element* _element, Rml::ElementInstancer* _instancer)
		{
			// this is a copy of Rml::Element::Clone(), but supports another instancer
			if (!_instancer)
				return _element->Clone();

			auto clone = _instancer->InstanceElement(_element->GetCoreInstance(), nullptr, _element->GetTagName(), _element->GetAttributes());
			if (!clone)
				return {};

			clone->SetInstancer(_instancer);

			// Copy over the attributes. The 'style' and 'class' attributes are skipped because inline styles and class names are copied manually below.
			// This is necessary in case any properties or classes have been set manually, in which case the 'style' and 'class' attributes are out of
			// sync with the used style and active classes.
			Rml::ElementAttributes clone_attributes = _element->GetAttributes();
			clone_attributes.erase("style");
			clone_attributes.erase("class");
			clone->SetAttributes(clone_attributes);

			for (auto& idProperty : _element->GetStyle()->GetLocalStyleProperties())
				clone->SetProperty(idProperty.first, idProperty.second);

			clone->GetStyle()->SetClassNames(_element->GetStyle()->GetClassNames());

			Rml::String innerRml;
			_element->GetInnerRML(innerRml);

			clone->SetInnerRML(innerRml);

			return clone;
		}

		int getNumChildren(const Rml::Element* _parent)
		{
			return _parent->GetNumChildren();
		}

		Rml::Element* getChild(const Rml::Element* _parent, int _index)
		{
			return _parent->GetChild(_index);
		}

		std::string getId(const Rml::Element* _elem)
		{
			return _elem->GetId();
		}

		Rml::Element* findChild(Rml::Element* _elem, const std::string& _name, const bool _mustExist)
		{
			auto* result = Rml::ElementUtilities::GetElementById(_elem, _name);

			if (!result && _mustExist)
				throw std::runtime_error("Element with id '" + _name + "' not found in '" + _elem->GetId() + "' (" + _elem->GetTagName() + ") element");

			return result;
		}

		Rml::Element* findChildByTag(Rml::Element* _elem, const std::string& _tag, const bool _mustExist, bool _includeNonDomElements)
		{
			// We cannot use Rml::ElementUtilities::GetElementsByTagName(results, _elem, _tag) because it always excludes non-dom elements

			typedef Rml::Queue<Rml::Element*> SearchQueue;
			SearchQueue searchQueue;
			for (int i = 0; i < _elem->GetNumChildren(_includeNonDomElements); ++i)
				searchQueue.push(_elem->GetChild(i));

			while (!searchQueue.empty())
			{
				Rml::Element* element = searchQueue.front();
				searchQueue.pop();

				if (element->GetTagName() == _tag)
					return element;

				// Add all children to search.
				for (int i = 0; i < element->GetNumChildren(); i++)
					searchQueue.push(element->GetChild(i));
			}

			if (_mustExist)
				throw std::runtime_error("Element with tag '" + _tag + "' not found in '" + _elem->GetId() + "' (" + _elem->GetTagName() + ") element");
			return nullptr;
		}

		Rml::ElementPtr removeFromParent(Rml::Element* _elem)
		{
			if (!_elem)
				return {};
			auto parentNode = _elem->GetParentNode();
			if (parentNode)
				return parentNode->RemoveChild(_elem);
			return {};
		}

		uint32_t toARGB(const Rml::Colourb& _color)
		{
			return (_color.alpha << 24) | (_color.red << 16) | (_color.green << 8) | _color.blue;
		}

		Rml::Colourb fromARGB(const uint32_t _color)
		{
			return {
				static_cast<uint8_t>((_color >> 16) & 0xFF),
				static_cast<uint8_t>((_color >> 8) & 0xFF),
				static_cast<uint8_t>(_color & 0xFF),
				static_cast<uint8_t>((_color >> 24) & 0xFF)
			};
		}

		bool setVisible(Rml::Element* _element, const bool _visible)
		{
			if (!_visible)
				return changeProperty(_element, Rml::PropertyId::Display, Rml::Style::Display::None);

			auto* prop = _element->GetProperty(Rml::PropertyId::Display);
			if (!prop)
				return false;
			_element->RemoveProperty(Rml::PropertyId::Display);
			return true;
		}

		void setEnabled(Rml::Element* _element, bool _enabled)
		{
			if (!_enabled)
			{
				_element->SetProperty(Rml::PropertyId::PointerEvents, Rml::Style::PointerEvents::None);
				_element->SetPseudoClass("disabled", true);
			}
			else
			{
				_element->RemoveProperty(Rml::PropertyId::PointerEvents);
				_element->SetPseudoClass("disabled", false);
			}
		}

		bool isVisible(Rml::Element* _element)
		{
			auto* prop = _element->GetProperty(Rml::PropertyId::Display);
			if (prop && prop->Get<Rml::Style::Display>(_element->GetCoreInstance()) == Rml::Style::Display::None)
				return false;
			return true;
		}

		bool hasTemplate(const std::string& _templateName, const Rml::Element* _parent)
		{
			return _parent->GetCoreInstance().template_cache->GetTemplate(_templateName) != nullptr;
		}

		Rml::Element* createTemplate(const std::string& _templateName, Rml::Element* _parent)
		{
			auto* t = _parent->GetCoreInstance().template_cache->GetTemplate(_templateName);

			if (!t)
			{
				Rml::Log::Message(_parent->GetCoreInstance(), Rml::Log::LT_ERROR, "Template '%s' not found", _templateName.c_str());
				return nullptr;
			}

			auto elem = _parent->GetOwnerDocument()->CreateElement("div");

			auto* parsedElem = t->ParseTemplate(elem.get());

			if (!parsedElem)
			{
				Rml::Log::Message(_parent->GetCoreInstance(), Rml::Log::LT_ERROR, "Template '%s' could not be parsed", _templateName.c_str());
				return {};
			}

			auto* attachedElem = _parent->AppendChild(std::move(elem));

			return attachedElem;
		}

		float getSliderTraversableLength(Rml::Element* _slider, const bool _vertical)
		{
			auto* track = findChildByTag(_slider, "slidertrack", false, true);
			auto* bar = findChildByTag(_slider, "sliderbar", false, true);

			if (!track || !bar)
				return 0.0f;

			if (_vertical)
			{
				const float edgeTop = bar->GetBox().GetEdge(Rml::BoxArea::Margin, Rml::BoxEdge::Top);
				const float edgeBottom = bar->GetBox().GetEdge(Rml::BoxArea::Margin, Rml::BoxEdge::Bottom);
				return track->GetBox().GetSize(Rml::BoxArea::Content).y - bar->GetBox().GetSize(Rml::BoxArea::Border).y - edgeTop - edgeBottom;
			}

			const float edgeLeft = bar->GetBox().GetEdge(Rml::BoxArea::Margin, Rml::BoxEdge::Left);
			const float edgeRight = bar->GetBox().GetEdge(Rml::BoxArea::Margin, Rml::BoxEdge::Right);
			return track->GetBox().GetSize(Rml::BoxArea::Content).x - bar->GetBox().GetSize(Rml::BoxArea::Border).x - edgeLeft - edgeRight;
		}
	}
}
