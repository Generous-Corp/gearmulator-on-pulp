#include "rml_color_picker.h"

#include "rml_elem_tree.h"	// helper
#include "rml_listener.h"
#include "rml_tree.h"		// touchDom

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/Log.h>

namespace pulpPatchManagerUi::rml
{
	namespace
	{
		// The framework's Colour type's HSB, as the original computes it
		void toHsb(const Rml::Colourb& _c, float& _h, float& _s, float& _b)
		{
			const auto r = _c.red, g = _c.green, bl = _c.blue;
			const auto hi = std::max({r, g, bl});
			const auto lo = std::min({r, g, bl});
			_b = hi / 255.0f;
			_s = hi > 0 ? static_cast<float>(hi - lo) / hi : 0.0f;
			if (_s <= 0.0f)
			{
				_h = 0.0f;
				return;
			}
			const auto inv = 1.0f / static_cast<float>(hi - lo);
			const auto rc = (hi - r) * inv, gc = (hi - g) * inv, bc = (hi - bl) * inv;
			float h;
			if (r == hi) h = bc - gc;
			else if (g == hi) h = 2.0f + rc - bc;
			else h = 4.0f + gc - rc;
			h /= 6.0f;
			if (h < 0.0f) h += 1.0f;
			_h = h;
		}

		// The framework's Colour type's fromHSV
		Rml::Colourb fromHsv(float _h, const float _s, const float _v)
		{
			_h -= std::floor(_h);
			const auto v = std::clamp(_v * 255.0f, 0.0f, 255.0f);
			if (_s <= 0.0f)
			{
				const auto i = static_cast<uint8_t>(std::lround(v));
				return {i, i, i, 255};
			}
			const auto s = std::min(1.0f, _s);
			const auto f = (_h - std::floor(_h)) * 6.0f;
			const auto x = static_cast<uint8_t>(std::lround(v * (1.0f - s)));
			const auto i = static_cast<int>(f);
			const auto fr = f - static_cast<float>(i);
			const auto vb = static_cast<uint8_t>(std::lround(v));
			const auto y = static_cast<uint8_t>(std::lround(v * (1.0f - s * fr)));
			const auto z = static_cast<uint8_t>(std::lround(v * (1.0f - s * (1.0f - fr))));
			switch (i)
			{
			case 0: return {vb, z, x, 255};
			case 1: return {y, vb, x, 255};
			case 2: return {x, vb, z, 255};
			case 3: return {x, y, vb, 255};
			case 4: return {z, x, vb, 255};
			default: return {vb, x, y, 255};
			}
		}

		std::string hex(const Rml::Colourb& _c, const bool _alpha = false)
		{
			char buf[16];
			if (_alpha)
				std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", _c.red, _c.green, _c.blue, _c.alpha);
			else
				std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", _c.red, _c.green, _c.blue);
			return buf;
		}

		void setColorText(Rml::Element* _elem, const Rml::Colourb& _color)
		{
			if (!_elem)
				return;
			const auto colorString = hex(_color);
			_elem->SetInnerRML(colorString);
			_elem->SetProperty("background-color", colorString);
			const auto grey = static_cast<int>(_color.red) + static_cast<int>(_color.green) + static_cast<int>(_color.blue);
			_elem->SetProperty("color", grey < 128 * 3 ? "white" : "black");
		}

		Rml::ElementFormControlInput* input(Rml::Element* _root, const std::string& _id)
		{
			return dynamic_cast<Rml::ElementFormControlInput*>(helper::findChild(_root, _id));
		}

		std::string readFile(const std::string& _name)
		{
			auto* fi = Rml::GetFileInterface();
			if (!fi)
				return {};
			const auto handle = fi->Open(_name);
			if (!handle)
				return {};
			std::string out;
			char buf[4096];
			while (const auto n = fi->Read(buf, sizeof(buf), handle))
				out.append(buf, n);
			fi->Close(handle);
			return out;
		}
	}

