#pragma once

// A text input over an element: Enter commits when the text changed, Escape or losing focus
// cancels; it deletes itself when done. Mirrors juceRmlUi::InplaceEditor.

#include <functional>
#include <string>

namespace Rml
{
	class Element;
	class ElementFormControlInput;
	class Event;
}

namespace pulpPatchManagerUi::rml
{
	class InplaceEditor
	{
	public:
		using ChangeCallback = std::function<void(const std::string&)>;
		// owns itself from here on
		static void open(Rml::Element* _parent, const std::string& _initialValue, ChangeCallback _changeCallback);
		static bool anyOpen();

	private:
		InplaceEditor(Rml::Element* _parent, const std::string& _initialValue, ChangeCallback _changeCallback);
		~InplaceEditor();

		void onSubmit();
		void onBlur();
		void onChange(const Rml::Event& _event);
		void onKeyDown(Rml::Event& _event);

		void deleteInputElement();
		void close();

		Rml::ElementFormControlInput* m_input = nullptr;
		static inline int s_open = 0;
		std::string m_initialValue;
		ChangeCallback m_changeCallback;
	};
}
