#include "editorWindowPulp.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"

#include "juceRmlUi/juceRmlComponent.h"

#include "editorScreen.h"
#include "pulpMessageBox.h"

#include <algorithm>
#include <cmath>

namespace pluginLib { void rebindMainThreadQueues(); }

namespace jucePluginEditorLib
{
	EditorWindowPulp::EditorWindowPulp(Processor& _processor)
		: m_state(_processor.getOrCreateEditorState())
		, m_layout(m_state, _processor.getConfig())
	{
		m_state.evSkinLoaded = [this](juceRmlUi::RmlComponent* _component)
		{
			setUiRoot(_component);
		};

		m_state.evSetGuiScale = [this](const int _scale)
		{
			if (m_hasUiRoot && m_layout.hasSkinSize())
			{
				m_userResized = true;
				applyChange(m_layout.setGuiScale(static_cast<float>(_scale), m_size));
			}
		};

		m_state.evSkinSizeChanged = [this]
		{
			if (!m_hasUiRoot)
				return;
			const auto size = m_layout.onSkinSizeChanged(m_size);
			setSize(size);
		};

		m_state.evFreeWindowSizeRestored = [this]
		{
			if (m_hasUiRoot && m_layout.isFreeWindowMode())
				setSize(m_layout.getRestoredFreeWindowSize());
		};

		setUiRoot(m_state.getUiRoot());
	}

	EditorWindowPulp::~EditorWindowPulp()
	{
		m_state.evSetGuiScale = [](int){};
		m_state.evSkinSizeChanged = []{};
		m_state.evFreeWindowSizeRestored = []{};
		m_state.evSkinLoaded = [](juceRmlUi::RmlComponent*){};

		detach();

		// an invalidated editor view is final: the next window gets a new editor, built from the same skin (the editor
		// keeps its per-instance settings across the reload)
		if (m_invalidated)
			m_state.loadSkin(m_state.getCurrentSkin());
	}

	bool EditorWindowPulp::attach(void* _parentView)
	{
		if (m_invalidated)
			return false;
		detach();
		m_parentView = _parentView;

		auto* rml = m_layout.getRmlComponent();
		if (!rml || !_parentView)
			return false;

#if !defined(__APPLE__)
		// the host lends its run loop only while a view has its frame, which is after the processor was made: whatever
		// the processor's queues were asked to run on the main thread meanwhile (the firmware selector's update when the
		// device came up on an audio thread) runs now
		pluginLib::rebindMainThreadQueues();
#endif
				m_attached = rml->attach(_parentView);
		if (m_attached)
		{
			rml->setSize(m_size.width, m_size.height);
			// the user resizes the window from its bottom-right corner, as in the framework window: the size follows the drag
			// within the limits and, in the fixed window mode, at the skin's aspect ratio, and the host is asked for it
			rml->setCornerResizer(CornerResizerSize, [this](const juceRmlUi::RmlComponent::CornerResize _phase, const double _dx, const double _dy)
			{
				if (_phase == juceRmlUi::RmlComponent::CornerResize::Begin)
				{
					m_userResized = true;
					m_cornerDragStart = m_size;
					return;
				}
				// letting go asks for nothing, as the original framework's corner does nothing on mouse-up: the release's position can
				// differ from the last drag's by the view's own resize, and a request then would step the window back
				if (_phase == juceRmlUi::RmlComponent::CornerResize::End)
					return;
				const auto size = cornerDragSize(m_cornerDragStart, _dx, _dy, m_layout.getLimits());
				if ((size.width != m_size.width || size.height != m_size.height) && onRequestSize)
					onRequestSize(size);
			});
			// dialogs that name no parent go to this editor's view
			m_defaultParent = std::make_unique<genericUI::pulpMessageBox::DefaultParent>(rml->getNativeView());
		}
		return m_attached;
	}

	void EditorWindowPulp::detach()
	{
		m_defaultParent.reset();
		if (m_attached)
		{
			if (auto* rml = m_layout.getRmlComponent())
				rml->detach();
		}
		m_attached = false;
	}

	void EditorWindowPulp::invalidate()
	{
		m_defaultParent.reset();
		if (m_attached)
		{
			if (auto* rml = m_layout.getRmlComponent())
				rml->invalidate();
		}
		m_attached = false;
		m_parentView = nullptr;
		m_invalidated = true;
	}

