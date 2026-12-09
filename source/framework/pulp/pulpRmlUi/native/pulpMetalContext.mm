#ifdef __APPLE__

#include "pulpMetalContext.h"

#import <AppKit/AppKit.h>

#include <pulp/native/metal_surface.hpp>

#include <cmath>

namespace juceRmlUi
{
	MetalContext::MetalContext()
	{
		pulp::native::MetalSurfaceOptions options;
		options.pixel_format = 80;			// MTLPixelFormatBGRA8Unorm, as upstream
		options.framebuffer_only = false;	// screenshots blit from the drawable
		options.opaque = true;
		options.sizing = pulp::native::DrawableSizing::client;
		m_surface = pulp::native::MetalSurface::create(options);

		if (!m_surface)
			return;

		// The surface calls this on the main thread before its view or layer go away
		// (detach, invalidate, destruction); it must return with the render thread gone.
		m_surface->set_release_handler([this] { stopRenderThread(); });
	}

	MetalContext::~MetalContext()
	{
		detach();
		waitForTeardown();
		// destroying the surface runs the release handler too, which is a no-op by now
		m_surface.reset();
	}

	void MetalContext::setListener(Listener* _listener)
	{
		m_listener = _listener;
	}

	bool MetalContext::attachTo(void* _parentView)
	{
		if (m_attached)
			return true;
		if (!m_surface || !_parentView)
			return false;

		// the render thread of the last detach is still releasing its GPU objects: the new one starts after it
		waitForTeardown();

		if (!m_surface->attach(_parentView))
		{
			NSLog(@"MetalContext::attachTo: the native surface refused the parent view");
			return false;
		}

		NSView* view = (__bridge NSView*)m_surface->view();
		view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
		// While the view changes size, Core Animation shows the last frame until a new one is drawn. The default
		// placement stretches it to the new size, which squashes the whole UI for a moment; pinned to the top left it
		// stays as drawn while the view grows or shrinks below it.
		view.layerContentsPlacement = NSViewLayerContentsPlacementTopLeft;

		m_attached = true;

		updateDrawableSize();

		m_shouldExit = false;
		{
			std::lock_guard lock(m_framesDoneMutex);
			m_framesDone = false;
		}
		m_renderThread = std::make_unique<std::thread>([this] { renderLoop(); });
		return true;
	}

	void MetalContext::detach()
	{
		if (!m_attached)
			return;
		// runs the release handler (stopRenderThread) before the view is removed
		m_surface->detach();
		stopRenderThread();
		m_attached = false;
	}

	void MetalContext::invalidate()
	{
		if (!m_surface)
			return;
		m_surface->invalidate();
		stopRenderThread();
		m_attached = false;
	}

	void MetalContext::stopRenderThread()
	{
		if (!m_renderThread)
			return;

		{
			// under the lock the render thread waits with, so the wake-up cannot fall between its check and its wait
			std::lock_guard lock(m_renderMutex);
			m_shouldExit = true;
		}
		m_renderCV.notify_all();

		// Wait for the end of the frames, not of the thread: past that point it draws nothing and holds no drawable,
		// which is all the surface's teardown needs. What is left (metalContextClosing) runs on in the background.
		{
			std::unique_lock lock(m_framesDoneMutex);
			m_framesDoneCV.wait(lock, [this] { return m_framesDone; });
		}

		waitForTeardown();
		m_retiringThread = std::move(m_renderThread);
	}

	void MetalContext::waitForTeardown()
	{
		if (m_retiringThread && m_retiringThread->joinable())
			m_retiringThread->join();

		m_retiringThread.reset();
	}

	void MetalContext::triggerRepaint()
	{
		{
			std::lock_guard lock(m_renderMutex);
			m_repaintRequested = true;
		}
		m_renderCV.notify_one();
	}

	void MetalContext::setContinuousRepainting(const bool _enabled)
	{
		{
			std::lock_guard lock(m_renderMutex);
			m_continuousRepainting = _enabled;
		}
		if (_enabled)
			m_renderCV.notify_one();
	}

	double MetalContext::getRenderingScale() const
	{
		return m_renderingScale;
	}