	ColorPicker::ColorPicker(Rml::Element* _root, CompletionCallback&& _completionCallback, const Rml::Colourb& _initialColor)
	: m_root(_root)
	, m_initialColor(_initialColor)
	, m_completionCallback(std::move(_completionCallback))
	{
		m_channelGradients = {helper::findChild(_root, "gradientR"), helper::findChild(_root, "gradientG"), helper::findChild(_root, "gradientB")};
		m_channelSliders = {input(_root, "sliderR"), input(_root, "sliderG"), input(_root, "sliderB")};
		m_channelTexts = {input(_root, "textR"), input(_root, "textG"), input(_root, "textB")};
		m_textColorOld = helper::findChild(_root, "textColorValueOld");
		m_textColorNew = helper::findChild(_root, "textColorValueNew");
		m_hueGradient = helper::findChild(_root, "gradientHue");
		m_hueSlider = input(_root, "sliderH");
		m_saturationGradient = helper::findChild(_root, "gradientSaturation");
		m_saturationPointer = helper::findChild(_root, "saturationPointer");

		for (size_t c = 0; c < m_channelSliders.size(); ++c)
		{
			if (m_channelSliders[c])
				LambdaListener::add(m_channelSliders[c], Rml::EventId::Change, [this, c](Rml::Event&)
				{
					auto col = m_currentColor;
					col[c] = static_cast<uint8_t>(std::clamp(std::atoi(m_channelSliders[c]->GetValue().c_str()), 0, 255));
					setColor(col);
				});
			if (m_channelTexts[c])
				LambdaListener::add(m_channelTexts[c], Rml::EventId::Change, [this, c](Rml::Event&)
				{
					auto col = m_currentColor;
					col[c] = static_cast<uint8_t>(std::clamp(std::atoi(m_channelTexts[c]->GetValue().c_str()), 0, 255));
					setColor(col);
				});
		}

		// the hue column: six bands between the primaries and secondaries, under the slider
		if (m_hueGradient)
		{
			auto* doc = m_hueGradient->GetOwnerDocument();
			m_hueGradient->SetProperty("position", "relative");
			for (int i = 0; i < 6; ++i)
			{
				auto band = doc->CreateElement("div");
				band->SetProperty("position", "absolute");
				band->SetProperty("left", "0px");
				band->SetProperty("width", "100%");
				band->SetProperty("top", std::to_string(i * 100.0f / 6.0f) + "%");
				band->SetProperty("height", std::to_string(100.0f / 6.0f + 0.5f) + "%");
				band->SetProperty("decorator", "vertical-gradient(" + hex(fromHsv(i / 6.0f, 1, 1)) + " " + hex(fromHsv((i + 1) / 6.0f, 1, 1)) + ")");
				m_hueGradient->InsertBefore(std::move(band), m_hueGradient->GetFirstChild());
			}
		}
		if (m_hueSlider)
			LambdaListener::add(m_hueSlider, Rml::EventId::Change, [this](Rml::Event&)
			{
				const auto hue = static_cast<float>(std::atoi(m_hueSlider->GetValue().c_str())) / 255.0f;
				float h, s, b;
				toHsb(m_currentColor, h, s, b);
				setColor(fromHsv(hue, s, b));
			});

		if (m_saturationGradient)
		{
			m_saturationGradient->SetProperty("drag", "drag");
			LambdaListener::add(m_saturationGradient, Rml::EventId::Mousedown, [this](Rml::Event& _e) { setColorBySaturationGradient(_e); });
			LambdaListener::add(m_saturationGradient, Rml::EventId::Drag, [this](Rml::Event& _e) { setColorBySaturationGradient(_e); });
		}

		if (auto* b = helper::findChild(_root, "buttonConfirm"))
			LambdaListener::add(b, Rml::EventId::Click, [this](Rml::Event&) { close(true); });
		if (auto* b = helper::findChild(_root, "buttonCancel"))
			LambdaListener::add(b, Rml::EventId::Click, [this](Rml::Event&) { close(false); });

		auto ic = _initialColor;
		ic.alpha = 255;
		setColorText(m_textColorOld, ic);
		setColor(ic);
	}

	ColorPicker::~ColorPicker()
	{
		if (!m_root)
			return;
		auto* r = m_root;
		m_root = nullptr;
		touchDom();
		if (auto* p = r->GetParentNode())
			p->RemoveChild(r);
	}

