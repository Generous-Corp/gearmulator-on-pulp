#include "rmlColorPicker.h"

#include "rmlHelper.h"
#include "rmlCanvasGraphics.h"

#include "rmlElemCanvas.h"
#include "rmlEventListener.h"
#include "Core/Template.h"
#include "Core/TemplateCache.h"

#include "RmlUi/Core/CoreInstance.h"
#include "RmlUi/Core/ElementDocument.h"

#include "RmlUi/Core/Elements/ElementFormControlInput.h"

namespace juceRmlUi
{
	namespace
	{
		uint32_t toArgb(const Rml::Colourb& _color)
		{
			return helper::toARGB(_color);
		}

		void setColorText(Rml::Element* _elem, const Rml::Colourb& _color)
		{
			const auto colorString = "#" + canvasColour::toDisplayString(toArgb(_color), false);
			_elem->SetInnerRML(colorString);
			_elem->SetProperty("background-color", colorString);

			const auto grey = static_cast<int>(_color.red) + static_cast<int>(_color.green) + static_cast<int>(_color.blue);

			if (grey < 128 * 3)
			{
				_elem->SetProperty("color", "white");
			}
			else
			{
				_elem->SetProperty("color", "black");
			}
		}
	}

	ColorPicker::ColorPicker(Rml::Element* _root, CompletionCallback&& _completionCallback, const Rml::Colourb& _initialColor)
	: m_root(_root)
	, m_initialColor(_initialColor)
	, m_completionCallback(std::move(_completionCallback))
	{
		using namespace juceRmlUi::helper;

		m_channelGradients[0] = findChildT<ElemCanvas>(_root, "gradientR");
		m_channelGradients[1] = findChildT<ElemCanvas>(_root, "gradientG");
		m_channelGradients[2] = findChildT<ElemCanvas>(_root, "gradientB");

		m_channelSliders[0] = findChildT<Rml::ElementFormControlInput>(_root, "sliderR");
		m_channelSliders[1] = findChildT<Rml::ElementFormControlInput>(_root, "sliderG");
		m_channelSliders[2] = findChildT<Rml::ElementFormControlInput>(_root, "sliderB");

		m_channelTexts[0] = findChildT<Rml::ElementFormControlInput>(_root, "textR");
		m_channelTexts[1] = findChildT<Rml::ElementFormControlInput>(_root, "textG");
		m_channelTexts[2] = findChildT<Rml::ElementFormControlInput>(_root, "textB");

		m_textColorOld = findChild(_root, "textColorValueOld");
		m_textColorNew = findChild(_root, "textColorValueNew");

		m_hueGradient = findChildT<ElemCanvas>(_root, "gradientHue");
		m_hueSlider = findChildT<Rml::ElementFormControlInput>(_root, "sliderH");

		m_saturationGradient = findChildT<ElemCanvas>(_root, "gradientSaturation");
		m_saturationPointer = findChild(_root, "saturationPointer");

		for (size_t c=0; c<m_channelGradients.size(); ++c)
		{
			m_channelGradients[c]->setRepaintGraphicsCallback([this, c](CanvasGraphics& _graphics) { paintChannelGradient(_graphics, c); });

			EventListener::Add(m_channelSliders[c], Rml::EventId::Change, [this, c](Rml::Event&)
			{
				auto col = m_currentColor;
				col[c] = static_cast<uint8_t>(::atoi(m_channelSliders[c]->GetValue().c_str()));
				setColor(col);
			});

			EventListener::Add(m_channelTexts[c], Rml::EventId::Change, [this, c](Rml::Event&)
			{
				auto col = m_currentColor;
				auto v = ::atoi(m_channelTexts[c]->GetValue().c_str());
				v = std::clamp(v, 0, 255);
				col[c] = static_cast<uint8_t>(v);
				setColor(col);
			});
		}

		m_hueGradient->setRepaintGraphicsCallback([](CanvasGraphics& _graphics) { paintHueGradient(_graphics); });

		EventListener::Add(m_hueSlider, Rml::EventId::Change, [this](Rml::Event& _event)
		{
			const auto value = m_hueSlider->GetValue();
			float hue = static_cast<float>(::atoi(value.c_str())) / 255.0f;
			const auto col = canvasColour::withHue(toArgb(m_currentColor), hue);
			setColor(helper::fromARGB(col));
		});

		m_saturationGradient->SetProperty(Rml::PropertyId::Drag, Rml::Property(Rml::Style::Drag::Drag));

		EventListener::Add(m_saturationGradient, Rml::EventId::Mousedown, [this](const Rml::Event& _event)
		{
			setColorBySaturationGradient(_event);
		});
		EventListener::Add(m_saturationGradient, Rml::EventId::Drag, [this](const Rml::Event& _event)
		{
			setColorBySaturationGradient(_event);
		});

		m_saturationGradient->setRepaintGraphicsCallback([this](CanvasGraphics& _graphics) { paintSaturationGradient(_graphics); });

		auto* buttonConfirm = findChild(_root, "buttonConfirm");
		EventListener::Add(buttonConfirm, Rml::EventId::Click, [this](Rml::Event&)
		{
			close(true);
		});

		auto* buttonCancel = findChild(_root, "buttonCancel");
		EventListener::Add(buttonCancel, Rml::EventId::Click, [this](Rml::Event&)
		{
			close(false);
		});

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
		r->GetParentNode()->RemoveChild(r);
	}

