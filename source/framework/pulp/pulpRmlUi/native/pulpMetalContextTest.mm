// Tests the Metal context counterpart: gearmulator's RenderInterface_Metal, unchanged,
// drawing into Pulp's native surface in client-presents mode, on the context's own
// render thread, with no frame pump.
//
// Each check that something happened has a partner that must read differently
// (a region the quad does not cover, a size that was not applied), so a test that
// passes because it sees nothing cannot pass here.
//
// Needs a window server (it opens borderless windows far off screen).

// GM_PULP_TEST_WINDOWS_OFFSCREEN=1 makes every window this test orders in invisible and click-through, without taking focus
#include "../../pulpUiLib/testWindowOffscreen.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include "pulpMetalContext.h"

#include "juceRmlUi/RmlUi_Renderer_Metal.h"

#include <pulp/native/metal_surface.hpp>

#include "RmlUi/Core/Core.h"
#include "RmlUi/Core/CoreInstance.h"
#include "RmlUi/Core/Mesh.h"
#include "RmlUi/Core/MeshUtilities.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		std::fflush(stdout);
		if (!_ok)
			++g_failures;
	}

	// Runs the main run loop until _done or the timeout. The surface's events and
	// teardown arrive on the main thread.
	bool spinUntil(const std::function<bool()>& _done, const double _seconds = 5.0)
	{
		const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(_seconds);
		while (!_done())
		{
			if (std::chrono::steady_clock::now() > end)
				return false;
			[[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
		}
		return true;
	}

	NSWindow* makeWindow(const CGFloat _w, const CGFloat _h)
	{
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(NSScreen.mainScreen.visibleFrame.origin.x + 40, NSScreen.mainScreen.visibleFrame.origin.y + 40, _w, _h)
		                                                styleMask:NSWindowStyleMaskBorderless
		                                                  backing:NSBackingStoreBuffered
		                                                    defer:NO];
		window.releasedWhenClosed = NO;
		// above other apps' windows, so that the window is not occluded on a desktop in use
		window.level = NSFloatingWindowLevel;
		[window orderFrontRegardless];
		return window;
	}

	// The renderer as the component uses it: created on the render thread in
	// metalContextCreated, driven per frame, destroyed in metalContextClosing.
	struct QuadRenderer final : juceRmlUi::MetalContext::Listener
	{
		Rml::CoreInstance core;
		std::unique_ptr<RenderInterface_Metal> renderer;
		Rml::CompiledGeometryHandle quad = 0;

		std::atomic<int> created{0};
		std::atomic<int> closing{0};
		std::atomic<int> frames{0};
		std::atomic<bool> rendererOk{false};
		std::atomic<bool> wantCapture{false};
		std::atomic<bool> captured{false};

		std::mutex mutex;
		std::vector<uint8_t> pixels;	// BGRA
		int width = 0, height = 0;

		void metalContextCreated(juceRmlUi::MetalContext& _context) override
		{
			renderer = std::make_unique<RenderInterface_Metal>(core, _context.getDevice());
			rendererOk = renderer && static_cast<bool>(*renderer);
			++created;
		}

		void renderMetal(juceRmlUi::MetalContext& _context) override
		{
			if (!rendererOk || !wantCapture)
				return;
			const int w = _context.getViewportWidth(), h = _context.getViewportHeight();
			if (w <= 0 || h <= 0)
				return;
			void* drawable = _context.nextDrawable();
			if (!drawable)
				return;

			if (!quad)
			{
				// premultiplied opaque red over the left half of the viewport
				Rml::Mesh mesh;
				Rml::MeshUtilities::GenerateQuad(mesh, Rml::Vector2f(0, 0), Rml::Vector2f(static_cast<float>(w) / 2.0f, static_cast<float>(h)),
				                                 Rml::ColourbPremultiplied(255, 0, 0, 255));
				quad = renderer->CompileGeometry(mesh.vertices, mesh.indices);
			}

			renderer->SetViewport(w, h);
			renderer->BeginFrame(drawable);
			renderer->RenderGeometry(quad, Rml::Vector2f(0, 0), {});

			std::vector<uint8_t> buffer(static_cast<size_t>(w) * h * 4);
			const bool ok = renderer->EndFrame(buffer.data(), static_cast<uint32_t>(w), static_cast<uint32_t>(h), static_cast<uint32_t>(w * 4));
			++frames;
			if (std::getenv("PULP_METAL_TEST_TRACE") && ok)
			{
				const size_t i = (static_cast<size_t>(h / 2) * w + w / 4) * 4;
				std::printf("trace frame %d: left BGRA %d %d %d %d\n", frames.load(), buffer[i], buffer[i + 1], buffer[i + 2], buffer[i + 3]);
			}
			if (frames < 3)
			{
				_context.triggerRepaint();
				return;	// a few frames first: the renderer may settle its targets
			}
			if (ok)
			{
				std::lock_guard lock(mutex);
				pixels = std::move(buffer);
				width = w;
				height = h;
				wantCapture = false;
				captured = true;
			}
		}

		void metalContextClosing(juceRmlUi::MetalContext&) override
		{
			if (renderer && quad)
				renderer->ReleaseGeometry(quad);
			quad = 0;
			renderer.reset();
			rendererOk = false;
			++closing;
		}

		// BGRA at (x, y)
		std::array<uint8_t, 4> pixel(const int _x, const int _y)
		{
			std::lock_guard lock(mutex);
			const size_t i = (static_cast<size_t>(_y) * width + _x) * 4;
			return {pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
		}
	};

	bool isRed(const std::array<uint8_t, 4>& _p)
	{
		return _p[2] >= 250 && _p[1] <= 5 && _p[0] <= 5 && _p[3] >= 250;
	}

	void testRendersThroughTheSurface()
	{
		NSWindow* window = makeWindow(320, 200);
		QuadRenderer listener;
		juceRmlUi::MetalContext context;
		check(context.isValid(), "context: a Metal device and a native surface exist");
		if (!context.isValid())
			return;

		context.setListener(&listener);
		check(context.attachTo((__bridge void*)window.contentView), "context: attaches to the window's view");
		{
			NSView* surfaceView = window.contentView.subviews.count ? window.contentView.subviews.firstObject : nil;
			// the layer's gravity decides it: a view hosting its own layer may not pass the placement on
			NSString* gravity = surfaceView.layer.contentsGravity;
			check(surfaceView && surfaceView.layer && gravity && ![gravity isEqualToString:kCAGravityResize] &&
				![gravity isEqualToString:kCAGravityResizeAspect] && ![gravity isEqualToString:kCAGravityResizeAspectFill],
				std::string("surface: the last frame is not stretched while the view resizes (layer gravity ") + (gravity ? gravity.UTF8String : "none") +
				", view flipped " + (surfaceView.isFlipped ? "yes" : "no") + ", layer flipped " + (surfaceView.layer.geometryFlipped ? "yes" : "no") + ")");
		}
		check(spinUntil([&] { return listener.created == 1; }), "context: metalContextCreated ran on the render thread");
		check(listener.rendererOk, "renderer: gearmulator's RenderInterface_Metal initialised on the surface's device");
		check(context.getSurface()->pixel_format() == 80 && context.getPixelFormat() == 80, "surface: BGRA8Unorm, as upstream's layer");

		spinUntil([&] { return context.getRenderingScale() > 0 && context.getSurface()->geometry().in_window; }, 2.0);
		context.updateDrawableSize();
		const double scale = context.getRenderingScale();
		const int expectW = static_cast<int>(320 * scale), expectH = static_cast<int>(200 * scale);
		check(context.getViewportWidth() == expectW && context.getViewportHeight() == expectH,
		      "size: viewport = 320x200 points x backing scale " + std::to_string(scale));
		const auto g = context.getSurface()->geometry();
		check(g.drawable_width == static_cast<uint32_t>(expectW) && g.drawable_height == static_cast<uint32_t>(expectH),
		      "size: the client set the layer's drawable size");

		listener.wantCapture = true;
		context.triggerRepaint();
		check(spinUntil([&] { return listener.captured.load(); }), "frame: drawn, committed and presented by the renderer itself, read back");
		if (listener.captured)
		{
			const auto left = listener.pixel(expectW / 4, expectH / 2);
			const auto right = listener.pixel(expectW * 3 / 4, expectH / 2);
			char values[96];
			std::snprintf(values, sizeof(values), " (BGRA %d %d %d %d)", left[0], left[1], left[2], left[3]);
			check(isRed(left), std::string("frame: the quad's half reads red") + values);
			check(!isRed(right), "frame control: the half the quad does not cover is not red");
		}

		// client sizing: the surface does not resize the drawable on its own
		[window setContentSize:NSMakeSize(400, 240)];
		spinUntil([&] { return context.getSurface()->geometry().width == 400; }, 2.0);
		const auto before = context.getSurface()->geometry();
		check(before.drawable_width == static_cast<uint32_t>(expectW), "size control: a view resize leaves the drawable alone until the client sets it");
		context.updateDrawableSize();
		const auto after = context.getSurface()->geometry();
		check(after.drawable_width == static_cast<uint32_t>(400 * scale) && context.getViewportWidth() == static_cast<int>(400 * scale),
		      "size: updateDrawableSize applies the new size from the main thread");

		context.detach();
		context.waitForTeardown();
		check(listener.closing == 1, "teardown: metalContextClosing ran, and waitForTeardown returned after it");
		check(window.contentView.subviews.count == 0, "teardown: the surface view is gone from the parent");
		const auto framesAfter = listener.frames.load();
		listener.wantCapture = true;
		context.triggerRepaint();
		spinUntil([] { return false; }, 0.2);
		check(listener.frames == framesAfter, "teardown: no frame after detach");
		[window close];
	}

	void testAttachDetachCycles()
	{
		NSWindow* window = makeWindow(160, 100);
		QuadRenderer listener;
		juceRmlUi::MetalContext context;
		context.setListener(&listener);
		bool ok = true;
		const auto start = std::chrono::steady_clock::now();
		for (int i = 0; i < 100 && ok; ++i)
		{
			ok = context.attachTo((__bridge void*)window.contentView);
			context.triggerRepaint();
			context.detach();
			context.waitForTeardown();
			ok = ok && listener.created == i + 1 && listener.closing == i + 1 && window.contentView.subviews.count == 0;
		}
		const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		check(ok, "lifecycle: attach/detach x100, one created/closing pair each, no view left (" + std::to_string(static_cast<int>(ms)) + " ms)");
		[window close];
	}

	void testInvalidateAndRebuild()
	{
		NSWindow* window = makeWindow(160, 100);
		// a skin switch tears the whole component down inside one host window, 20 times
		bool ok = true;
		for (int i = 0; i < 20 && ok; ++i)
		{
			QuadRenderer listener;
			auto context = std::make_unique<juceRmlUi::MetalContext>();
			context->setListener(&listener);
			ok = context->attachTo((__bridge void*)window.contentView) && spinUntil([&] { return listener.created == 1; }, 2.0);
			context.reset();
			ok = ok && listener.closing == 1 && window.contentView.subviews.count == 0;
		}
		check(ok, "lifecycle: 20 rebuilds on one parent view, each closed cleanly");

		QuadRenderer listener;
		juceRmlUi::MetalContext context;
		context.setListener(&listener);
		context.attachTo((__bridge void*)window.contentView);
		spinUntil([&] { return listener.created == 1; }, 2.0);
		context.invalidate();
		context.waitForTeardown();
		check(listener.closing == 1, "lifecycle: invalidate stops the render thread");
		check(!context.attachTo((__bridge void*)window.contentView), "lifecycle control: an invalidated surface refuses to attach again");
		[window close];
	}

	// The render thread draws when asked, and otherwise sleeps: it does not wake at the frame rate to find nothing to draw.
	// A listener that could not draw (no drawable yet) asks for a retry, which comes in a frame time, not at the idle wake.
	struct CountingListener final : juceRmlUi::MetalContext::Listener
	{
		std::atomic<int> retriesLeft{0};
		std::atomic<int> drawn{0};
		std::mutex mutex;
		std::vector<double> retryAtMs;	// when each call after a retry request ran

		void metalContextCreated(juceRmlUi::MetalContext&) override {}
		void renderMetal(juceRmlUi::MetalContext& _context) override
		{
			if (retriesLeft > 0)
			{
				--retriesLeft;
				_context.retryFrame();
				std::lock_guard lock(mutex);
				retryAtMs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count());
				return;
			}
			++drawn;
		}
		void metalContextClosing(juceRmlUi::MetalContext&) override {}
	};

	void testIdleRenderThread()
	{
		// a window that is never ordered in: the thread's pacing does not depend on the window being seen
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 160, 100) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
		window.releasedWhenClosed = NO;
		CountingListener listener;
		juceRmlUi::MetalContext context;
		context.setListener(&listener);
		check(context.attachTo((__bridge void*)window.contentView), "idle: attaches");
		spinUntil([] { return false; }, 0.5);
		const auto before = context.getRenderCount();
		spinUntil([] { return false; }, 2.0);
		const auto idle = context.getRenderCount() - before;
		// 250 ms safety wake: 8 in 2 s, and the frame rate would be 125
		check(idle <= 12, "idle: the render thread wakes at the safety interval, not the frame rate (" + std::to_string(idle) + " wake-ups in 2 s)");

		// a request is served at once, not at the next safety wake
		const auto t0 = std::chrono::steady_clock::now();
		const auto drawnBefore = listener.drawn.load();
		context.triggerRepaint();
		const bool served = spinUntil([&] { return listener.drawn > drawnBefore; }, 1.0);
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		check(served && ms < 100.0, "idle: a repaint request wakes the thread at once (" + std::to_string(static_cast<int>(ms)) + " ms)");

		// 200 requests spread over time, each served: none lost between the thread's check and its wait
		int lost = 0;
		for (int i = 0; i < 200; ++i)
		{
			const auto d = listener.drawn.load();
			context.triggerRepaint();
			if (!spinUntil([&] { return listener.drawn > d; }, 0.2))
				++lost;
		}
		check(lost == 0, "idle: 200 repaint requests, each served within 200 ms (" + std::to_string(lost) + " lost)");

		// a frame that could not be drawn is retried in a frame time
		listener.retriesLeft = 3;
		context.triggerRepaint();
		check(spinUntil([&] { return listener.retriesLeft == 0; }, 1.0), "retry: a listener that asks for a retry is called again");
		spinUntil([] { return false; }, 0.1);
		std::vector<double> at;
		{
			std::lock_guard lock(listener.mutex);
			at = listener.retryAtMs;
		}
		bool quick = at.size() >= 3;
		for (size_t i = 1; i < at.size(); ++i)
			quick = quick && at[i] - at[i - 1] < 100.0;
		check(quick, "retry: each retry comes within a frame time or two, not at the idle wake");

		context.detach();
		[window close];
	}

	// Closing the editor does not wait for the renderer's GPU objects to be released: detach returns once the frames are
	// over and the surface is torn down, and the thread finishes metalContextClosing in the background. The control is
	// the same listener's closing time, which the test measures on its own.
	struct SlowClosingListener final : juceRmlUi::MetalContext::Listener
	{
		static constexpr int ClosingMs = 300;
		std::atomic<int> created{0};
		std::atomic<int> closingStarted{0};
		std::atomic<int> closing{0};
		std::atomic<double> closingMs{0.0};

		void metalContextCreated(juceRmlUi::MetalContext&) override { ++created; }
		void renderMetal(juceRmlUi::MetalContext&) override {}
		void metalContextClosing(juceRmlUi::MetalContext&) override
		{
			++closingStarted;
			const auto t0 = std::chrono::steady_clock::now();
			std::this_thread::sleep_for(std::chrono::milliseconds(ClosingMs));
			closingMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			++closing;
		}
	};

	double elapsedMs(const std::chrono::steady_clock::time_point _since)
	{
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - _since).count();
	}

	void testDetachDoesNotWaitForClosing()
	{
		// a window that is never ordered in: nothing here needs a frame
		NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 160, 100) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
		window.releasedWhenClosed = NO;
		SlowClosingListener listener;
		{
			juceRmlUi::MetalContext context;
			context.setListener(&listener);
			check(context.attachTo((__bridge void*)window.contentView), "teardown wait: attaches");
			check(spinUntil([&] { return listener.created == 1; }, 2.0), "teardown wait: the render thread started");

			const auto t0 = std::chrono::steady_clock::now();
			context.detach();
			const double detachMs = elapsedMs(t0);
			check(detachMs < SlowClosingListener::ClosingMs / 2, "teardown wait: detach returns before the renderer is released (" + std::to_string(static_cast<int>(detachMs)) + " ms)");
			check(listener.closing == 0, "teardown wait: metalContextClosing is still running when detach returns");
			check(window.contentView.subviews.count == 0, "teardown wait: the surface view is already gone from the parent");

			// the control: the release itself takes the full closing time, and waitForTeardown waits for all of it
			context.waitForTeardown();
			check(listener.closing == 1 && listener.closingMs >= SlowClosingListener::ClosingMs - 20.0,
			      "teardown wait control: the renderer release took " + std::to_string(static_cast<int>(listener.closingMs)) + " ms, and waitForTeardown waited for it");
			const auto t1 = std::chrono::steady_clock::now();
			context.waitForTeardown();
			check(elapsedMs(t1) < 20.0, "teardown wait: waitForTeardown with nothing pending returns at once");

			// attaching again while the last release is running starts the next thread after it
			check(context.attachTo((__bridge void*)window.contentView), "teardown wait: attaches again");
			check(spinUntil([&] { return listener.created == 2; }, 2.0), "teardown wait: the second render thread started");
			context.detach();
			check(listener.closing == 1, "teardown wait: the second release is running in the background");
			const auto t2 = std::chrono::steady_clock::now();
			check(context.attachTo((__bridge void*)window.contentView), "teardown wait: attaches during a release");
			check(listener.closing == 2, "teardown wait: attachTo waited for the release before starting a new thread (" + std::to_string(static_cast<int>(elapsedMs(t2))) + " ms)");
			check(spinUntil([&] { return listener.created == 3; }, 2.0), "teardown wait: the third render thread started");
			context.detach();
			check(listener.closing == 2, "teardown wait: the third release is running in the background");
			// leaving the scope destroys the context, which waits for it
		}
		check(listener.closing == 3, "teardown wait: destroying the context waited for the release");
		[window close];
	}

	void testTwoEditors()
	{
		NSWindow* a = makeWindow(200, 120);
		NSWindow* b = makeWindow(200, 120);
		QuadRenderer la, lb;
		juceRmlUi::MetalContext ca, cb;
		ca.setListener(&la);
		cb.setListener(&lb);
		ca.attachTo((__bridge void*)a.contentView);
		cb.attachTo((__bridge void*)b.contentView);
		spinUntil([&] { return ca.getRenderingScale() > 0 && cb.getRenderingScale() > 0; }, 2.0);
		ca.updateDrawableSize();
		cb.updateDrawableSize();
		la.wantCapture = true;
		lb.wantCapture = true;
		ca.triggerRepaint();
		cb.triggerRepaint();
		check(spinUntil([&] { return la.captured && lb.captured; }), "two editors: both render at once, each on its own thread");
		ca.detach();
		const auto framesB = lb.frames.load();
		lb.wantCapture = true;
		cb.triggerRepaint();
		check(spinUntil([&] { return lb.frames > framesB; }), "two editors: closing one leaves the other rendering");
		cb.detach();

		const auto name = pulp::native::MetalSurface::view_class_name();
		check(name.find('_') != std::string::npos && name.size() > 8, "surface: the view class name carries a per-binary token (" + name + ")");
		[a close];
		[b close];
	}
}

int main()
{
	@autoreleasepool
	{
		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

		if (!RmlMetal::IsSupported())
		{
			std::printf("SKIP no Metal device\n");
			return 77;
		}

		// PULP_METAL_CONTEXT_TEST_ONLY=idle runs only the test whose window is never ordered in, for hosts
		// where on-screen test runs are gated
		const char* only = std::getenv("PULP_METAL_CONTEXT_TEST_ONLY");
		if (only && std::string(only) == "idle")
		{
			testIdleRenderThread();
			testDetachDoesNotWaitForClosing();
			std::printf("the idle-thread test only (PULP_METAL_CONTEXT_TEST_ONLY=idle: no window is shown)\n");
		}
		else
		{
			testRendersThroughTheSurface();
			testAttachDetachCycles();
			testInvalidateAndRebuild();
			testTwoEditors();
			testIdleRenderThread();
			testDetachDoesNotWaitForClosing();
		}
	}
	std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