	void EditorWindowPulp::dispatchEvents()
	{
		if (!m_attached)
			return;
		if (auto* rml = m_layout.getRmlComponent())
			rml->dispatchWindowEvents();
	}

	int EditorWindowPulp::windowEventFd() const
	{
		auto* rml = m_attached ? m_layout.getRmlComponent() : nullptr;
		return rml ? rml->getWindowEventFd() : -1;
	}

	WindowSize EditorWindowPulp::constrainHostSize(const WindowSize& _size) const
	{
		const auto& l = m_layout.getLimits();
		auto size = m_layout.constrain(_size);

		// the fixed window mode keeps the skin's aspect ratio: the side that moved least follows the other
		if (l.aspectRatio > 0.0 && size.width > 0 && size.height > 0)
		{
			const auto wFromH = static_cast<int>(std::lround(size.height * l.aspectRatio));
			const auto hFromW = static_cast<int>(std::lround(size.width / l.aspectRatio));
			if (std::abs(size.width - m_size.width) >= std::abs(size.height - m_size.height))
				size.height = hFromW;
			else
				size.width = wFromH;
			size = m_layout.constrain(size);
		}
		return size;
	}

	WindowSize EditorWindowPulp::cornerDragSize(const WindowSize& _start, const double _dx, const double _dy, const EditorWindowLayout::Limits& _limits)
	{
		// the bounds as EditorWindowLayout::constrain applies them: the lower bound wins when they cross
		const auto clamp = [&](const WindowSize& _s) -> WindowSize
		{
			const auto lim = [](const int _min, const int _max, const int _v) { return _v < _min ? _min : (_max < _v ? _max : _v); };
			return {lim(_limits.minWidth, _limits.maxWidth, _s.width), lim(_limits.minHeight, _limits.maxHeight, _s.height)};
		};
		const double a = _limits.aspectRatio;
		if (a <= 0.0)
			return clamp({_start.width + static_cast<int>(std::lround(_dx)), _start.height + static_cast<int>(std::lround(_dy))});
		// the change of width, at the aspect: a drag out (right, down or both) follows the side the pointer moved
		// further, a drag in (left, up or both) likewise, and a drag that moves out on one side and in on the other
		// adds the two. Each piece is linear in the drag and they agree where they meet (one side not moving), so a
		// size never jumps however the pointer wanders, and a drag along one side only follows that side
		const double dyAsWidth = a * _dy;	// the height's travel, in width at the aspect
		const double dw = _dx >= 0.0 && _dy >= 0.0 ? std::max(_dx, dyAsWidth) : _dx <= 0.0 && _dy <= 0.0 ? std::min(_dx, dyAsWidth) : _dx + dyAsWidth;
		// the height from the new width at the aspect, not the start's height plus the change: a start a pixel off the
		// aspect (sizes round to whole pixels) would otherwise carry its error and add the change's rounding to it
		const auto w = _start.width + static_cast<int>(std::lround(dw));
		if (w == _start.width)
			return clamp(_start);
		auto size = clamp({w, static_cast<int>(std::lround(w / a))});
		// a limit that cut one side: the other follows it at the aspect
		const auto wFromH = static_cast<int>(std::lround(size.height * a));
		const auto hFromW = static_cast<int>(std::lround(size.width / a));
		if (std::abs(size.width - wFromH) > 1 && std::abs(size.height - hFromW) > 1)
		{
			if (wFromH < size.width)
				size.width = wFromH;
			else
				size.height = hFromW;
			size = clamp(size);
		}
		return size;
	}

	void EditorWindowPulp::hostResized(const WindowSize& _size)
	{
		hostResized(_size, false);
	}

	void EditorWindowPulp::hostResized(const WindowSize& _size, const bool _fitted)
	{
		m_size = _size;
		if (auto* rml = m_layout.getRmlComponent(); rml && m_attached)
			rml->setSize(_size.width, _size.height);
		if (m_hasUiRoot)
			m_layout.resized(_size, _fitted);
	}