	int MetalContext::getViewportWidth() const
	{
		return m_viewportWidth;
	}

	int MetalContext::getViewportHeight() const
	{
		return m_viewportHeight;
	}

	void* MetalContext::getDevice() const
	{
		return m_surface ? m_surface->device() : nullptr;
	}

	void* MetalContext::nextDrawable()
	{
		if (!m_surface)
			return nullptr;
		// The previous drawable was committed and presented by the renderer; let go of it.
		m_drawable = std::make_unique<pulp::native::MetalDrawable>(m_surface->acquire_drawable());
		return *m_drawable ? m_drawable->drawable() : nullptr;
	}

	unsigned long MetalContext::getPixelFormat() const
	{
		return m_surface ? m_surface->pixel_format() : 80;
	}

	bool MetalContext::isOnScreen() const
	{
		if (!m_surface || !m_attached)
			return false;
		m_surface->poll_visibility();
		return m_surface->on_screen().on_screen();
	}

	double MetalContext::displayRefreshRate() const
	{
		if (!m_surface || !m_attached)
			return 60.0;
		NSView* view = (__bridge NSView*)m_surface->view();
		const NSInteger hz = view.window.screen.maximumFramesPerSecond;
		return hz >= 24 && hz <= 360 ? static_cast<double>(hz) : 60.0;
	}

	void MetalContext::updateDrawableSize()
	{
		// Main thread only: the geometry comes from AppKit.
		if (!m_surface || !m_attached)
			return;

		const auto g = m_surface->geometry();
		if (!g.in_window || g.scale <= 0.0)
			return;

		m_renderingScale = g.scale;

		const auto width = static_cast<int>((m_viewWidth > 0.0 ? m_viewWidth : g.width) * g.scale);
		const auto height = static_cast<int>((m_viewHeight > 0.0 ? m_viewHeight : g.height) * g.scale);

		if (width <= 0 || height <= 0)
			return;

		if (width != m_viewportWidth || height != m_viewportHeight || g.drawable_width != static_cast<uint32_t>(width) || g.drawable_height != static_cast<uint32_t>(height))
		{
			m_surface->set_drawable_size(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
			m_viewportWidth = width;
			m_viewportHeight = height;
		}
	}

	void MetalContext::setViewSize(const double _width, const double _height)
	{
		m_viewWidth = _width;
		m_viewHeight = _height;
		updateDrawableSize();
	}

	void MetalContext::renderLoop()
	{
		@autoreleasepool
		{
			if (m_listener)
				m_listener->metalContextCreated(*this);

			m_contextCreated = true;
		}

		while (!m_shouldExit)
		{
			{
				std::unique_lock<std::mutex> lock(m_renderMutex);
				// a request wakes the thread at once; the timeout is a safety net, and a frame that could not be drawn
				// yet (retryFrame) is tried again in a frame time
				const auto sleep = std::chrono::milliseconds(m_retryRequested.exchange(false) ? RetryMs : IdleWakeMs);
				m_renderCV.wait_for(lock, sleep, [this]
				{
					return m_shouldExit.load() || m_repaintRequested.load() || m_continuousRepainting.load();
				});
				// taken under the lock, so a request made after the wait returned is not lost with it
				m_repaintRequested = false;
			}

			if (m_shouldExit)
				break;

			// A frame runs on every wake-up, the timeout included; the listener drops it when there is nothing to draw.

			@autoreleasepool
			{
				if (m_listener)
					m_listener->renderMetal(*this);
				++m_renderCount;
			}
		}

		// the frames are over: the last drawable goes back and the surface's teardown can go on
		@autoreleasepool
		{
			m_drawable.reset();
		}
		{
			std::lock_guard lock(m_framesDoneMutex);
			m_framesDone = true;
		}
		m_framesDoneCV.notify_all();

		// the renderer's GPU objects are released here, off the main thread (see waitForTeardown)
		@autoreleasepool
		{
			if (m_listener && m_contextCreated)
				m_listener->metalContextClosing(*this);

			m_contextCreated = false;
		}
	}
}

#endif
