#pragma once

// Pulp build: replaces source/framework/framework/juceRmlUi/juceRmlComponent.h.
//
// The upstream RmlComponent is a framework component. The Pulp frontend provides a
// class of the same name and namespace, implemented over Pulp's native surface,
// so that the upstream files that include this header compile unchanged. The
// members below are the upstream public members that do not involve framework
// types, with the same signatures; the framework overrides are gone, and the
// screenshot callback takes a plain image instead of a framework image.

#include <atomic>
#include <cfloat>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "juceRmlComponentConfig.h"
#include "rmlInterfaces.h"
#include "baseLib/event.h"

#include "RmlUi/Core/Types.h"

namespace Rml
{
	class Context;
	class Element;
	class ElementDocument;
}

namespace pulp::native
{
	struct PointerEvent;
	struct WheelEvent;
	struct KeyEvent;
	struct FocusEvent;
	struct DropEvent;
}

namespace juceRmlUi
{
	struct RmlInterfaces;
	struct CanvasFrame;
	class DataProvider;

	// A frame read back from the renderer: BGRA8, top-left origin, rows of width * 4 bytes.
	struct RmlImage
	{
		uint32_t width = 0;
		uint32_t height = 0;
		std::vector<uint8_t> pixels;
	};

	class RmlComponent final
	{
	public:
		enum class Renderer : uint8_t
		{
			None,
			Software,
			Metal,
			Gl3,
		};

		using ScreenshotCallback = std::function<void(const RmlImage&)>;

		baseLib::Event<RmlComponent*> evPreUpdate;
		baseLib::Event<RmlComponent*> evPostUpdate;
		baseLib::Event<RmlComponent*> evFocusLost;
		baseLib::Event<RmlComponent*> evDocumentSizeChanged;

		using ContextCreatedCallback = std::function<void(RmlComponent&, Rml::Context&)>;
		using DocumentLoadFailedCallback = std::function<void(RmlComponent&, Rml::Context&)>;
		using DocumentCreatedCallback = std::function<void(RmlComponent&, Rml::ElementDocument*)>;

		explicit RmlComponent(RmlInterfaces& _interfaces, DataProvider& _dataProvider, std::string _rootRmlFilename, float _contentScale, const ContextCreatedCallback& _contextCreatedCallback, const DocumentLoadFailedCallback& _docLoadFailedCallback, const RmlComponentConfig& _config);
		~RmlComponent();

		RmlComponent(const RmlComponent&) = delete;
		RmlComponent(RmlComponent&&) = delete;
		RmlComponent& operator=(const RmlComponent&) = delete;
		RmlComponent& operator=(RmlComponent&&) = delete;

		RmlInterfaces& getInterfaces() const { return m_rmlInterfaces; }

		Rml::ElementDocument* getDocument() const;
		Rml::Context* getContext() const;

		void addPostFrameCallback(std::function<void()> _callback)
		{
			m_postFrameCallbacks.emplace_back(std::move(_callback));
		}

		bool isOnScreen() const;
		// frames the renderer has drawn since the component was created (tests: frames owed while not on screen)
		uint64_t getRenderedFrameCount() const;
		// frames drawn where nobody sees them, to create a new layout's resources before the host is asked for its size
		uint64_t getWarmFrameCount() const;
		// times the document was updated (RmlUi's Update ran), drawn or not (tests: the pace of an idle or hidden view)
		uint64_t getUpdateCount() const;
		// the drawable size, in pixels, of the last frame presented (0, 0 before the first)
		std::pair<int, int> getPresentedFrameSize() const;
		// the render size, in pixels, of the last frame submitted to the renderer (0, 0 before the first)
		std::pair<int, int> getSubmittedFrameSize() const;
		// called on the render thread after each present with its drawable size in pixels; null removes it
		using PresentObserver = std::function<void(int, int)>;
		void setPresentObserver(PresentObserver _observer);

		// The window's corner resizer, as the framework window's bottom-right corner component: a press within _size points
		// of the bottom-right corner resizes the window instead of reaching the document, with the diagonal cursor
		// while the pointer is over it. _onDrag gets the phase and the drag's offset from the press, in points. 0: none.
		enum class CornerResize { Begin, Drag, End };
		void setCornerResizer(int _size, std::function<void(CornerResize, double _dx, double _dy)> _onDrag);

		Rml::Vector2i getDocumentSize() const { return m_documentSize; }

		bool isFreeWindowMode() const { return m_freeWindowMode; }
		void setFreeWindowScale(float _scale);
		Rml::Vector2f getMinimumDocumentSize() const { return m_minimumDocumentSize; }
		Rml::Vector2f getMaximumDocumentSize() const { return m_maximumDocumentSize; }