	std::unique_ptr<ColorPicker> ColorPicker::createFromTemplate(const std::string& _templateName, Rml::Element* _parent, CompletionCallback&& _completionCallback, const Rml::Colourb& _initialColor/* = {255,255,255,255}*/)
	{
		auto* t = _parent->GetCoreInstance().template_cache->GetTemplate(_templateName);

		if (!t)
		{
			Rml::Log::Message(_parent->GetCoreInstance(), Rml::Log::LT_ERROR, "ColorPicker template '%s' not found", _templateName.c_str());
			return nullptr;
		}

		auto elem = _parent->GetOwnerDocument()->CreateElement("div");

		auto* parsedElem = t->ParseTemplate(elem.get());

		if (!parsedElem)
		{
			Rml::Log::Message(_parent->GetCoreInstance(), Rml::Log::LT_ERROR, "ColorPicker template '%s' could not be parsed", _templateName.c_str());
			return nullptr;
		}

		auto* attachedElem = _parent->AppendChild(std::move(elem));

		attachedElem->SetProperty(Rml::PropertyId::ZIndex, Rml::Property(100, Rml::Unit::NUMBER));

		return std::make_unique<ColorPicker>(attachedElem, std::move(_completionCallback), _initialColor);
	}

	void ColorPicker::paintChannelGradient(CanvasGraphics& _graphics, const size_t _channel) const
	{
		auto colorStart = m_currentColor;
		auto colorEnd = m_currentColor;

		colorStart[_channel] = 0;
		colorEnd[_channel] = 255;

		CanvasLinearGradient gradient;
		gradient.x1 = 0.0f;
		gradient.x2 = static_cast<float>(_graphics.getWidth() - 1);
		gradient.stops = {{0.0f, toArgb(colorStart)}, {1.0f, toArgb(colorEnd)}};
		_graphics.setLinearGradient(gradient);

		_graphics.fillAll();
	}

	void ColorPicker::setColorBySaturationGradient(const Rml::Event& _event)
	{
		const auto pos = _event.GetTargetElement()->GetAbsoluteOffset(Rml::BoxArea::Content);
		const auto size = m_saturationGradient->GetBox().GetSize(Rml::BoxArea::Content);
		const auto mousePos = helper::getMousePos(_event);
		const auto x = mousePos.x - pos.x;
		const auto y = mousePos.y - pos.y;
		const auto s = std::clamp(x / static_cast<float>(size.x), 0.0f, 1.0f);
		const auto b = 1.0f - std::clamp(y / static_cast<float>(size.y), 0.0f, 1.0f);
		float h, ss, bb;
		canvasColour::getHSB(toArgb(m_currentColor), h, ss, bb);
		const auto col = canvasColour::fromHSV(h, s, b, 1.0f);
		setColor(helper::fromARGB(col));
	}

