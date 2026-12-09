#pragma once

// The Pulp build's editor window (the original build's is jucePluginEditorLib/pluginEditorWindow.cpp): it shows the
// processor's editor state in a host view. Size and scale come from the shared EditorWindowLayout, so the skin
// opens and resizes at the sizes the original build uses. The host owns the view: the window asks it for a size
// through onRequestSize and is told the size the host gave through hostResized.
//
// Main thread only. Destroy it before the processor; it leaves the editor state (and the editor) alive, as the
// Framework window does, so a reopened window shows the same editor.

#include "jucePluginEditorLib/editorWindowLayout.h"

#include <functional>
#include <memory>

namespace genericUI::pulpMessageBox
{
	class DefaultParent;
}

namespace jucePluginEditorLib
{
	class Processor;
	class PluginEditorState;

	class EditorWindowPulp
	{
	public:
		explicit EditorWindowPulp(Processor& _processor);
		~EditorWindowPulp();

		EditorWindowPulp(const EditorWindowPulp&) = delete;
		EditorWindowPulp& operator=(const EditorWindowPulp&) = delete;

		// the host's view (an NSView* on macOS); the skin renders into it. False if there is no skin to show
		bool attach(void* _parentView);
		void detach();
		// the host's view is gone or going: release it without touching it (no removal from the parent). Final: the
		// window does not attach again; the host destroys it next, and the next window gets a new editor
		void invalidate();
		bool isAttached() const { return m_attached; }
		bool isInvalidated() const { return m_invalidated; }
		// Pump the window system's events (X11: input and the host window's size); a no-op where the surface delivers its
		// own. Main thread, from the host's idle tick or when windowEventFd() turns readable (-1: no descriptor)
		void dispatchEvents();
		int windowEventFd() const;

		// the window's current size in logical points, and its limits
		WindowSize getSize() const { return m_size; }
		const EditorWindowLayout::Limits& getLimits() const { return m_layout.getLimits(); }
		// a size the host proposes, within the limits and, in the fixed window mode, at the skin's aspect ratio
		WindowSize constrainHostSize(const WindowSize& _size) const;

		// the host gave the view this size
		void hostResized(const WindowSize& _size);

		// the window wants this size; the host answers with hostResized
		std::function<void(const WindowSize&)> onRequestSize;

		// the bottom-right corner resizer's size in points: the area of the grip the skins draw there, which the framework
		// window's corner component makes the user's resize handle
		static constexpr int CornerResizerSize = 20;

		// The size a drag on the corner resizer asks for: the size when the drag began plus the pointer's travel since,
		// within the limits and, with an aspect ratio, at the aspect. With an aspect, a drag out (right, down or both)
		// follows the side the pointer moved further, a drag in likewise, and a drag out on one side and in on the
		// other adds the two. It depends on the drag alone, never on the size the previous step gave: choosing the
		// side that drives from the change since the previous step swaps that side from step to step on any drag
		// that is not along the aspect's diagonal, and the size jumps back and forth by the gap between the two
		static WindowSize cornerDragSize(const WindowSize& _start, double _dx, double _dy, const EditorWindowLayout::Limits& _limits);

		// The window opens within the fit area of the main screen's usable area (its visible frame: no menu bar or
		// Dock): at most ScreenFitPercent of each side, and at least the margins less, which leaves the host's window
		// frame and its header and footer on screen. A larger default or saved size is scaled down into it at the
		// skin's aspect. visibleScreenSize() is the usable area in points, {0, 0} when this process sees no screen (a
		// host process without window server access): the fit then assumes UnknownScreenSize, a 13-inch laptop's, so
		// the editor never opens past a screen it cannot measure. A test sets the screen ({0, 0}: the real one;
		// NoScreenForTest: none visible)
		static constexpr int ScreenMarginWidth = 40;
		static constexpr int ScreenMarginHeight = 80;
		static constexpr int ScreenFitPercent = 85;
		static constexpr WindowSize UnknownScreenSize{1440, 875};
		static constexpr WindowSize NoScreenForTest{-1, -1};
		static WindowSize visibleScreenSize();
		static void setVisibleScreenSizeForTest(const WindowSize& _size);
		// the usable area the fit uses: a test's, the real one, or UnknownScreenSize
		WindowSize screenForFit() const;
		// the area a window opens within on a screen with this usable area
		static WindowSize fitArea(const WindowSize& _screen);

		// _size, when either side is larger than the fit area, scaled down into it at the skin's aspect; else _size
		WindowSize fittedToScreen(const WindowSize& _size) const;
		// the host gave the view a size the fit chose (an opening, or a host asked back to the fit): taken as hostResized
		// takes one, without storing the scale or free window size it produces
		void hostResizedFitted(const WindowSize& _size) { hostResized(_size, true); }
		// the user resized the window since it opened: the corner resizer, or a GUI scale
		bool userResized() const { return m_userResized; }

		PluginEditorState& getState() const { return m_state; }

	private:
		void setUiRoot(juceRmlUi::RmlComponent* _component);
		void applyChange(const EditorWindowLayout::Change& _change);
		void setSize(const WindowSize& _size, bool _fitted = false);
		void hostResized(const WindowSize& _size, bool _fitted);
		void fitToScreen();

		PluginEditorState& m_state;
		EditorWindowLayout m_layout;
		WindowSize m_size;
		WindowSize m_cornerDragStart;	// the size when a drag on the corner resizer began
		void* m_parentView = nullptr;
		bool m_attached = false;
		bool m_invalidated = false;
		bool m_hasUiRoot = false;
		bool m_fitDone = false;
		bool m_userResized = false;
		std::unique_ptr<genericUI::pulpMessageBox::DefaultParent> m_defaultParent;
	};
}
