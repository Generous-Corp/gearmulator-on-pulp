#pragma once

// The colour picker of the skins' "colorpicker" template (tus_colorpicker.rml): current/new
// colour, a saturation/brightness field, a hue slider, R/G/B sliders and fields, Cancel and
// Confirm. Mirrors juceRmlUi::ColorPicker; its canvases are painted with RmlUi straight-gradient
// decorators here instead of framework images.

#include <array>
#include <functional>
#include <memory>
#include <string>

#include <RmlUi/Core/Types.h>

namespace Rml
{
	class Element;
	class ElementFormControlInput;
	class Event;
}

namespace pulpPatchManagerUi::rml
{
	class ColorPicker
	{
	public:
		using CompletionCallback = std::function<void(bool, const Rml::Colourb&)>;

		ColorPicker(Rml::Element* _root, CompletionCallback&& _completionCallback, const Rml::Colourb& _initialColor = {255, 255, 255, 255});
		~ColorPicker();

		// the body of the template file `_templateFile` (resolved like the document's own files),
		// appended to `_parent`
		static std::unique_ptr<ColorPicker> createFromTemplate(const std::string& _templateFile, Rml::Element* _parent,
			CompletionCallback&& _completionCallback, const Rml::Colourb& _initialColor = {255, 255, 255, 255});

	private:
		void setColorBySaturationGradient(const Rml::Event& _event);
		void setColor(const Rml::Colourb& _color);
		void paint();
		void close(bool _confirmNewColor) const;

		Rml::Element* m_root;
		Rml::Colourb m_initialColor;
		Rml::Colourb m_currentColor{0, 0, 0, 0};
		bool m_changingColor = false;

		std::array<Rml::ElementFormControlInput*, 3> m_channelTexts{};
		std::array<Rml::ElementFormControlInput*, 3> m_channelSliders{};
		std::array<Rml::Element*, 3> m_channelGradients{};

		Rml::Element* m_textColorOld{};
		Rml::Element* m_textColorNew{};

		Rml::Element* m_hueGradient{};
		Rml::ElementFormControlInput* m_hueSlider{};
		Rml::Element* m_saturationGradient{};
		Rml::Element* m_saturationPointer{};

		CompletionCallback m_completionCallback;
	};
}