	void EditorWindowPulp::setUiRoot(juceRmlUi::RmlComponent* _component)
	{
		const bool wasAttached = m_attached;
		detach();
		m_hasUiRoot = false;

		if (!_component || !m_layout.hasSkinSize())
			return;

		m_hasUiRoot = true;
		applyChange(m_layout.initFromConfig(m_size));
		// only the first opening is fitted: a later skin change, a scale the user chose and a size the host gives are
		// honoured as they are
		if (!m_fitDone)
		{
			m_fitDone = true;
			fitToScreen();
		}

		if (wasAttached && m_parentView)
			attach(m_parentView);
	}

	namespace
	{
		WindowSize g_screenForTest{0, 0};
	}

#if !defined(__APPLE__)
	// Windows and Linux: the work area of the monitor the host's view is on (the primary one before it is attached);
	// {0, 0} where the system cannot say, and then nothing is fitted
	WindowSize EditorWindowPulp::visibleScreenSize()
	{
		const auto a = screen::platformWorkArea(nullptr);
		return {a.width, a.height};
	}
#endif

	void EditorWindowPulp::setVisibleScreenSizeForTest(const WindowSize& _size)
	{
		g_screenForTest = _size;
	}

	WindowSize EditorWindowPulp::screenForFit() const
	{
		if (g_screenForTest.width == NoScreenForTest.width && g_screenForTest.height == NoScreenForTest.height)
			return UnknownScreenSize;
		if (g_screenForTest.width > 0 && g_screenForTest.height > 0)
			return g_screenForTest;
		auto real = visibleScreenSize();
#if !defined(__APPLE__)
		// the monitor the host's view is on, once attached
		if (m_parentView)
		{
			const auto a = screen::platformWorkArea(m_parentView);
			if (a.width > 0 && a.height > 0)
				real = {a.width, a.height};
		}
#endif
		return real.width > 0 && real.height > 0 ? real : UnknownScreenSize;
	}

	WindowSize EditorWindowPulp::fitArea(const WindowSize& _screen)
	{
		return {std::min(_screen.width - ScreenMarginWidth, _screen.width * ScreenFitPercent / 100),
			std::min(_screen.height - ScreenMarginHeight, _screen.height * ScreenFitPercent / 100)};
	}

	WindowSize EditorWindowPulp::fittedToScreen(const WindowSize& _size) const
	{
		const auto area = fitArea(screenForFit());
		const int maxW = area.width, maxH = area.height;
		if (maxW <= 0 || maxH <= 0 || _size.width <= 0 || _size.height <= 0 || (_size.width <= maxW && _size.height <= maxH))
			return _size;
		const double k = std::min(static_cast<double>(maxW) / _size.width, static_cast<double>(maxH) / _size.height);
		WindowSize fitted{static_cast<int>(std::floor(_size.width * k)), static_cast<int>(std::floor(_size.height * k))};
		// at the skin's aspect: the height from the fitted width, rounded, or the width from the height where that
		// rounds past the screen; flooring both sides apart drifts a pixel and a half off the aspect
		if (const double aspect = m_layout.getLimits().aspectRatio; aspect > 0.0)
		{
			fitted.height = static_cast<int>(std::lround(fitted.width / aspect));
			if (fitted.height > maxH)
			{
				fitted.height = maxH;
				fitted.width = std::min(maxW, static_cast<int>(std::lround(maxH * aspect)));
			}
		}
		return m_layout.constrain(fitted);
	}

	void EditorWindowPulp::fitToScreen()
	{
		const auto fitted = fittedToScreen(m_size);
		if (fitted.width == m_size.width && fitted.height == m_size.height)
			return;
		// the fitted size is for this screen only: the layout takes it without storing the scale or free window size
		// it produces, so the user's choice stays saved and a larger screen opens at it again
		setSize(fitted, true);
	}

	void EditorWindowPulp::applyChange(const EditorWindowLayout::Change& _change)
	{
		setSize(_change.size);
		if (_change.scaleToSave > 0.0f)
			m_layout.saveGuiScale(_change.scaleToSave);
	}

	void EditorWindowPulp::setSize(const WindowSize& _size, const bool _fitted)
	{
		if (_size.width == m_size.width && _size.height == m_size.height)
			return;

		// The framework window resizes itself and then runs resized(); here the host owns the view, so the size is
		// asked for and taken at once, and a host that gives another one answers with hostResized
		hostResized(_size, _fitted);
		if (onRequestSize)
			onRequestSize(_size);
	}
}