		void resize(int _width, int _height);

		static void requestUpdate(const Rml::Element* _elem);

		static RmlComponent* fromElement(const Rml::Element* _element);

		// whether Shift is held, as of the last input this component translated
		bool isShiftDown() const;

		void enqueueUpdate();
		// Stops the render thread, for an owner that takes the element tree apart before it destroys this component
		void stopRendering();
		// the other frontend draws a few frames more after an update; this one draws until the content settles
		void enqueueUpdate(uint32_t /*_followUpFrames*/) { enqueueUpdate(); }

		// the cached presentation of a blinking canvas, a Metal-panel optimisation of the other frontend: none here
		CanvasFrame* getMetalCanvasFrame() const { return nullptr; }
		bool presentCanvasPhase(uintptr_t /*_texture*/) { return false; }
		void onRendererChanged() const;

		void enableDebugger(bool _enable);

		bool takeScreenshot(const ScreenshotCallback& _callback);

		bool supportsPowerOfTwo() const;
		uint32_t getMaximumTextureSize() const;
		uint32_t getValidTextureSize(uint32_t _size) const;

		Rml::Element* getLastElementByGetComponentAt() const;

		Renderer getRenderer() const;

		// ---- Pulp host side. Upstream gets these from its framework component and peer.

		// Attach to the host's view (NSView*, HWND, X Window; the editor's native parent) and start rendering.
		bool attach(void* _parentView);
		// Stop rendering and remove the surface. Main thread.
		void detach();
		// The parent view is gone or going: stop rendering and drop it without touching it (the surface view is
		// not removed from the parent). Final: the component does not attach again (the SDK surface refuses it),
		// so it is destroyed next. Main thread.
		void invalidate();

		// The editor's size in logical points (upstream: the component bounds).
		void setSize(int _width, int _height);
		int getWidth() const;
		int getHeight() const;

		// Device pixels per logical point (upstream: getOpenGLRenderingScale()).
		float getOpenGLRenderingScale() const;

		// The surface's view (NSView*), null when not attached.
		void* getNativeView() const;

		// A window system that needs its events pumped (X11) names a descriptor that turns readable when there is work
		// (-1: none) and does the work in dispatchWindowEvents(), which never blocks. Main thread. No-ops elsewhere.
		int getWindowEventFd() const;
		void dispatchWindowEvents();

		// Upstream calls these from the framework component; the Pulp editor calls them
		// from the native surface's events.
		void visibilityChanged();
		void resized();

		// Input from the native surface, translated the way upstream translates the original framework's
		// mouse, wheel, key and focus callbacks. attach() routes the surface's events here;
		// tests call them directly.
		void onPointer(const pulp::native::PointerEvent& _event);
		void onWheel(const pulp::native::WheelEvent& _event);
		bool onKey(const pulp::native::KeyEvent& _event);
		void onText(const std::string& _text);
		void onFocus(bool _focused);
		// a file drag from outside (the surface's drop events): accepted everywhere, as upstream's RmlDrag accepts
		// every file drag; the document's drop targets decide what to do with the files
		bool onFileDrag(const pulp::native::DropEvent& _event);
		bool hasKeyboardFocus() const;
		// What the surface holds the keyboard for: 0 the host keeps it, 1 keys (a focused control: a key the editor
		// declines goes on to the host), 2 text entry (a field has focus; a declined key becomes text). It follows the
		// document's focus, so an editor with nothing focused leaves the host's keys (Musical Typing) alone.
		int keyboardHold() const;
		// Editor shortcut keys: while the user has clicked into the editor and nothing in the document holds focus, the
		// surface holds the keyboard for keys and offers a plain key press (no Shift, Control, Option or Command, no pointer
		// button down) to this callback first. It returns true when it acted on the key; every other key, and a key it
		// declines, goes on to the host as before. Unset (the default), the host keeps the keyboard until something takes focus.
		void setShortcutKeys(std::function<bool(const pulp::native::KeyEvent&)> _shortcut);

	private:
		friend struct RmlComponentImpl;
		std::unique_ptr<struct RmlComponentImpl> m_impl;

		RmlInterfaces& m_rmlInterfaces;
		std::vector<std::function<void()>> m_postFrameCallbacks;

		Rml::Vector2i m_documentSize{0, 0};
		bool m_freeWindowMode = false;
		Rml::Vector2f m_minimumDocumentSize{0, 0};
		Rml::Vector2f m_maximumDocumentSize{FLT_MAX, FLT_MAX};
	};
}
