#pragma once

// Pulp counterpart of juceRmlUi/MetalContext.h.
//
// Same class name, listener protocol and render-thread model as upstream, so
// that RenderInterface_Metal and the component code drive it the same way.
// Upstream embeds a display-only NSView in a framework component; this one draws
// into Pulp's native surface (pulp::native::MetalSurface) in its
// client-presents mode: the surface hands out raw drawables and the renderer
// commits and presents them itself. The surface's drawable size is set here,
// from the main thread, between frames (DrawableSizing::client), and the
// surface's two-phase teardown joins the render thread before the layer goes.
// No display link: pacing stays with the repaint requests, as upstream.

#ifdef __APPLE__

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace pulp::native
{
	class MetalSurface;
	class MetalDrawable;
}

namespace juceRmlUi
{
	class MetalContext
	{
	public:
		class Listener
		{
		public:
			virtual ~Listener() = default;
			virtual void metalContextCreated(MetalContext&) = 0;
			virtual void renderMetal(MetalContext&) = 0;
			virtual void metalContextClosing(MetalContext&) = 0;
		};

		MetalContext();
		~MetalContext();

		MetalContext(const MetalContext&) = delete;
		MetalContext(MetalContext&&) = delete;
		MetalContext& operator=(const MetalContext&) = delete;
		MetalContext& operator=(MetalContext&&) = delete;

		// False when the system has no Metal device; nothing else works then.
		bool isValid() const { return m_surface != nullptr; }

		void setListener(Listener* _listener);

		// Adds the surface to _parentView (NSView*) and starts the render thread. Upstream
		// takes a the framework's Component type here. The view fills the parent and follows its size.
		bool attachTo(void* _parentView);
		// Stops the render thread's frames, then removes the surface view. Main thread. The thread's last step, the
		// listener's metalContextClosing (releasing the renderer's GPU objects, which costs a driver call per object), is
		// not waited for: it finishes in the background, and waitForTeardown(), attachTo() and the destructor wait
		// for it. Everything the surface and its drawables need is finished before this returns.
		void detach();
		// The parent view is already gone: stop rendering without touching it. Main thread. Same as detach() for the
		// render thread's last step.
		void invalidate();
		// Waits until the render thread of an earlier detach() or invalidate() has finished metalContextClosing.
		// Main thread; returns at once when none is pending. Whoever owns what the listener touches while closing
		// calls this before destroying it.
		void waitForTeardown();

		void triggerRepaint();
		// A frame that could not be drawn yet (no drawable, no renderer) is tried again in a frame time. Render thread,
		// from renderMetal. Without a request the render thread has no frame to draw and sleeps (IdleWakeMs).
		void retryFrame() { m_retryRequested = true; }
		void setContinuousRepainting(bool _enabled);
		// Reads the surface geometry and sets the drawable size to match. Main thread only;
		// the render thread just consumes the result.
		void updateDrawableSize();
		// The view's size in points as the editor set it, which the drawable follows at once; the surface's own
		// geometry snapshot can trail a resize by several frames. Zero: the geometry's size. Main thread.
		void setViewSize(double _width, double _height);

		double getRenderingScale() const;
		int getViewportWidth() const;
		int getViewportHeight() const;

		// id<MTLDevice> as void*
		void* getDevice() const;
		// id<CAMetalDrawable> as void*, held by this context until the next call or until
		// the render thread ends. Render thread.
		void* nextDrawable();
		// MTLPixelFormat as uint
		unsigned long getPixelFormat() const;

		// The window exists, is visible, not minimized and not occluded. Main thread.
		bool isOnScreen() const;
		bool isAttached() const { return m_attached; }
		// The refresh rate in Hz of the screen the view's window is on now (read at each call, so a window moved to
		// another screen is followed), 60 without a window or screen. Main thread.
		double displayRefreshRate() const;

		pulp::native::MetalSurface* getSurface() const { return m_surface.get(); }

		// How long the render thread sleeps with nothing requested; it still wakes then as a safety net, and on every
		// triggerRepaint at once. A pending retry (retryFrame) shortens the sleep to RetryMs.
		static constexpr int IdleWakeMs = 250;
		static constexpr int RetryMs = 16;

		// renderMetal() calls so far, for tests.
		uint64_t getRenderCount() const { return m_renderCount; }

		// true once the render thread has been told to stop
		bool stopping() const { return m_shouldExit.load(std::memory_order_acquire); }

	private:
		void renderLoop();
		void stopRenderThread();

		std::unique_ptr<pulp::native::MetalSurface> m_surface;
		std::unique_ptr<pulp::native::MetalDrawable> m_drawable;	// render thread only

		Listener* m_listener = nullptr;

		std::unique_ptr<std::thread> m_renderThread;
		// A render thread whose frames are over and that is still inside metalContextClosing; joined by waitForTeardown
		std::unique_ptr<std::thread> m_retiringThread;
		// Set by the render thread once its frames and its drawable are finished with (before metalContextClosing)
		bool m_framesDone = false;
		std::condition_variable m_framesDoneCV;
		std::mutex m_framesDoneMutex;
		std::atomic<bool> m_shouldExit{false};
		std::atomic<bool> m_repaintRequested{false};
		std::atomic<bool> m_continuousRepainting{false};
		std::atomic<bool> m_retryRequested{false};
		std::condition_variable m_renderCV;
		std::mutex m_renderMutex;

		std::atomic<int> m_viewportWidth{0};
		std::atomic<int> m_viewportHeight{0};
		std::atomic<double> m_renderingScale{1.0};
		double m_viewWidth = 0.0, m_viewHeight = 0.0;	// main thread
		std::atomic<uint64_t> m_renderCount{0};

		bool m_attached = false;
		bool m_contextCreated = false;
	};
}

#endif
