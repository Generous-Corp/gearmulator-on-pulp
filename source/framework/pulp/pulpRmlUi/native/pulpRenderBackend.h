#pragma once

// The seam between the RmlUi editor component (pulpRmlComponent.cpp, platform-neutral) and the renderer that draws
// its frames: Metal on Pulp's native surface (pulpMetalBackend.mm), OpenGL 3 with RmlUi's GL3 renderer
// (pulpGl3Backend.cpp), or none. A backend owns the surface or context and a render thread with upstream's model: the
// component asks for a repaint, the render thread calls the listener's render(), and the listener replays the renderer
// proxy's command list between beginFrame() and endFrame().
//
// Threads: the listener's created() and render() run on the backend's render thread, closing() on the main thread while
// the render thread is being stopped. Everything else runs on the main thread unless stated.

#include "juceRmlUi/rmlRendererProxy.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#if GM_PULP_NATIVE_SURFACE
#include <pulp/native/input.hpp>
#include <pulp/native/surface.hpp>
#endif

namespace Rml
{
	class CoreInstance;
	class RenderInterface;
}

namespace juceRmlUi
{
	struct RmlImage;

	class RenderBackend
	{
	public:
		enum class Kind : uint8_t
		{
			Metal,
			Gl3,
		};

		class Listener
		{
		public:
			virtual ~Listener() = default;
			virtual void backendCreated(RenderBackend&) = 0;
			virtual void renderBackend(RenderBackend&) = 0;
			virtual void backendClosing(RenderBackend&) = 0;
		};

		virtual ~RenderBackend() = default;

		virtual Kind kind() const = 0;
		virtual void setListener(Listener* _listener) = 0;

		// Adds the backend's view to the host's (NSView*, HWND, X Window as a pointer) and starts the render thread. An
		// offscreen backend takes null and has no view.
		virtual bool attachTo(void* _parent) = 0;
		virtual void detach() = 0;
		// The parent is gone: stop rendering without touching it.
		virtual void invalidate() = 0;
		// Main thread. A backend whose render thread finishes its last step (backendClosing) after detach() or
		// invalidate() has returned waits here until it has; the owner of what backendClosing touches calls this before
		// destroying it. Returns at once where detach() already waits for everything.
		virtual void waitForTeardown() {}
		// true once detach() has started to stop the render thread: what the render thread waits for may be given up
		virtual bool stopping() const { return false; }

		virtual void triggerRepaint() = 0;
		virtual void updateDrawableSize() = 0;
		virtual void setViewSize(double _width, double _height) = 0;

		virtual double getRenderingScale() const = 0;
		virtual bool isOnScreen() const = 0;
		// The size of the frame being rendered, in pixels. Render thread.
		virtual int getViewportWidth() const = 0;
		virtual int getViewportHeight() const = 0;

		// ---- the renderer (render thread)

		// The render interface for this backend's device or context; null when it cannot be made. Logs the renderer line
		// the A/B harness reads (logRenderer), and may set the proxy's texture parameters.
		virtual std::unique_ptr<Rml::RenderInterface> createRenderInterface(Rml::CoreInstance& _core, RendererProxy& _proxy, int _frameCap) = 0;
		virtual RendererProxy::RendererConfig rendererConfig() const = 0;
		// The GL version the component's advancedrenderer theme switch reads (as upstream; Metal reports the minimum).
		virtual uint32_t glVersion() const = 0;

		// Before the access lock: take what the frame draws into (a drawable; the context made current). False: no frame.
		virtual bool acquireFrame() = 0;
		// A frame drawn where nobody sees it, instead of acquireFrame(): the next drawFrame() draws into a drawable of this
		// size that is not shown, so the resources of a new layout exist before the host is asked for its size. Render
		// thread. False: not supported, or no drawable.
		virtual bool supportsWarmFrames() const { return false; }
		virtual bool acquireWarmFrame(int /*_width*/, int /*_height*/) { return false; }
		// Inside the access lock: begin, replay (the proxy's command list; true while more remains), end. With _readback, the frame is also read
		// back into it (BGRA8, premultiplied, top-left origin); false when that failed.
		virtual bool drawFrame(Rml::RenderInterface& _renderer, int _width, int _height, const std::function<bool()>& _replay, RmlImage* _readback) = 0;
		// Render thread: the frame just handed over drew nothing; ask for it again soon. No-op where the backend has no
		// retry of its own.
		virtual void retryFrame() {}
		// The display's refresh rate, for the idle editor's pacing; 60 where the backend does not know it.
		virtual double displayRefreshRate() const { return 60.0; }
		// Main thread. A backend whose window system needs its events pumped (X11) says which file descriptor turns
		// readable when there is work (-1: none) and does the work in dispatchEvents(), which never blocks; both are
		// no-ops where the surface delivers its own events (Metal) or has no input (offscreen).
		virtual int eventFd() const { return -1; }
		virtual void dispatchEvents() {}

#if GM_PULP_NATIVE_SURFACE
		// ---- the native surface's input, cursor and keyboard (null or no-ops where the backend has no surface)
		virtual bool hasSurface() const = 0;
		virtual void setInputHandler(pulp::native::InputHandler _handler) = 0;
		virtual void setCursor(pulp::native::Cursor _cursor) = 0;
		virtual pulp::native::KeyboardFocus keyboardFocus() const = 0;
		virtual void setKeyboardFocus(pulp::native::KeyboardFocus _focus) = 0;
		// A point in the view (points, top-left origin) on the screen (points, y down), with the view where it is now.
		// False where the backend has no view in a window.
		virtual bool viewPointToScreen(double /*_x*/, double /*_y*/, double& /*_sx*/, double& /*_sy*/) const { return false; }
#endif
		virtual void* nativeView() const = 0;
	};

	// One stable line the A/B harness reads to name the observed backend.
	void logRenderer(const char* _mode, const std::string& _device, uint32_t _textureClamp, uint32_t _deviceMaxTexture, int _frameCap,
		const char* _surface = "client-presents");

	// The backend a new component uses: the platform's default (Metal on macOS, none elsewhere yet) unless a factory is
	// set. A test or capture tool sets one (an offscreen GL3 backend); null restores the default.
	using RenderBackendFactory = std::function<std::unique_ptr<RenderBackend>()>;
	void setRenderBackendFactory(RenderBackendFactory _factory);
	std::unique_ptr<RenderBackend> createDefaultRenderBackend(bool _disableMetal);
}
