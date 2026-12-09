#include "editorWindowLayout.h"

#include "config.h"
#include "pluginEditor.h"

#include "jucePluginLib/parameterrounding.h"

#include "juceRmlUi/juceRmlComponent.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace jucePluginEditorLib
{
	namespace
	{
		// juce::jlimit: the lower bound wins when the bounds cross
		int limit(const int _min, const int _max, const int _value)
		{
			return _value < _min ? _min : (_max < _value ? _max : _value);
		}
	}

	EditorWindowLayout::EditorWindowLayout(PluginEditorState& _state, Config& _config) : m_state(_state), m_config(_config)
	{
	}

	juceRmlUi::RmlComponent* EditorWindowLayout::getRmlComponent() const
	{
		const auto* editor = m_state.getEditor();
		return editor ? editor->getRmlComponent() : nullptr;
	}

	bool EditorWindowLayout::isFreeWindowMode() const
	{
		const auto* rml = getRmlComponent();
		return rml && rml->isFreeWindowMode();
	}

	EditorWindowLayout::Change EditorWindowLayout::initFromConfig(const WindowSize& _current)
	{
		if (!hasSkinSize())
			return {_current};

		// versions before this one did save the minimum, and a config that holds it would keep every window at the minimum
		auto scale = static_cast<float>(m_config.getDoubleValue("scale", 100));

		if (isFreeWindowMode())
		{
			// the minimum of the fixed window mode, the one such a config holds; the skin's own minimum can be its default
			if (const auto s = getSizeForScale(scale); s.width <= m_state.getWidth() / 10 || s.height <= m_state.getHeight() / 10)
				scale = 100.0f;
			m_skinScale = scale / 100.0f * m_state.getRootScale();

			getRmlComponent()->setFreeWindowScale(m_skinScale);
			updateLimits();

			const auto& saved = m_state.getFreeWindowSize();
			return {constrain(saved.isValid() ? saved : getSizeForSkinScale(m_skinScale))};
		}

		updateLimits();

		const auto size = getSizeForScale(scale);
		if (isMinimumSize(size))
			scale = 100.0f;
		return setGuiScale(scale, _current);
	}

	EditorWindowLayout::Change EditorWindowLayout::setGuiScale(const float _percent, const WindowSize& _current)
	{
		if (!hasSkinSize())
			return {_current};

		m_skinScale = _percent / 100.0f * m_state.getRootScale();
		m_fitActive = false;

		WindowSize size;

		if (isFreeWindowMode())
		{
			// zoom: the window keeps its size, the skin gets less or more room in it
			getRmlComponent()->setFreeWindowScale(m_skinScale);
			updateLimits();
			size = constrain(_current);
		}
		else
		{
			size = getSizeForSkinScale(m_skinScale);
		}

		return {size, _percent};
	}

	bool EditorWindowLayout::resized(const WindowSize& _size, const bool _fitted)
	{
		if (!hasSkinSize())
			return false;

		const auto w = _size.width;
		const auto h = _size.height;

		// in the free window mode a new size is more or less room, the scale stays
		if (isFreeWindowMode())
		{
			if (!m_state.resizeEditor(w,h))
				return false;

			// same reason as below for not remembering the minimum
			if (!isMinimumSize(_size) && !_fitted)
				m_state.setFreeWindowSize({w, h});
			return true;
		}

		const auto scaleX = static_cast<float>(w) / static_cast<float>(m_state.getWidth());
		const auto scaleY = static_cast<float>(h) / static_cast<float>(m_state.getHeight());

		// A size that the current scale produces keeps that scale. Taking it from the pixels again would round it, and a
		// skin that changes its own size would then drift by a pixel each time. Any other size is the user's or the host's.
		const auto expected = getSizeForSkinScale(m_skinScale);

		const bool fromScale = std::abs(expected.width - w) <= 1 && std::abs(expected.height - h) <= 1;
		if (!fromScale)
			m_skinScale = std::min(scaleX, scaleY);

		// a size of the user's or the host's is a choice to store; the fit's, and the sizes its scale produces, are not
		if (_fitted)
			m_fitActive = true;
		else if (!fromScale)
			m_fitActive = false;

		if (!m_state.resizeEditor(w,h))
			return false;

		// Any size that is too small ends up at the minimum, and hosts, window managers and display changes ask for those
		// without the user doing anything. A size at the minimum therefore says nothing about the scale the user wants,
		// and remembering it opened every later window at the minimum.
		if (!isMinimumSize(_size) && !m_fitActive)
			saveGuiScale(100.f * m_skinScale / m_state.getRootScale());

		return true;
	}

	WindowSize EditorWindowLayout::onSkinSizeChanged(const WindowSize& _current)
	{
		updateLimits();

		// the skin has new room, from the window or the zoom, or new limits that the window has to respect
		if (isFreeWindowMode())
			return constrain(_current);

		// the skin changed its own size, to fold part of itself away for example, which keeps the scale
		return getSizeForSkinScale(m_skinScale);
	}

	WindowSize EditorWindowLayout::getRestoredFreeWindowSize() const
	{
		return constrain(m_state.getFreeWindowSize());
	}

	void EditorWindowLayout::updateLimits()
	{
		if (!isFreeWindowMode())
		{
			m_limits.minWidth = m_state.getWidth() / 10;
			m_limits.minHeight = m_state.getHeight() / 10;
			m_limits.maxWidth = m_state.getWidth() * 4;
			m_limits.maxHeight = m_state.getHeight() * 4;
			m_limits.aspectRatio = static_cast<double>(m_state.getWidth()) / static_cast<double>(m_state.getHeight());
			return;
		}

		// The limits come from min-width, min-height, max-width and max-height of the body, at the current zoom. Without
		// a minimum it is the one of the fixed window mode, a minimum that hosts and window managers ask for.
		const auto* rml = getRmlComponent();
		const auto minDoc = rml->getMinimumDocumentSize();
		const auto maxDoc = rml->getMaximumDocumentSize();

		constexpr float noMax = 0x3fffffff;

		const auto minW = minDoc.x > 0 ? pluginLib::roundToIntLikeJuce(minDoc.x * m_skinScale) : m_state.getWidth() / 10;
		const auto minH = minDoc.y > 0 ? pluginLib::roundToIntLikeJuce(minDoc.y * m_skinScale) : m_state.getHeight() / 10;
		const auto maxW = pluginLib::roundToIntLikeJuce(std::min(maxDoc.x * m_skinScale, noMax));
		const auto maxH = pluginLib::roundToIntLikeJuce(std::min(maxDoc.y * m_skinScale, noMax));

		m_limits.aspectRatio = 0.0;
		m_limits.minWidth = minW;
		m_limits.minHeight = minH;
		m_limits.maxWidth = std::max(minW, maxW);
		m_limits.maxHeight = std::max(minH, maxH);
	}

	WindowSize EditorWindowLayout::constrain(const WindowSize& _size) const
	{
		return { limit(m_limits.minWidth, m_limits.maxWidth, _size.width),
			limit(m_limits.minHeight, m_limits.maxHeight, _size.height) };
	}

	bool EditorWindowLayout::isMinimumSize(const WindowSize& _size) const
	{
		return _size.width <= m_limits.minWidth || _size.height <= m_limits.minHeight;
	}

	WindowSize EditorWindowLayout::getSizeForScale(const float _percent) const
	{
		return getSizeForSkinScale(_percent / 100.0f * m_state.getRootScale());
	}

	WindowSize EditorWindowLayout::getSizeForSkinScale(const float _scale) const
	{
		return { static_cast<int>(static_cast<float>(m_state.getWidth()) * _scale),
			static_cast<int>(static_cast<float>(m_state.getHeight()) * _scale) };
	}

	void EditorWindowLayout::saveGuiScale(const float _percent) const
	{
		m_config.setValue("scale", static_cast<double>(_percent));
		m_config.saveIfNeeded();
	}
}