	void ColorPicker::paintHueGradient(CanvasGraphics& _graphics)
	{
		for (int y=0; y<_graphics.getHeight(); ++y)
		{
			const auto hue = static_cast<float>(y) / static_cast<float>(_graphics.getHeight());
			const auto color = canvasColour::fromHSV(hue, 1.0f, 1.0f, 1.0f);
			_graphics.setColour(color);
			_graphics.drawLine(0, static_cast<float>(y), static_cast<float>(_graphics.getWidth()), static_cast<float>(y));
		}
	}

	void ColorPicker::paintSaturationGradient(CanvasGraphics& _graphics) const
	{
		float h,s,b;
		canvasColour::getHSB(toArgb(m_currentColor), h, s, b);

		const auto colorTR = canvasColour::fromHSV(h, 1.0f, 1.0f, 1.0f);
		auto channel = [colorTR](const int _shift) { return static_cast<float>((colorTR >> _shift) & 0xff) / 255.0f; };

		const Rml::Colourf colorTRf(channel(16), channel(8), channel(0), channel(24));
		const Rml::Colourf colorTLf(1.0f, 1.0f, 1.0f, 1.0f);

		CanvasImage image;
		image.width = _graphics.getWidth();
		image.height = _graphics.getHeight();
		image.pixels.resize(static_cast<size_t>(image.width) * image.height);

		const auto xInv = 1.0f / static_cast<float>(image.width - 1);
		const auto yInv = 1.0f / static_cast<float>(image.height - 1);

		for (int y = 0; y <image.height; ++y)
		{
			const auto ratioY = 255.0f * (1.0f - static_cast<float>(y) * yInv);

			for (int x = 0; x <image.width; ++x)
			{
				const auto ratioX = static_cast<float>(x) * xInv;

				const auto cr = Rml::Math::Lerp(ratioX, colorTLf.red, colorTRf.red);
				const auto cg = Rml::Math::Lerp(ratioX, colorTLf.green, colorTRf.green);
				const auto cb = Rml::Math::Lerp(ratioX, colorTLf.blue, colorTRf.blue);

				image.pixels[static_cast<size_t>(y) * image.width + x] = 0xff000000u |
					static_cast<uint32_t>(static_cast<uint8_t>(cr * ratioY)) << 16 |
					static_cast<uint32_t>(static_cast<uint8_t>(cg * ratioY)) << 8 |
					static_cast<uint32_t>(static_cast<uint8_t>(cb * ratioY));
			}
		}

		_graphics.writePixels(image);
	}

	void ColorPicker::setColor(const Rml::Colourb& _color)
	{
		if (m_currentColor == _color)
			return;

		if (m_changingColor)
			return;

		m_changingColor = true;

		m_currentColor = _color;

		for (size_t c=0; c<m_channelTexts.size(); ++c)
		{
			const auto s = std::to_string(_color[c]);
			m_channelTexts[c]->SetValue(s);
			m_channelSliders[c]->SetValue(s);
			m_channelGradients[c]->repaint();
		}

		setColorText(m_textColorNew, _color);

		m_saturationGradient->repaint();

		float h,s,b;
		canvasColour::getHSB(toArgb(_color), h, s, b);

		m_hueSlider->SetValue(std::to_string(static_cast<int>(h * 255.0f)));

		auto size = m_saturationGradient->GetBox().GetSize(Rml::BoxArea::Content);
		size -= m_saturationPointer->GetBox().GetSize(Rml::BoxArea::Content);

		m_saturationPointer->SetProperty(Rml::PropertyId::Left, Rml::Property(size.x * s, Rml::Unit::PX));
		m_saturationPointer->SetProperty(Rml::PropertyId::Top, Rml::Property(size.y * (1.0f - b), Rml::Unit::PX));

		m_changingColor = false;
	}

	void ColorPicker::close(const bool _confirmNewColor) const
	{
		m_completionCallback(_confirmNewColor, _confirmNewColor ? m_currentColor : m_initialColor);
	}
}