	std::unique_ptr<ColorPicker> ColorPicker::createFromTemplate(const std::string& _templateFile, Rml::Element* _parent,
		CompletionCallback&& _completionCallback, const Rml::Colourb& _initialColor)
	{
		const auto text = readFile(_templateFile);
		const auto bodyStart = text.find("<body>");
		const auto bodyEnd = text.rfind("</body>");
		if (bodyStart == std::string::npos || bodyEnd == std::string::npos || bodyEnd < bodyStart)
		{
			Rml::Log::Message(Rml::Log::LT_ERROR, "ColorPicker template '%s' not found", _templateFile.c_str());
			return nullptr;
		}
		// the template's own style sheets must already be in the document (RmlUi applies them only
		// where markup instances the template; the host links them, see link_template_stylesheets)
		auto* doc = _parent->GetOwnerDocument();
		auto elem = doc->CreateElement("div");
		elem->SetAttribute("data-pm", "colorpicker");
		auto* attached = _parent->AppendChild(std::move(elem));
		// instance the template the way markup does (RmlUi's template handler), its body as a
		// fallback when the document has not loaded the template
		const auto nameAt = text.find("name=\"");
		const auto name = nameAt == std::string::npos ? std::string() : text.substr(nameAt + 6, text.find('"', nameAt + 6) - nameAt - 6);
		if (!name.empty())
			attached->SetInnerRML("<template src=\"" + name + "\"/>");
		if (!attached->GetNumChildren() || !helper::findChild(attached, "tus-colorpicker"))
			attached->SetInnerRML(text.substr(bodyStart + 6, bodyEnd - bodyStart - 6));
		attached->SetProperty(Rml::PropertyId::ZIndex, Rml::Property(100, Rml::Unit::NUMBER));
		touchDom();
		return std::make_unique<ColorPicker>(attached, std::move(_completionCallback), _initialColor);
	}

	void ColorPicker::setColorBySaturationGradient(const Rml::Event& _event)
	{
		const auto pos = m_saturationGradient->GetAbsoluteOffset(Rml::BoxArea::Content);
		const auto size = m_saturationGradient->GetBox().GetSize(Rml::BoxArea::Content);
		if (size.x <= 0.0f || size.y <= 0.0f)
			return;
		const auto mouse = helper::getMousePos(_event);
		const auto s = std::clamp((mouse.x - pos.x) / size.x, 0.0f, 1.0f);
		const auto b = 1.0f - std::clamp((mouse.y - pos.y) / size.y, 0.0f, 1.0f);
		float h, ss, bb;
		toHsb(m_currentColor, h, ss, bb);
		setColor(fromHsv(h, s, b));
	}

	void ColorPicker::paint()
	{
		for (size_t c = 0; c < m_channelGradients.size(); ++c)
		{
			if (!m_channelGradients[c])
				continue;
			auto from = m_currentColor, to = m_currentColor;
			from[c] = 0;
			to[c] = 255;
			m_channelGradients[c]->SetProperty("decorator", "horizontal-gradient(" + hex(from) + " " + hex(to) + ")");
		}
		if (m_saturationGradient)
		{
			float h, s, b;
			toHsb(m_currentColor, h, s, b);
			m_saturationGradient->SetProperty("decorator", "horizontal-gradient(#FFFFFF " + hex(fromHsv(h, 1, 1)) +
				"), vertical-gradient(#00000000 #000000FF)");
		}
		touchDom();
	}

	void ColorPicker::setColor(const Rml::Colourb& _color)
	{
		if (m_currentColor == _color || m_changingColor)
			return;
		m_changingColor = true;
		m_currentColor = _color;

		for (size_t c = 0; c < m_channelTexts.size(); ++c)
		{
			const auto s = std::to_string(_color[c]);
			if (m_channelTexts[c]) m_channelTexts[c]->SetValue(s);
			if (m_channelSliders[c]) m_channelSliders[c]->SetValue(s);
		}
		setColorText(m_textColorNew, _color);
		paint();

		float h, s, b;
		toHsb(_color, h, s, b);
		if (m_hueSlider)
			m_hueSlider->SetValue(std::to_string(static_cast<int>(h * 255.0f)));
		if (m_saturationGradient && m_saturationPointer)
		{
			auto size = m_saturationGradient->GetBox().GetSize(Rml::BoxArea::Content);
			size -= m_saturationPointer->GetBox().GetSize(Rml::BoxArea::Content);
			m_saturationPointer->SetProperty(Rml::PropertyId::Left, Rml::Property(size.x * s, Rml::Unit::PX));
			m_saturationPointer->SetProperty(Rml::PropertyId::Top, Rml::Property(size.y * (1.0f - b), Rml::Unit::PX));
		}
		m_changingColor = false;
	}

	void ColorPicker::close(const bool _confirmNewColor) const
	{
		m_completionCallback(_confirmNewColor, _confirmNewColor ? m_currentColor : m_initialColor);
	}
}
