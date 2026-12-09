#pragma once

#include <cstdint>

#include "baseLib/event.h"

namespace juceRmlUi
{
	class RmlComponent;
}

namespace Rml
{
	class Element;
}

namespace jucePluginEditorLib
{
	// RmlUi ultimately composites opacity into an 8-bit render target. Keeping a
	// higher precision value here can schedule a complete editor redraw even
	// though the resulting pixels cannot change. Quantize before comparing so
	// animated LEDs only invalidate when a rendered channel can change.
	constexpr float quantizeLedOpacity(const float _value) noexcept
	{
		const auto clamped = _value < 0.0f ? 0.0f : (_value > 1.0f ? 1.0f : _value);
		const auto level = static_cast<std::uint32_t>(clamped * 255.0f + 0.5f);
		return static_cast<float>(level) / 255.0f;
	}

	static_assert(quantizeLedOpacity(0.0f) == 0.0f);
	static_assert(quantizeLedOpacity(1.0f) == 1.0f);
	static_assert(quantizeLedOpacity(0.501f) == (128.0f / 255.0f));

	class Editor;

	class Led
	{
	public:
		using SourceCallback = std::function<float()>;

		Led(const Editor& _editor, Rml::Element* _targetAlpha, Rml::Element* _targetInvAlpha = nullptr);

		void setValue(float _v);

		void setSourceCallback(SourceCallback&& _func);

	private:
		void repaint() const;

		const Editor& m_editor;

		Rml::Element* m_targetAlpha;
		Rml::Element* m_targetInvAlpha;

		float m_value = -1.0f;

		SourceCallback m_sourceCallback;

		baseLib::EventListener<juceRmlUi::RmlComponent*> m_onPreUpdate;
		baseLib::EventListener<juceRmlUi::RmlComponent*> m_onPostUpdate;
	};
}
