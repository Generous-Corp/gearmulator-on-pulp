// Pulp counterpart of juceRmlUi/juceRmlComponent.cpp: the RmlUi editor component.
//
// The update and render cycle is upstream's, step for step: a one-shot main-thread
// timer runs update() (frame event, RmlUi Update and Render into the renderer
// proxy's command list), and the render backend's thread replays the list into the
// backend's renderer (pulpRenderBackend.h: Metal on macOS, pulpMetalBackend.mm). The framework
// pieces it replaces:
// - the framework's Component type bounds and peer: the size the host gives the editor and the
//   native surface's window and backing scale;
// - the framework's Timer type and MessageManager::callAsync: pulp::platform::MainThreadTimer and
//   MainThreadScope, which fire in the common run-loop modes;
// - the original framework's OpenGL context and the Metal component: a RenderBackend;
// - the document-load error message box: an RmlUi log error plus stderr.
// Input, drag and drop and the cursor are added by the input slice.

#include "juceRmlUi/juceRmlComponent.h"

#include "juceRmlUi/rmlDataProvider.h"
#include "juceRmlUi/rmlDragData.h"
#include "juceRmlUi/rmlDragSource.h"
#include "juceRmlUi/rmlInterfaces.h"
#include "juceRmlUi/rmlRendererProxy.h"

#include "pulpImageDecoder.h"
#include "pulpFrameChangeTracker.h"
#include "pulpPresentRetry.h"
#include "pulpResizeHold.h"
#include "pulpRenderBackend.h"
#if GM_PULP_NATIVE_SURFACE
#include "pulpRmlInput.h"
#endif

#include "baseLib/filesystem.h"

#include "juceUiLib/messageBox.h"

#include <pulp/platform/main_thread.hpp>

#include "RmlUi/Core/ComputedValues.h"
#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/Core.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/Factory.h"
#include "RmlUi/Core/ID.h"
#include "RmlUi/Core/Property.h"
#include "RmlUi/Core/StyleTypes.h"
#include "RmlUi/Core/Log.h"
#include "RmlUi/Core/RenderInterface.h"
#include "RmlUi/Debugger/Debugger.h"

#include <chrono>
#include <condition_variable>
#include <thread>
#include <algorithm>
#include <atomic>
#include <clocale>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <sstream>

namespace
{
	// GM_PULP_TRACE_FRAMES=1: one line per rendered update and per resize step, on one clock (tests and measurements)
	bool traceFrames()
	{
		static const bool on = std::getenv("GM_PULP_TRACE_FRAMES") != nullptr;
		return on;
	}

	double wallMs()
	{
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}
}

namespace juceRmlUi
{
	namespace
	{
		// as upstream
		constexpr uint32_t g_advancedRendererMinimumGLversion = 33;
		constexpr char g_frameEvent[] = "frame";
		constexpr char g_frameEventHandler[] = "onframe";
		constexpr float g_defaultFrameEventFPS = 60.0f;
		// How soon a view nobody sees (hidden or occluded, nothing owed) runs its next update. A running CSS animation
		// asks RmlUi for an update at every frame, which a view nobody sees cannot use; the host reports the view
		// coming on screen (visibilityChanged) and input and changes enqueue their own updates, so this is only the
		// pace of the unobserved document.
		constexpr float g_hiddenIdleUpdateSeconds = 0.5f;
		// the idle tick of a view that is seen: it renders, and presents only when the frame differs
		constexpr float g_onScreenIdleUpdateSeconds = 0.25f;

		constexpr RendererProxy::RendererConfig g_renderConfigNone{true, false, false};

		std::atomic<int> g_contextCounter{0};

		RenderBackendFactory& renderBackendFactory()
		{
			static RenderBackendFactory factory;
			return factory;
		}

#if GM_PULP_NATIVE_SURFACE
		// RCSS cursor names to the surface's cursors, as upstream maps them to the original framework's.
		pulp::native::Cursor translateRmlCursor(const Rml::String& _name)
		{
			using pulp::native::Cursor;
			if (_name.empty() || _name == "arrow" || _name == "default" || _name == "auto")
				return Cursor::arrow;
			if (_name == "pointer" || _name == "hand")
				return Cursor::pointing_hand;
			if (_name == "move")
				return Cursor::closed_hand;	// upstream: the original framework's DraggingHandCursor
			if (_name == "text")
				return Cursor::ibeam;
			if (_name == "crosshair")
				return Cursor::crosshair;
			if (_name == "wait")
				return Cursor::busy;
			if (_name == "ew-resize" || _name == "col-resize" || _name == "resize-horizontal")
				return Cursor::resize_horizontal;
			if (_name == "ns-resize" || _name == "row-resize" || _name == "resize-vertical")
				return Cursor::resize_vertical;
			if (_name == "nesw-resize")
				return Cursor::resize_diagonal_nesw;
			if (_name == "nwse-resize" || _name == "resize")
				return Cursor::resize_diagonal_nwse;
			// as upstream: no not-allowed cursor, the arrow
			return Cursor::arrow;
		}
#endif

		// PULP_NATIVE_FRAME_CAP_HZ (1..300) caps frames for the A/B harness's pacing control;
		// read when the editor opens. 0 when unset.
		int frameCapFromEnvironment()
		{
			const char* v = std::getenv("PULP_NATIVE_FRAME_CAP_HZ");
			if (!v)
				return 0;
			const int hz = std::atoi(v);
			return hz >= 1 && hz <= 300 ? hz : 0;
		}

	}

	void logRenderer(const char* _mode, const std::string& _device, const uint32_t _textureClamp, const uint32_t _deviceMaxTexture, const int _frameCap,
		const char* _surface)
	{
		std::string line = std::string("[pulp-native] renderer mode=") + _mode + " device=\"" + _device + "\" surface=" + _surface;
		line += " texture_clamp_px=" + (_textureClamp ? std::to_string(_textureClamp) : std::string("none"));
		if (_deviceMaxTexture)
			line += " device_max_texture_size=" + std::to_string(_deviceMaxTexture);
		if (_frameCap)
			line += " frame_cap_hz=" + std::to_string(_frameCap);
		std::fprintf(stderr, "%s\n", line.c_str());
		std::fflush(stderr);
	}

	std::unique_ptr<RenderBackend> createMetalRenderBackend();	// pulpMetalBackend.mm (macOS)

	void setRenderBackendFactory(RenderBackendFactory _factory)
	{
		renderBackendFactory() = std::move(_factory);
	}

	std::unique_ptr<RenderBackend> createDefaultRenderBackend(const bool _disableMetal)
	{
#ifdef __APPLE__
		if (!_disableMetal)
			return createMetalRenderBackend();
#else
		(void)_disableMetal;
#endif
		return {};
	}

	enum class ScreenshotState : uint8_t
	{
		NoScreenshot,
		RequestScreenshot,
		ScreenshotReady
	};

	struct RmlComponentImpl final : RenderBackend::Listener
	{
		RmlComponent& owner;
		RmlInterfaces& interfaces;
		Rml::CoreInstance& coreInstance;
		DataProvider& dataProvider;
		const std::string rootRmlFilename;
		const float contentScale;
		const RmlComponentConfig config;

		// The main-thread layer's scope and timer. Off Apple the main thread is the host's, and posts and timers exist only
		// while the host lends a run loop (a VST3 view's setFrame, a CLAP gui_create): that is after the editor and this
		// component are made, so the pair is made again at every attach, with the loop that is lent then
		std::unique_ptr<pulp::platform::MainThreadScope> scope;
		std::unique_ptr<pulp::platform::MainThreadTimer> timer;
		void makeMainThreadScope()
		{
			timer.reset();
			scope = std::make_unique<pulp::platform::MainThreadScope>();
			timer = std::make_unique<pulp::platform::MainThreadTimer>(*scope, [this] { timerCallback(); });
		}

		std::unique_ptr<RenderBackend> backend;
		std::unique_ptr<Rml::RenderInterface> renderInterface;
		RmlComponent::Renderer renderType = RmlComponent::Renderer::None;
		std::unique_ptr<RendererProxy> renderProxy;
		// between the context and the proxy: a frame that looks like the one on screen is not passed on or presented
		std::unique_ptr<FrameChangeTracker> frameTracker;
		bool wasOnScreen = false;
		// Told by the RmlUi context (Context::SetContentChangedCallback) when a layout, a property, a class or pseudo-class or a
		// data model variable was dirtied outside its update: the update is requested at once, once for the changes that
		// come before it runs. GM_PULP_CONTENT_CALLBACK=0, read when the component is made, leaves it unset (tests and
		// measurements).
		std::atomic<bool> contentUpdateQueued{false};
		bool contentCallbackArmed = false;
		const bool contentCallback = [] { const char* v = std::getenv("GM_PULP_CONTENT_CALLBACK"); return !(v && *v == '0'); }();

		void onContentChanged()
		{
			if (!contentCallbackArmed || !attached || config.offlineRendering)
				return;
			if (contentUpdateQueued.exchange(true))
				return;
			if (pulp::platform::is_main_thread())
				enqueueUpdate();
			else if (scope)
				scope->post([this] { enqueueUpdate(); });
		}
		// GM_PULP_FRAME_VERIFY=1 (tests): every frame is presented and read back, and compared with the one before, to check
		// the tracker's verdict (frame_verify_same: it would have dropped this frame) against the pixels
		std::atomic<bool> verifyExpectSame{false};
		std::vector<uint8_t> verifyLastPixels;
		bool verifyHaveLast = false;
		bool presentedLast = true;	// the last frame update() finished was handed to the renderer

		// A Metal renderer outlives the editor that used it for a grace period: reopening inside it finds the textures
		// in place (no decode, no upload), and the GPU memory is given back when the period ends. One thread waits out
		// the period; attach() cancels it, and the destructor does too.
		struct RendererGrace
		{
			std::mutex mutex;
			std::condition_variable cv;
			std::thread thread;
			bool cancel = false;
		} grace;

		static std::chrono::milliseconds rendererGracePeriod()
		{
			// GM_PULP_RENDERER_GRACE_MS overrides the default (30 s); 0 releases at close
			if (const char* v = std::getenv("GM_PULP_RENDERER_GRACE_MS"))
				return std::chrono::milliseconds(std::max(0L, std::atol(v)));
			return std::chrono::milliseconds(30000);
		}

		// the renderer's GPU objects go: the component stops seeing the renderer first, then the objects are released
		// (a driver call for each texture, geometry and queue)
		void releaseRenderer()
		{
			std::unique_ptr<Rml::RenderInterface> closing;
			{
				RmlInterfaces::ScopedAccess access(owner);
				closing = std::move(renderInterface);
			}
			renderProxy->setRenderer(nullptr, g_renderConfigNone);
			closing.reset();
		}

		// Main thread, or any thread that does not hold the access lock the release takes: ends the grace period
		// (waiting for a release that already started) and keeps the renderer.
		void cancelRendererRelease()
		{
			{
				std::lock_guard lock(grace.mutex);
				grace.cancel = true;
			}
			grace.cv.notify_all();
			if (grace.thread.joinable())
				grace.thread.join();
			std::lock_guard lock(grace.mutex);
			grace.cancel = false;
		}

		void scheduleRendererRelease()
		{
			cancelRendererRelease();
			const auto period = rendererGracePeriod();
			grace.thread = std::thread([this, period]
			{
				std::unique_lock lock(grace.mutex);
				if (grace.cv.wait_for(lock, period, [this] { return grace.cancel; }))
					return;
				lock.unlock();
				releaseRenderer();
			});
		}

		Rml::Context* rmlContext = nullptr;
		// false until the document has been rendered once. RmlUi lays out a text input's lines when it
		// renders it, and a click into one that never was dereferences an empty line list (backlog B2),
		// so clicks and wheel events are dropped until then. Moves (hover) are harmless and pass.
		bool documentRendered = false;
		uint32_t inputDroppedBeforeFirstRender = 0;
		Rml::ElementDocument* document = nullptr;
		// a file drag from outside: a stand-in element the files ride on, dragged around as upstream's RmlDrag does
		Rml::Element* fileDraggable = nullptr;
		std::unique_ptr<DragSource> fileDragSource;

		int width = 1280;
		int height = 720;
		bool attached = false;

		float currentRenderScale = 0.0f;

		std::mutex timerMutex;
		std::mutex contextRenderMutex;

		std::vector<std::function<void()>> tempPostFrameCallbacks;

		bool updating = true;

		Rml::Vector2f documentSizeDp{0, 0};
		float documentDpRatio = 1.0f;
		float freeWindowScale = 1.0f;

		double time = 0;
		double lastFrameEventTime = 0;
		float fps = 0;
		float targetFPS = 0;
		int frameCap = 0;

		uint32_t pendingUpdates = 0;
		std::atomic<bool> renderDone{false};
		// set when the component starts to be destroyed: the render thread then stops waiting for skin decodes
		std::atomic<bool> editorClosing{false};
		// stopRendering() detached the backend already, before the owner takes the element tree apart
		bool renderingStopped = false;
		bool hadRenderer = false;	// a renderer was created before (the next one replaces it)

		// the window's corner resizer (setCornerResizer)
		int cornerSize = 0;
		std::function<void(RmlComponent::CornerResize, double, double)> cornerDrag;
		bool cornerDragging = false;
		bool cornerCursor = false;
		double cornerStartX = 0.0, cornerStartY = 0.0;	// where the drag began: on the screen when cornerOnScreen
		bool cornerOnScreen = false;
		Rml::String rmlCursor;	// the cursor the document asked for last, restored when the pointer leaves the corner
		std::atomic<uint64_t> renderedFrames{0};
		std::atomic<uint64_t> updateCount{0};	// runs of update() that got as far as RmlUi's Update
		std::atomic<uint64_t> presentedSize{0};	// the drawable size of the last presented frame: width << 32 | height
		PresentRetry presentRetry;
		ResizeHold resizeHold;	// the frames after a skin's own size change, until the view has the matching size
		SizeChangePost sizeChangePost;	// the host is told of the size change once the new layout was drawn unseen
		bool warmSubmitted = false;	// main thread: the unseen frame of the pending size change is on its way
		std::atomic<bool> warmRequested{false};	// main -> render thread: the next frame is drawn unseen
		std::atomic<bool> warmDone{false};	// render thread -> main: it was
		std::atomic<uint64_t> warmFrames{0};
		std::atomic<uint64_t> submittedDocument{0};	// the document size (fixed window mode) of the last frame submitted, as presentedSize
		std::mutex presentObserverMutex;
		RmlComponent::PresentObserver presentObserver;	// render thread calls it after each present
		std::atomic<uint64_t> submittedSize{0};	// the render size of the last frame submitted to the renderer, as presentedSize

		// what the last rendered frame showed: a frame is owed while the view is not on screen when the document
		// changed since (enqueueUpdate) or the render size or scale moved
		bool changedSinceRender = true;
		Rml::Vector2i renderedSize{0, 0};
		float renderedScale = 0.0f;
		double nextFrameTime = 0;

		bool debuggerActive = false;

		uint32_t openGLversion = 0;
		uint32_t lastOpenGLversion = 0;

#if GM_PULP_NATIVE_SURFACE
		// input state, as upstream keeps it
		struct PressedKey
		{
			pulp::native::Key key;
			uint32_t modifiers;
		};
		std::vector<PressedKey> pressedKeys;
		uint32_t currentModifiers = 0;
		bool keyboardFocus = false;
		bool textHandledByKey = false;

		// The hold the document's focus calls for: text entry in a field, keys while the browser's list or trees have
		// focus, nothing otherwise. A click on the skin's background moves focus there and must give the keyboard back.
		std::function<bool(const pulp::native::KeyEvent&)> shortcutKeys;
		bool shortcutArmed = false;	// the user has clicked into this editor and the host has not taken the keyboard since
		bool pointerDown = false;
		std::vector<pulp::native::Key> shortcutPressed;	// keys whose press acted, so their repeats and release are ours too

		pulp::native::KeyboardFocus wantedHold() const
		{
			const auto natural = naturalHold();
			if (natural == pulp::native::KeyboardFocus::none && shortcutKeys && shortcutArmed)
				return pulp::native::KeyboardFocus::keys;
			return natural;
		}

		pulp::native::KeyboardFocus naturalHold() const
		{
			using pulp::native::KeyboardFocus;
			if (!rmlContext)
				return KeyboardFocus::none;
			const auto* focus = rmlContext->GetFocusElement();
			if (!focus || focus == focus->GetOwnerDocument() || focus->GetTagName() == "body")
				return KeyboardFocus::none;
			const auto& tag = focus->GetTagName();
			if (tag == "textarea")
				return KeyboardFocus::text;
			if (tag == "input")
			{
				const auto type = focus->GetAttribute<Rml::String>("type", "text");
				const bool control = type == "range" || type == "checkbox" || type == "radio" || type == "button" || type == "submit";
				return control ? KeyboardFocus::keys : KeyboardFocus::text;
			}
			// the patch manager's list and trees take navigation keys; RmlUi also focuses whatever a click lands on (a skin's
			// background image), which holds nothing
			for (const auto* e = focus; e && e != focus->GetOwnerDocument(); e = e->GetParentNode())
			{
				const auto& t = e->GetTagName();
				if (t == "list" || t == "tree" || t == "treenode" || t == "listentry" || t == "select")
					return KeyboardFocus::keys;
			}
			return KeyboardFocus::none;
		}

		void syncKeyboardHold()
		{
			if (!backend || !backend->hasSurface())
				return;
			const auto wanted = wantedHold();
			if (backend->keyboardFocus() != wanted)
				backend->setKeyboardFocus(wanted);
		}
#else
		uint32_t currentModifiers = 0;
		bool keyboardFocus = false;
#endif

		RmlImage screenshot;
		std::atomic<ScreenshotState> screenshotState{ScreenshotState::NoScreenshot};
		RmlComponent::ScreenshotCallback screenshotCallback;

		RmlComponentImpl(RmlComponent& _owner, RmlInterfaces& _interfaces, DataProvider& _dataProvider, std::string _rootRmlFilename, const float _contentScale, const RmlComponentConfig& _config)
			: owner(_owner)
			, interfaces(_interfaces)
			, coreInstance(_interfaces.getCoreInstance())
			, dataProvider(_dataProvider)
			, rootRmlFilename(std::move(_rootRmlFilename))
			, contentScale(_contentScale)
			, config(_config)
		{
			makeMainThreadScope();
			nextFrameTime = interfaces.getSystemInterface().GetElapsedTime();
		}

		// ---- scale and size

		float renderingScale() const
		{
			if (backend && attached)
				return static_cast<float>(backend->getRenderingScale());
			return 1.0f;
		}

		Rml::Vector2i getRenderSize() const
		{
			const auto s = static_cast<double>(renderingScale());
			return {static_cast<int>(width * s), static_cast<int>(height * s)};
		}

		bool isOnScreen() const
		{
			return backend && attached && backend->isOnScreen();
		}

		// ---- renderer callbacks (render thread)

		void backendCreated(RenderBackend& _backend) override
		{
			// the renderer uploads the textures the document has queued; their pixels decode in the background, and the wait
			// for them is not made under the access lock the thread that builds the document needs
			if (!juceRmlUi::pulpImage::waitForPendingDecodes([this, &_backend] { return editorClosing.load(std::memory_order_acquire) || _backend.stopping(); }))
			{
				renderDone = true;
				return;
			}

			RmlInterfaces::ScopedAccess access(owner);

			// the renderer an earlier editor left within its grace period serves this one: same device, textures in place
			if (renderInterface && _backend.kind() == RenderBackend::Kind::Metal)
			{
				frameTracker->forgetShown();
				std::scoped_lock lock(timerMutex);
				nextFrameTime = interfaces.getSystemInterface().GetElapsedTime();
				startNextFrameTimerFromAnyThread();
				renderDone = true;
				return;
			}

			frameTracker->forgetShown();
			renderInterface = _backend.createRenderInterface(coreInstance, *renderProxy, frameCap);
			if (!renderInterface)
			{
				renderType = RmlComponent::Renderer::None;
				renderDone = true;
				return;
			}
			renderType = _backend.kind() == RenderBackend::Kind::Metal ? RmlComponent::Renderer::Metal : RmlComponent::Renderer::Gl3;

			renderProxy->setRenderer(renderInterface.get(), _backend.rendererConfig());
			publishTextureLimit();
			// a renderer that replaces another drops the textures the old one made; the first one keeps the images the
			// document already decoded at load (they wait in the proxy for a renderer), so entering the host's window
			// decodes nothing again
			if (hadRenderer)
				onRendererChanged();
			hadRenderer = true;

			// as upstream: the GL version update() reads to activate the advancedrenderer theme (Metal: a fake one)
			openGLversion = _backend.glVersion();

			{
				std::scoped_lock lock(timerMutex);
				nextFrameTime = interfaces.getSystemInterface().GetElapsedTime();
				startNextFrameTimerFromAnyThread();
			}

			renderDone = true;
		}

		void renderBackend(RenderBackend& _backend) override
		{
			if (!renderProxy->hasRenderFunctions())
				return;

			// every way out gives the frame back, or update() never runs again; one that drew nothing leaves the frame
			// queued, which the context tries again in a frame time
			struct FrameDone
			{
				std::atomic<bool>& flag;
				RenderBackend& backend;
				bool drawn = false;
				~FrameDone()
				{
					if (!drawn)
						backend.retryFrame();
					flag = true;
				}
			} frameDone{renderDone, _backend};

			const Rml::Vector2i size{_backend.getViewportWidth(), _backend.getViewportHeight()};
			if (size.x <= 0 || size.y <= 0)
				return;

			// where a frame's time goes on the render thread: the decode wait, the drawable, the draw
			const double drawStart = traceFrames() ? wallMs() : 0.0;
			double decoded = 0.0, acquired = 0.0;

			// Skin pixels decode in the background. The frame waits for them here, not under the access lock below, which the
			// thread that builds the document needs.
			if (!juceRmlUi::pulpImage::waitForPendingDecodes([this, &_backend] { return editorClosing.load(std::memory_order_acquire) || _backend.stopping(); }))
				return;
			if (traceFrames())
				decoded = wallMs();

			// a frame of a new layout drawn unseen (see SizeChangePost): it creates the layout's textures and is never shown
			if (warmRequested.exchange(false))
			{
				frameDone.drawn = true;	// not asked for again: the frame after the host's resize draws the layout
				if (_backend.acquireWarmFrame(size.x, size.y))
				{
					RmlInterfaces::ScopedAccess access(owner);
					if (rmlContext && renderInterface)
					{
						_backend.drawFrame(*renderInterface, size.x, size.y, [this] { return renderProxy->executeRenderFunctions(); }, nullptr);
						++warmFrames;
					}
				}
				if (traceFrames())
					std::fprintf(stderr, "GM_WARM wall_ms=%.2f size=%dx%d start_ms=%.2f decode_wait_ms=%.2f\n", wallMs(), size.x, size.y, drawStart, decoded - drawStart);
				warmDone = true;
				return;
			}

			// take the drawable before the access lock: the wait can last up to the surface's bound
			if (!_backend.acquireFrame())
				return;
			if (traceFrames())
				acquired = wallMs();

			RmlInterfaces::ScopedAccess access(owner);

			if (!rmlContext || !renderInterface)
				return;

			auto replay = [this] { return renderProxy->executeRenderFunctions(); };

			if (screenshotState == ScreenshotState::RequestScreenshot)
			{
				RmlImage image;
				if (_backend.drawFrame(*renderInterface, size.x, size.y, replay, &image))
				{
					screenshot = std::move(image);
					screenshotState = ScreenshotState::ScreenshotReady;
				}
				else
				{
					screenshotState = ScreenshotState::NoScreenshot;
				}
			}
			else if (std::getenv("GM_PULP_FRAME_VERIFY"))
			{
				RmlImage image;
				if (!_backend.drawFrame(*renderInterface, size.x, size.y, replay, &image))
					return;
				const bool differs = !verifyHaveLast || image.pixels != verifyLastPixels;
				std::fprintf(stderr, "GM_VERIFY tracker_said_same=%d pixels_differ=%d%s\n", verifyExpectSame.load(), differs, verifyExpectSame && differs && verifyHaveLast ? " MISS" : "");
				verifyLastPixels = std::move(image.pixels);
				verifyHaveLast = true;
			}
			else if (!_backend.drawFrame(*renderInterface, size.x, size.y, replay, nullptr))
			{
				return;
			}
			presentedSize = (static_cast<uint64_t>(size.x) << 32) | static_cast<uint32_t>(size.y);
			if (traceFrames())
			{
				const auto doc = submittedDocument.load();
				const int dw = static_cast<int>(doc >> 32), dh = static_cast<int>(doc & 0xffffffffu);
				const double end = wallMs();
				std::fprintf(stderr, "GM_PRESENT wall_ms=%.2f drawable=%dx%d doc=%dx%d fits=%d start_ms=%.2f decode_wait_ms=%.2f acquire_ms=%.2f draw_ms=%.2f\n", end, size.x, size.y,
					dw, dh, ResizeHold::mismatch(dw, dh, size.x, size.y) ? 0 : 1, drawStart, decoded - drawStart, acquired - decoded, end - acquired);
			}
			{
				std::scoped_lock lock(presentObserverMutex);
				if (presentObserver)
					presentObserver(size.x, size.y);
			}
			++renderedFrames;
			frameDone.drawn = true;
		}

		void backendClosing(RenderBackend& _backend) override
		{
			if (renderType == RmlComponent::Renderer::None)
				return;

			// Metal: the renderer stays for a grace period (see grace); other backends release it now
			if (_backend.kind() == RenderBackend::Kind::Metal)
			{
				scheduleRendererRelease();
				return;
			}
			releaseRenderer();
		}

		// ---- timing (main thread unless stated)

		void startNextFrameTimer()
		{
			if (config.offlineRendering)
				return;

			const auto now = interfaces.getSystemInterface().GetElapsedTime();
			// as upstream: a bit early, so the next frame time is not missed by much
			if (timer) timer->fire_after(std::chrono::milliseconds(std::max(1, static_cast<int>((nextFrameTime - now) * 1000.0 * 0.34))));
		}

		// backendCreated runs on the render thread; the timer belongs to the main thread
		void startNextFrameTimerFromAnyThread()
		{
			if (pulp::platform::is_main_thread())
			{
				startNextFrameTimer();
				return;
			}
			if (scope)
			scope->post([this]
			{
				std::scoped_lock lock(timerMutex);
				startNextFrameTimer();
			});
		}

		void timerCallback()
		{
			{
				std::scoped_lock lock(timerMutex);
				if (timer) timer->cancel();
			}

			if (renderDone)
			{
				const auto t = interfaces.getSystemInterface().GetElapsedTime();
				if (t >= nextFrameTime)
				{
					update();
					return;
				}
			}

			std::scoped_lock lock(timerMutex);
			startNextFrameTimer();
		}

		void enqueueUpdate()
		{
			changedSinceRender = true;
			// as upstream: three, as RmlUi may change properties that need another update
			pendingUpdates = 3;

			const auto t = interfaces.getSystemInterface().GetElapsedTime();
			auto minTime = t;

			if (targetFPS > 0)
				minTime += 1.0f / targetFPS;

			nextFrameTime = std::min(nextFrameTime, minTime);

			startNextFrameTimer();
		}

		void onRendererChanged() const
		{
			if (!rmlContext)
				return;
			Rml::ReleaseTextures(coreInstance);
		}

		bool dispatchFrameEvent()
		{
			const auto numDocuments = rmlContext->GetNumDocuments();

			Rml::Dictionary parameters;
			auto haveParameters = false;

			for (int i = 0; i < numDocuments; ++i)
			{
				auto* doc = rmlContext->GetDocument(i);

				if (!doc || !doc->HasAttribute(g_frameEventHandler))
					continue;

				if (!haveParameters)
				{
					const auto t = interfaces.getSystemInterface().GetElapsedTime();
					const auto delta = lastFrameEventTime > 0.0 ? t - lastFrameEventTime : 0.0;

					parameters["time"] = t;
					parameters["delta"] = delta;

					lastFrameEventTime = t;
					haveParameters = true;
				}

				doc->DispatchEvent(g_frameEvent, parameters, false, false);
			}

			if (!haveParameters)
				lastFrameEventTime = 0.0;

			return haveParameters;
		}

		void updateRmlContextDimensions()
		{
			if (!rmlContext)
				return;

			const auto contextDims = rmlContext->GetDimensions();
			const auto size = getRenderSize();

			const float renderScale = owner.m_freeWindowMode
				? freeWindowScale * renderingScale()
				: static_cast<float>(size.x) / static_cast<float>(owner.m_documentSize.x);

			if (contextDims.x != size.x || contextDims.y != size.y || currentRenderScale != renderScale)
			{
				const bool zoomed = owner.m_freeWindowMode && currentRenderScale != renderScale && contextDims.x == size.x && contextDims.y == size.y;

				currentRenderScale = renderScale;
				rmlContext->SetDensityIndependentPixelRatio(renderScale * contentScale);
				rmlContext->SetDimensions({size.x, size.y});

				if (zoomed && document)
					document->DispatchEvent(Rml::EventId::Resize, Rml::Dictionary());
			}
		}

		bool updateDocumentLimits()
		{
			const auto& v = document->GetComputedValues();
			const auto f = documentDpRatio / rmlContext->GetDensityIndependentPixelRatio();

			auto toDocumentUnits = [](const Rml::Style::LengthPercentage& _value, const float _unset, const float _pxToDocument)
			{
				if (_value.type != Rml::Style::LengthPercentage::Length || _value.value >= FLT_MAX)
					return _unset;
				return _value.value * _pxToDocument;
			};

			const Rml::Vector2f minSize{toDocumentUnits(v.min_width(), 0.0f, f), toDocumentUnits(v.min_height(), 0.0f, f)};
			const Rml::Vector2f maxSize{toDocumentUnits(v.max_width(), FLT_MAX, f), toDocumentUnits(v.max_height(), FLT_MAX, f)};

			auto differs = [](const float _a, const float _b)
			{
				return (_a >= FLT_MAX) != (_b >= FLT_MAX) || std::abs(_a - _b) >= 0.5f;
			};

			if (!differs(minSize.x, owner.m_minimumDocumentSize.x) && !differs(minSize.y, owner.m_minimumDocumentSize.y) &&
				!differs(maxSize.x, owner.m_maximumDocumentSize.x) && !differs(maxSize.y, owner.m_maximumDocumentSize.y))
				return false;

			owner.m_minimumDocumentSize = minSize;
			owner.m_maximumDocumentSize = maxSize;
			return true;
		}

		// A frame meant to be drawn unseen may never have reached the renderer (a detach, a frame the render thread gave up
		// on): the request must not stay, or the next real frame would be drawn unseen instead. Main thread, while no frame
		// is in flight. A size change still pending is told once its bound passes, or after a new unseen draw.
		void dropWarmFrame()
		{
			warmRequested = false;
			warmSubmitted = false;
			frameTracker->forgetShown();
		}

		// the images decoded from now on are also resampled in the background to the size this renderer will ask for, when
		// they are larger than it takes (any size up to the limit being valid)
		void publishTextureLimit()
		{
			pulpImage::setTextureLimit(renderProxy && renderProxy->supportsNpotTextures() ? static_cast<int>(renderProxy->getMaximumTextureSize()) : 0);
		}

		void postDocumentSizeChanged()
		{
			if (scope) scope->post([this]
			{
				if (traceFrames())
					std::fprintf(stderr, "GM_DOCSIZE_EVENT wall_ms=%.2f doc=%dx%d\n", wallMs(), owner.m_documentSize.x, owner.m_documentSize.y);
				owner.evDocumentSizeChanged(&owner);
			});
		}

		bool updateDocumentSize()
		{
			if (!document)
				return false;

			const bool limitsChanged = owner.m_freeWindowMode && updateDocumentLimits();

			const auto& values = document->GetComputedValues();
			if (!owner.m_freeWindowMode && (values.width().type != Rml::Style::LengthPercentageAuto::Length || values.height().type != Rml::Style::LengthPercentageAuto::Length))
				return false;

			const auto sizeDp = document->GetBox().GetSize(Rml::BoxArea::Margin) / rmlContext->GetDensityIndependentPixelRatio();

			if (std::abs(sizeDp.x - documentSizeDp.x) < 0.5f && std::abs(sizeDp.y - documentSizeDp.y) < 0.5f)
				return limitsChanged;

			documentSizeDp = sizeDp;

			if (owner.m_freeWindowMode)
				return true;

			owner.m_documentSize.x = static_cast<int>(std::lround(sizeDp.x * documentDpRatio));
			owner.m_documentSize.y = static_cast<int>(std::lround(sizeDp.y * documentDpRatio));
			return true;
		}

		void update()
		{
			if (config.offlineRendering)
				return;

			RmlInterfaces::ScopedAccess access(owner);

			if (screenshotState == ScreenshotState::ScreenshotReady)
			{
				if (screenshotCallback)
					screenshotCallback(screenshot);
				screenshotState = ScreenshotState::NoScreenshot;
			}

			if (updating || !renderDone)
				return;

			contentUpdateQueued = false;

			// a detached component draws nothing: its render thread may still be releasing the renderer
			if (backend && !attached)
				return;

			if (!renderInterface)
				return;

			{
				std::scoped_lock lockTimer(timerMutex);
				if (timer) timer->cancel();
			}

			// no frames nobody can see: an off-screen CAMetalLayer hands out drawables at once
			// and the pipeline loses its pacing
			const bool onScreen = isOnScreen();
			// a view AppKit reports hidden or occluded (a remote-desktop or screen-sharing session, a display nobody
			// watches, a window read by its id) still gets the first frame, and the frames after a change of content,
			// size or scale; with nothing changed it gets none, so an idle hidden editor costs nothing
			const auto renderSize = getRenderSize();
			// and a frame presented at another drawable size than the one rendered (a resize the layer had not taken
			// yet) is owed again, until the sizes match or a time bound passes (pulpPresentRetry.h)
			const auto presented = presentedSize.load();
			const bool presentedStale = documentRendered && presented != 0 &&
				(static_cast<int>(presented >> 32) != renderSize.x || static_cast<int>(presented & 0xffffffffu) != renderSize.y);
			const bool presentOwed = presentRetry.owed(presentedStale, interfaces.getSystemInterface().GetElapsedTime());
			if (presentOwed && pendingUpdates == 0)
				pendingUpdates = 1;	// the next frame at the frame rate, not the idle half second
			const bool owed = !documentRendered || changedSinceRender || pendingUpdates > 0 ||
				renderSize.x != renderedSize.x || renderSize.y != renderedSize.y || renderingScale() != renderedScale || presentOwed;
			const bool frameEvents = onScreen || screenshotState == ScreenshotState::RequestScreenshot;
			const bool visible = frameEvents || owed;

			updating = true;
			renderDone = false;

			auto frameEventActive = false;
			bool present = false;
			bool submitWarm = false;	// a frame of a new layout goes to the renderer to be drawn unseen

			{
				std::scoped_lock lock(contextRenderMutex);

				updateRmlContextDimensions();

				if (openGLversion != lastOpenGLversion)
				{
					lastOpenGLversion = openGLversion;
					const bool isAdvanced = lastOpenGLversion >= g_advancedRendererMinimumGLversion || renderType == RmlComponent::Renderer::Metal;
					rmlContext->ActivateTheme("advancedrenderer", isAdvanced);
				}

				owner.evPreUpdate(&owner);

				// the document's onframe handlers animate: only while the view is seen
				if (frameEvents)
					frameEventActive = dispatchFrameEvent();
				else
					lastFrameEventTime = 0.0;

				rmlContext->Update();
				++updateCount;

				const double now = interfaces.getSystemInterface().GetElapsedTime();
				if (updateDocumentSize())
				{
					if (traceFrames())
						std::fprintf(stderr, "GM_DOCSIZE wall_ms=%.2f doc=%dx%d render=%dx%d fixed=%d\n", wallMs(), owner.m_documentSize.x, owner.m_documentSize.y,
							renderSize.x, renderSize.y, owner.m_freeWindowMode ? 0 : 1);
					// the host gives the view the matching size from the main thread, a frame or more later
					if (!owner.m_freeWindowMode)
						resizeHold.documentResized(now);
#if GM_PULP_EDITOR_TEST_HOOKS
					// test builds: GM_PULP_RESIZE_WARM=0 tells the host at once, without drawing the new layout unseen first
					static const bool warmOff = [] { const char* v = std::getenv("GM_PULP_RESIZE_WARM"); return v && *v == '0'; }();
#else
					constexpr bool warmOff = false;
#endif
					if (!warmOff && !owner.m_freeWindowMode && backend && attached && backend->supportsWarmFrames())
					{
						sizeChangePost.begin(now);
						warmSubmitted = false;
						warmDone = false;
					}
					else
					{
						postDocumentSizeChanged();
					}
				}

				// the host is told once the new layout was drawn unseen, or the bound passed
				if (sizeChangePost.pending())
				{
					if (sizeChangePost.due(warmDone.load(), now))
					{
						dropWarmFrame();
						postDocumentSizeChanged();
					}
					else if (!warmSubmitted)
					{
						frameTracker->beginFrame();
						rmlContext->Render();
						frameTracker->endFrame(true);
						renderProxy->finishFrame();
						// the frame on screen is not the one passed on: the next is presented whatever it looks like
						frameTracker->forgetShown();
						warmRequested = true;
						warmSubmitted = true;
						submitWarm = true;
						if (traceFrames())
							std::fprintf(stderr, "GM_WARM_SUBMIT wall_ms=%.2f doc=%dx%d render=%dx%d\n", wallMs(), owner.m_documentSize.x, owner.m_documentSize.y, renderSize.x, renderSize.y);
					}
					pendingUpdates = std::max<uint32_t>(pendingUpdates, 1);
				}

				// drawn now, the new layout would land in the old size: cut off, or with an empty band
#if GM_PULP_EDITOR_TEST_HOOKS
				// test builds: GM_PULP_RESIZE_HOLD=0 draws it anyway, for comparing the transition with and without the hold
				static const bool holdOff = [] { const char* v = std::getenv("GM_PULP_RESIZE_HOLD"); return v && *v == '0'; }();
#else
				constexpr bool holdOff = false;
#endif
				const bool hold = !holdOff && !owner.m_freeWindowMode &&
					resizeHold.held(ResizeHold::mismatch(owner.m_documentSize.x, owner.m_documentSize.y, renderSize.x, renderSize.y), now);
				if (hold)
				{
					// the next update at the frame rate, not the idle pace: the frame follows the host's resize at once
					pendingUpdates = std::max<uint32_t>(pendingUpdates, 1);
					if (traceFrames())
						std::fprintf(stderr, "GM_FRAME_HELD wall_ms=%.2f doc=%dx%d render=%dx%d\n", wallMs(), owner.m_documentSize.x, owner.m_documentSize.y, renderSize.x, renderSize.y);
				}

				// a frame passed on to be drawn unseen and not drawn yet (one the render thread tries again): a frame drawn here
				// too would be drawn with it and never shown
				const bool warmInFlight = submitWarm || (sizeChangePost.pending() && warmSubmitted && !warmDone.load());
				if (visible && !hold && !warmInFlight)
				{
					// presented when it differs from the frame on screen, or when something outside the document asks for
					// one: a first frame, a size or scale that moved, a screenshot, a view that just came on screen
					// GM_PULP_FRAME_TRACKING=0 presents every frame, as before the tracker: for comparing renders
					static const bool trackingOff = [] { const char* v = std::getenv("GM_PULP_FRAME_TRACKING"); return v && std::atoi(v) == 0 && *v == '0'; }();
					const bool forcePresent = trackingOff || !documentRendered || renderSize.x != renderedSize.x || renderSize.y != renderedSize.y ||
						renderingScale() != renderedScale || presentOwed || screenshotState == ScreenshotState::RequestScreenshot ||
						(onScreen && !wasOnScreen);
					frameTracker->beginFrame();
					rmlContext->Render();
					present = frameTracker->endFrame(forcePresent);
					static const bool verify = std::getenv("GM_PULP_FRAME_VERIFY") != nullptr;
					if (verify)
						verifyExpectSame = frameTracker->verdictSame();
					if (present)
						renderProxy->finishFrame();
					// one line per rendered update, whether it was presented
					if (traceFrames())
						std::fprintf(stderr, "GM_FRAME t=%.4f present=%d force=%d wall_ms=%.2f doc=%dx%d render=%dx%d\n", interfaces.getSystemInterface().GetElapsedTime(), present,
							forcePresent, wallMs(), owner.m_documentSize.x, owner.m_documentSize.y, renderSize.x, renderSize.y);
					documentRendered = true;
					changedSinceRender = false;
					if (present)
					{
						renderedSize = renderSize;
						submittedSize = (static_cast<uint64_t>(renderSize.x) << 32) | static_cast<uint32_t>(renderSize.y);
						submittedDocument = owner.m_freeWindowMode ? 0 : (static_cast<uint64_t>(owner.m_documentSize.x) << 32) | static_cast<uint32_t>(owner.m_documentSize.y);
						renderedScale = renderingScale();
					}
				}

				owner.evPostUpdate(&owner);
			}

			const auto t = interfaces.getSystemInterface().GetElapsedTime();
			const auto dt = static_cast<float>(t - time);
			time = t;

			const auto currentFps = (dt > 0) ? (1.0f / dt) : 0.0f;
			fps += (currentFps - fps) * 0.1f;

			// as upstream, including its expression
			if ((std::abs(nextFrameTime) - t) > 0.5f)
				nextFrameTime = t;

			if (targetFPS > 0)
				nextFrameTime += 1.0f / targetFPS;

			if (pendingUpdates > 0)
			{
				--pendingUpdates;
			}
			else if (!frameEventActive)
			{
				rmlContext->RequestNextUpdate(onScreen ? g_onScreenIdleUpdateSeconds : 0.5f);
				auto delay = rmlContext->GetNextUpdateDelay();
				// a running animation asks for an update at every frame: a view that is seen gets one per display frame,
				// a view nobody sees the idle pace
				const float displayRate = backend && attached ? static_cast<float>(backend->displayRefreshRate()) : g_defaultFrameEventFPS;
				delay = std::max<double>(delay, visible ? 1.0f / displayRate : g_hiddenIdleUpdateSeconds);
				nextFrameTime = std::max(nextFrameTime, t + delay);
			}
			else if (targetFPS <= 0)
			{
				nextFrameTime = std::max(nextFrameTime, t + 1.0f / g_defaultFrameEventFPS);
			}

			std::swap(owner.m_postFrameCallbacks, tempPostFrameCallbacks);
			for (const auto& postFrameCallback : tempPostFrameCallbacks)
				postFrameCallback();
			tempPostFrameCallbacks.clear();

			updating = false;

			wasOnScreen = onScreen;

			if (!present && !submitWarm)
			{
				renderDone = true;
			}
			else if (backend && attached)
			{
				// the layer geometry comes from AppKit, which only the main thread may read
				backend->updateDrawableSize();
				backend->triggerRepaint();
			}
			else
			{
				renderDone = true;
			}

			std::scoped_lock lock(timerMutex);
			startNextFrameTimer();
		}

		void createRmlContext(const RmlComponent::ContextCreatedCallback& _contextCreatedCallback)
		{
			if (width <= 0 || height <= 0)
				return;

			RmlInterfaces::ScopedAccess access(owner);

			if (rmlContext)
				return;

			const auto name = "rmlComponent" + std::to_string(++g_contextCounter);
			rmlContext = CreateContext(coreInstance, name, {width, height}, frameTracker.get(), nullptr);

			rmlContext->SetDensityIndependentPixelRatio(renderingScale() * contentScale);
			rmlContext->SetDefaultScrollBehavior(Rml::ScrollBehavior::Smooth, 5.0f);

			if (_contextCreatedCallback)
				_contextCreatedCallback(owner, *rmlContext);

			auto& sys = interfaces.getSystemInterface();
			sys.beginLogRecording();

			// as upstream: some hosts set a locale that breaks float parsing
			(void)setlocale(LC_NUMERIC, "C");

			Rml::String rmlString;
			coreInstance.file_interface->LoadFile(rootRmlFilename, rmlString);

			const std::string key = "<head>";
			const auto pos = rmlString.find(key);
			if (pos != Rml::String::npos)
			{
				auto addTemplate = [&](const std::string& _name)
				{
					const Rml::String templates = R"(<link type="text/template" href=")" + _name + "\"/>";
					rmlString.insert(pos + key.length(), templates);
				};

				if (config.includeDefaultTemplates)
				{
					addTemplate("tus_patchmanager.rml");
					addTemplate("tus_colorpicker.rml");
					addTemplate("tus_settings.rml");
				}

				for (const auto& templateName : config.additionalTemplateFiles)
					addTemplate(templateName);
			}

			documentRendered = false;
			document = rmlContext->LoadDocumentFromMemory(rmlString, rootRmlFilename);

			if (!document)
				throw std::runtime_error("Failed to load RMLUI document: " + rootRmlFilename);

			document->SetAttribute("rmlComponent", static_cast<void*>(&owner));

			documentDpRatio = rmlContext->GetDensityIndependentPixelRatio();
			owner.m_freeWindowMode = document->GetAttribute<Rml::String>("windowMode", "") == "free";

			const Rml::Vector2f s = owner.m_freeWindowMode
				? Rml::Vector2f(document->GetAttribute("windowWidth", 0.0f), document->GetAttribute("windowHeight", 0.0f)) * documentDpRatio
				: document->GetBox().GetSize(Rml::BoxArea::Margin);

			if (s.x > 0 && s.y > 0)
			{
				owner.m_documentSize.x = static_cast<int>(s.x);
				owner.m_documentSize.y = static_cast<int>(s.y);
				documentSizeDp = s / documentDpRatio;
				if (owner.m_freeWindowMode)
					updateDocumentLimits();
			}
			else if (owner.m_freeWindowMode)
				throw std::runtime_error("RMLUI document '" + rootRmlFilename + "' uses windowMode=\"free\", its default size needs to be specified in dp with the windowWidth and windowHeight attributes of the <body> element.");
			else
				throw std::runtime_error("RMLUI document '" + rootRmlFilename + "' has no valid size, explicit default size needs to be specified on the <body> element.");

			document->Show();

			// lay the document out and decode its images now, while the host is creating the editor, as the original
			// does: otherwise the first layout, and every skin image's decode, run when the view enters the host's
			// window (the backing scale becoming known), on the host's main thread, and the window shows empty
			// meanwhile. Image decode does not depend on the scale; the layout at the window's scale stays cheap.
			rmlContext->Update();

			sys.endLogRecording();

			auto logs = sys.getRecordedLogEntries();
			SystemInterface::filterLogEntries(logs, {Rml::Log::LT_ERROR, Rml::Log::LT_ASSERT, Rml::Log::LT_WARNING});

			if (!logs.empty())
			{
				// shown in a message box, as the original does; with no parent the alert service
				// attaches it to the open editor
				std::stringstream ss;
				ss << "Errors while loading RMLUI document '" << rootRmlFilename << "':\n\n";
				for (const auto& log : logs)
					ss << '[' << SystemInterface::logTypeToString(log.first) << "]: " << log.second << '\n';
				genericUI::MessageBox::showOk(genericUI::MessageBox::Icon::Warning, "Error loading RMLUI document", ss.str());
			}

			width = owner.m_documentSize.x;
			height = owner.m_documentSize.y;
		}

		void destroyRmlContext()
		{
			{
				std::scoped_lock lock(timerMutex);
				if (timer) timer->cancel();
			}

			RmlInterfaces::ScopedAccess access(owner);

			if (!rmlContext)
				return;

			contentCallbackArmed = false;
			rmlContext->SetContentChangedCallback({});
			rmlContext->UnloadAllDocuments();
			Rml::RemoveContext(coreInstance, rmlContext->GetName());
			rmlContext = nullptr;
			documentRendered = false;
			document = nullptr;

			coreInstance.factory->ClearStyleSheetCache();
			Rml::ReleaseRenderManagers(coreInstance);
		}
	};

	// ---- RmlComponent

	RmlComponent::RmlComponent(RmlInterfaces& _interfaces, DataProvider& _dataProvider, std::string _rootRmlFilename, const float _contentScale, const ContextCreatedCallback& _contextCreatedCallback, const DocumentLoadFailedCallback& _docLoadFailedCallback, const RmlComponentConfig& _config)
		: m_rmlInterfaces(_interfaces)
	{
		m_impl = std::make_unique<RmlComponentImpl>(*this, _interfaces, _dataProvider, std::move(_rootRmlFilename), _contentScale, _config);
		auto& d = *m_impl;

		if (_config.refreshRateLimitHz > 0 && _config.refreshRateLimitHz <= 300)
			d.targetFPS = static_cast<float>(_config.refreshRateLimitHz);

		d.frameCap = frameCapFromEnvironment();
		if (d.frameCap)
			d.targetFPS = static_cast<float>(d.frameCap);

		d.renderProxy.reset(new RendererProxy(d.coreInstance, d.dataProvider));
		d.publishTextureLimit();
		d.frameTracker = std::make_unique<FrameChangeTracker>(d.coreInstance, *d.renderProxy);
		d.frameTracker->setKeepAll(std::getenv("GM_PULP_FRAME_VERIFY") != nullptr);
		d.frameTracker->setBlindToDraws(std::getenv("GM_PULP_FRAME_VERIFY_BLIND") != nullptr);

		// the platform's backend (Metal on macOS) or a test's; there is no software renderer here
		if (!_config.offlineRendering)
		{
			d.backend = renderBackendFactory() ? renderBackendFactory()() : createDefaultRenderBackend(_config.disableMetalRenderer);
			if (d.backend)
				d.backend->setListener(m_impl.get());
		}
		if (!d.backend)
			logRenderer("none", {}, 0, 0, d.frameCap);

		{
			RmlInterfaces::ScopedAccess access(*this);

			for (const auto& file : d.dataProvider.getAllFilenames())
			{
				if (baseLib::filesystem::hasExtension(file, ".ttf"))
				{
					Rml::Log::Message(Rml::Log::LT_INFO, "Loading font face from file %s", file.c_str());
					Rml::LoadFontFace(d.coreInstance, file, true);
				}
			}

			if (_config.systemFallbackFonts)
				m_rmlInterfaces.loadSystemFallbackFonts();
		}

		try
		{
			d.createRmlContext(_contextCreatedCallback);
		}
		catch (std::runtime_error& e)
		{
			Rml::Log::Message(Rml::Log::LT_ERROR, "%s", e.what());
			if (d.rmlContext)
				_docLoadFailedCallback(*this, *d.rmlContext);
			d.destroyRmlContext();
			throw;
		}

		// RCSS cursor: <name> drives the OS cursor over the surface. Installed only once
		// construction can no longer fail, as upstream.
		m_rmlInterfaces.getSystemInterface().setCursorChangedCallback([this](const Rml::String& _name)
		{
			auto& impl = *m_impl;
			impl.rmlCursor = _name;
#if GM_PULP_NATIVE_SURFACE
			if (!impl.cornerCursor && impl.backend && impl.backend->hasSurface())
				impl.backend->setCursor(translateRmlCursor(_name));
#endif
		});

		d.updating = false;
		d.renderDone = !d.backend;
		if (d.contentCallback && d.rmlContext)
		{
			RmlInterfaces::ScopedAccess access(*this);
			d.rmlContext->SetContentChangedCallback([&d] { d.onContentChanged(); });
			d.contentCallbackArmed = true;
		}
		d.enqueueUpdate();
	}

	RmlComponent::~RmlComponent()
	{
		m_rmlInterfaces.getSystemInterface().setCursorChangedCallback({});
#if GM_PULP_NATIVE_SURFACE
		if (m_impl->backend && m_impl->backend->hasSurface())
			m_impl->backend->setInputHandler({});
#endif

		auto& d = *m_impl;
		d.editorClosing.store(true, std::memory_order_release);
		if (d.backend && !d.renderingStopped)
		{
			d.backend->detach();
			// the render thread may still be inside backendClosing, which uses the proxy and the interface below
			d.backend->waitForTeardown();
		}
		d.cancelRendererRelease();
		d.renderProxy->setRenderer(nullptr, g_renderConfigNone);

		enableDebugger(false);

		d.destroyRmlContext();
	}

	void RmlComponent::stopRendering()
	{
		// as the destructor does it, ahead of an owner that takes the element tree apart first: the render thread
		// stops and leaves backendClosing before anything it might still reach is destroyed
		auto& d = *m_impl;
		if (!d.backend || d.renderingStopped)
			return;
		d.renderingStopped = true;
		d.editorClosing.store(true, std::memory_order_release);
		d.backend->detach();
		d.backend->waitForTeardown();
	}

	Rml::ElementDocument* RmlComponent::getDocument() const { return m_impl->document; }
	Rml::Context* RmlComponent::getContext() const { return m_impl->rmlContext; }
	bool RmlComponent::isOnScreen() const { return m_impl->isOnScreen(); }
	uint64_t RmlComponent::getRenderedFrameCount() const { return m_impl->renderedFrames.load(); }
	uint64_t RmlComponent::getWarmFrameCount() const { return m_impl->warmFrames.load(); }
	uint64_t RmlComponent::getUpdateCount() const { return m_impl->updateCount.load(); }
	void RmlComponent::setPresentObserver(PresentObserver _observer)
	{
		std::scoped_lock lock(m_impl->presentObserverMutex);
		m_impl->presentObserver = std::move(_observer);
	}
	std::pair<int, int> RmlComponent::getSubmittedFrameSize() const
	{
		const auto s = m_impl->submittedSize.load();
		return {static_cast<int>(s >> 32), static_cast<int>(s & 0xffffffffu)};
	}
	std::pair<int, int> RmlComponent::getPresentedFrameSize() const
	{
		const auto s = m_impl->presentedSize.load();
		return {static_cast<int>(s >> 32), static_cast<int>(s & 0xffffffffu)};
	}
	RmlComponent::Renderer RmlComponent::getRenderer() const { return m_impl->renderType; }

	void RmlComponent::setFreeWindowScale(const float _scale)
	{
		if (m_impl->freeWindowScale == _scale)
			return;
		m_impl->freeWindowScale = _scale;
		m_impl->enqueueUpdate();
	}

	void RmlComponent::resize(const int _width, const int _height)
	{
		setSize(_width, _height);
		m_impl->renderDone = true;
		m_impl->updating = false;
		m_impl->update();
	}

	void RmlComponent::requestUpdate(const Rml::Element* _elem)
	{
		if (!_elem)
			return;
		if (auto* comp = fromElement(_elem))
			comp->enqueueUpdate();
		else if (auto* context = _elem->GetContext())
			context->RequestNextUpdate(0.0f);
	}

	bool RmlComponent::isShiftDown() const
	{
#if GM_PULP_NATIVE_SURFACE
		return (pulpInput::toRmlModifiers(m_impl->currentModifiers) & Rml::Input::KM_SHIFT) != 0;
#else
		return false;
#endif
	}

	RmlComponent* RmlComponent::fromElement(const Rml::Element* _element)
	{
		if (!_element)
			return nullptr;
		auto* doc = _element->GetOwnerDocument();
		if (!doc)
			return nullptr;
		auto* p = doc->GetAttribute<void*>("rmlComponent", nullptr);
		if (!p)
		{
			// the temporary drag and drop document has none: search the context's documents
			auto* context = _element->GetContext();
			if (!context)
				return nullptr;
			for (int i = 0; i < context->GetNumDocuments(); ++i)
			{
				doc = context->GetDocument(i);
				p = doc->GetAttribute<void*>("rmlComponent", nullptr);
				if (p)
					break;
			}
		}
		return static_cast<RmlComponent*>(p);
	}

	void RmlComponent::enqueueUpdate() { m_impl->enqueueUpdate(); }
	void RmlComponent::onRendererChanged() const { m_impl->onRendererChanged(); }

	void RmlComponent::enableDebugger(const bool _enable)
	{
		auto& d = *m_impl;
		if (_enable == d.debuggerActive)
			return;
		d.debuggerActive = _enable;
		if (_enable)
		{
			Rml::Debugger::Initialise(d.rmlContext);
			Rml::Debugger::SetVisible(true);
		}
		else
		{
			Rml::Debugger::Shutdown();
		}
	}

	bool RmlComponent::takeScreenshot(const ScreenshotCallback& _callback)
	{
		if (!_callback)
			return false;

		RmlInterfaces::ScopedAccess access(*this);

		auto& d = *m_impl;
		if (!d.rmlContext || !d.renderInterface || (d.backend && !d.attached))
			return false;
		if (d.screenshotState != ScreenshotState::NoScreenshot)
			return false;

		d.screenshotState = ScreenshotState::RequestScreenshot;
		d.screenshotCallback = _callback;
		d.enqueueUpdate();
		return true;
	}

	bool RmlComponent::supportsPowerOfTwo() const { return m_impl->renderProxy->supportsNpotTextures(); }
	uint32_t RmlComponent::getMaximumTextureSize() const { return m_impl->renderProxy->getMaximumTextureSize(); }
	uint32_t RmlComponent::getValidTextureSize(const uint32_t _size) const
	{
		return m_impl->renderProxy ? m_impl->renderProxy->getValidTextureSize(_size) : _size;
	}

	Rml::Element* RmlComponent::getLastElementByGetComponentAt() const { return nullptr; }

	bool RmlComponent::attach(void* _parentView)
	{
		auto& d = *m_impl;
		if (!d.backend || d.attached)
			return d.attached;
#if !defined(__APPLE__)
		d.makeMainThreadScope();
#endif
		d.cancelRendererRelease();
		d.frameTracker->forgetShown();
		d.dropWarmFrame();
		d.attached = d.backend->attachTo(_parentView);
		if (d.attached)
		{
#if GM_PULP_NATIVE_SURFACE
			pulp::native::InputHandler handler;
			handler.pointer = [this](const pulp::native::PointerEvent& _e) { onPointer(_e); };
			handler.wheel = [this](const pulp::native::WheelEvent& _e) { onWheel(_e); };
			handler.key = [this](const pulp::native::KeyEvent& _e) { return onKey(_e); };
			handler.text = [this](const std::string& _t) { onText(_t); };
			handler.focus = [this](const pulp::native::FocusEvent& _e) { onFocus(_e.focused); };
			handler.drop = [this](const pulp::native::DropEvent& _e) { return onFileDrag(_e); };
			d.backend->setInputHandler(std::move(handler));
#endif
			if (d.width > 0 && d.height > 0)
				d.backend->setViewSize(d.width, d.height);
			d.backend->updateDrawableSize();
			resized();
			visibilityChanged();
		}
		return d.attached;
	}

	void RmlComponent::detach()
	{
		auto& d = *m_impl;
		if (!d.attached)
			return;
		d.backend->detach();
		d.attached = false;
		d.renderDone = true;
		d.dropWarmFrame();
	}

	void RmlComponent::invalidate()
	{
		auto& d = *m_impl;
		if (d.backend)
			d.backend->invalidate();
		d.attached = false;
		d.renderDone = true;
		d.dropWarmFrame();
	}

	void RmlComponent::setSize(const int _width, const int _height)
	{
		auto& d = *m_impl;
		if (d.width == _width && d.height == _height)
			return;
		d.width = _width;
		d.height = _height;
		if (traceFrames())
			std::fprintf(stderr, "GM_SETSIZE wall_ms=%.2f size=%dx%d\n", wallMs(), _width, _height);
		if (d.backend && d.attached)
			d.backend->setViewSize(_width, _height);
		resized();
	}

	int RmlComponent::getWidth() const { return m_impl->width; }
	int RmlComponent::getHeight() const { return m_impl->height; }
	float RmlComponent::getOpenGLRenderingScale() const { return m_impl->renderingScale(); }

	void* RmlComponent::getNativeView() const
	{
		auto& d = *m_impl;
		return d.backend && d.attached ? d.backend->nativeView() : nullptr;
	}

	int RmlComponent::getWindowEventFd() const
	{
		auto& d = *m_impl;
		return d.backend && d.attached ? d.backend->eventFd() : -1;
	}

	void RmlComponent::dispatchWindowEvents()
	{
		auto& d = *m_impl;
		if (d.backend && d.attached)
			d.backend->dispatchEvents();
	}

	void RmlComponent::visibilityChanged()
	{
		// redraw as soon as possible instead of waiting for the next scheduled frame; the first frame on screen is
		// started at once, so the host's window shows the editor rather than an empty view
		if (!isOnScreen())
			return;
		auto& d = *m_impl;
		if (!d.documentRendered && d.renderDone && !d.updating)
			d.update();
		else
			enqueueUpdate();
	}

	void RmlComponent::resized()
	{
		auto& d = *m_impl;
		{
			RmlInterfaces::ScopedAccess access(*this);
			d.updateRmlContextDimensions();

			std::scoped_lock lock(d.timerMutex);
			d.nextFrameTime = d.interfaces.getSystemInterface().GetElapsedTime();
			d.startNextFrameTimer();
		}
	}
}

namespace juceRmlUi
{
	void RmlComponent::setCornerResizer(const int _size, std::function<void(CornerResize, double, double)> _onDrag)
	{
		auto& d = *m_impl;
		d.cornerSize = _onDrag ? _size : 0;
		d.cornerDrag = std::move(_onDrag);
	}

	bool RmlComponent::hasKeyboardFocus() const
	{
		return m_impl->keyboardFocus;
	}
}

#if GM_PULP_NATIVE_SURFACE
namespace juceRmlUi
{
	using namespace pulp::native;

	// ---- input, step for step as upstream's mouse*, keyPressed, keyStateChanged,
	// modifierKeysChanged, focusLost and focusGained

	namespace
	{
		Rml::Vector2i toRmlPosition(const RmlComponent& _c, const double _x, const double _y)
		{
			const auto s = _c.getOpenGLRenderingScale();
			return {static_cast<int>(std::lround(_x * s)), static_cast<int>(std::lround(_y * s))};
		}
	}

	void RmlComponent::onPointer(const PointerEvent& _e)
	{
		auto& d = *m_impl;
		if (!d.rmlContext)
			return;

		// the window's corner resizer comes before the document, as the framework window's corner component sits above it
		if (d.cornerSize > 0 && d.cornerDrag)
		{
			const bool surface = d.backend && d.backend->hasSurface();
			const bool inCorner = _e.x >= d.width - d.cornerSize && _e.y >= d.height - d.cornerSize && _e.x <= d.width && _e.y <= d.height;
			// the pointer where the drag measures it: on the screen, or in the view without one
			double px = _e.x, py = _e.y;
			const bool onScreen = d.attached && d.backend && d.backend->viewPointToScreen(_e.x, _e.y, px, py);
			if (d.cornerDragging)
			{
				// the view left or joined a window mid-drag: the two positions are not comparable, and the step asks for
				// nothing (letting go asks for nothing in any case)
				const bool comparable = onScreen == d.cornerOnScreen;
				if (!comparable)
					px = d.cornerStartX, py = d.cornerStartY;
				if (comparable && (_e.kind == PointerKind::drag || _e.kind == PointerKind::move))
					d.cornerDrag(CornerResize::Drag, px - d.cornerStartX, py - d.cornerStartY);
				else if (_e.kind == PointerKind::up)
				{
					d.cornerDragging = false;
					d.cornerDrag(CornerResize::End, px - d.cornerStartX, py - d.cornerStartY);
				}
				return;
			}
			if (_e.kind == PointerKind::down && inCorner && _e.button == PointerButton::left)
			{
				d.cornerDragging = true;
				d.cornerOnScreen = onScreen;
				d.cornerStartX = px;
				d.cornerStartY = py;
				d.cornerDrag(CornerResize::Begin, 0.0, 0.0);
				return;
			}
			const bool over = inCorner && _e.kind != PointerKind::leave;
			if (over != d.cornerCursor && surface)
			{
				d.cornerCursor = over;
				d.backend->setCursor(over ? Cursor::resize_diagonal_nwse : translateRmlCursor(d.rmlCursor));
			}
		}

		d.currentModifiers = _e.modifiers;
		const int mods = pulpInput::toRmlModifiers(_e.modifiers);

		{
			RmlInterfaces::ScopedAccess access(*this);
			const auto pos = toRmlPosition(*this, _e.x, _e.y);

			// before the first render a click can crash RmlUi (B2); a move only hovers
			if (!d.documentRendered && _e.kind != PointerKind::move && _e.kind != PointerKind::leave && _e.kind != PointerKind::enter)
			{
				++d.inputDroppedBeforeFirstRender;
				return;
			}

			switch (_e.kind)
			{
			case PointerKind::down:
				d.pointerDown = true;
				d.shortcutArmed = true;
				d.rmlContext->ProcessMouseMove(pos.x, pos.y, mods);
				d.rmlContext->ProcessMouseButtonDown(pulpInput::toRmlMouseButton(_e), mods);
				break;
			case PointerKind::up:
			{
				d.pointerDown = false;
				const int button = pulpInput::toRmlMouseButton(_e);
				d.rmlContext->ProcessMouseButtonUp(button, mods);
				if (!d.rmlContext->GetHoverElement())
				{
					// a release with no hovered element: hand it to the documents, as upstream
					Rml::Dictionary parameters;
					parameters["mouse_x"] = pos.x;
					parameters["mouse_y"] = pos.y;
					parameters["button"] = button;
					static constexpr const char* modifierNames[] = {"ctrl_key", "shift_key", "alt_key", "meta_key", "caps_lock_key", "num_lock_key", "scroll_lock_key"};
					for (int i = 0; i < 7; ++i)
						parameters[modifierNames[i]] = (mods & (1 << i)) ? 1 : 0;
					for (int i = 0; i < d.rmlContext->GetNumDocuments(); ++i)
						if (auto* document = d.rmlContext->GetDocument(i))
							document->DispatchEvent(Rml::EventId::Mouseup, parameters);
				}
				break;
			}
			case PointerKind::move:
			case PointerKind::enter:
				d.rmlContext->ProcessMouseMove(pos.x, pos.y, mods);
				break;
			case PointerKind::drag:
				d.rmlContext->ProcessMouseMove(pos.x, pos.y, mods);
				// out-of-bounds drags turn into OS file drags in the drag and drop slice
				break;
			case PointerKind::leave:
				d.rmlContext->ProcessMouseLeave();
				break;
			}
			// a click moves the document's focus: the keyboard is held only for what took it (a field, a list), and a
			// click on a knob or the background leaves the host's keys with the host
			if (_e.kind == PointerKind::down || _e.kind == PointerKind::up)
				d.syncKeyboardHold();
		}
		d.enqueueUpdate();
	}

	void RmlComponent::onWheel(const WheelEvent& _e)
	{
		auto& d = *m_impl;
		if (!d.rmlContext)
			return;
		if (!d.documentRendered)
		{
			++d.inputDroppedBeforeFirstRender;
			return;
		}
		{
			RmlInterfaces::ScopedAccess access(*this);
			d.rmlContext->ProcessMouseWheel(pulpInput::toRmlWheel(_e), pulpInput::toRmlModifiers(_e.modifiers));
		}
		d.enqueueUpdate();
	}

	bool RmlComponent::onKey(const KeyEvent& _e)
	{
		auto& d = *m_impl;
		if (!d.rmlContext)
			return false;

		// RmlUi's Process* return false when the event was consumed
		auto consumed = [](const bool _result) { return !_result; };

		RmlInterfaces::ScopedAccess access(*this);

		const bool isModifier = _e.key == Key::shift_left || _e.key == Key::shift_right || _e.key == Key::control_left || _e.key == Key::control_right ||
			_e.key == Key::option_left || _e.key == Key::option_right || _e.key == Key::command_left || _e.key == Key::command_right ||
			_e.key == Key::caps_lock || _e.key == Key::function;

		if (isModifier)
		{
			// upstream modifierKeysChanged: Shift goes out as the left Shift key, other
			// modifiers as KI_UNKNOWN, with the new modifier state
			d.currentModifiers = _e.modifiers;
			const bool shift = _e.key == Key::shift_left || _e.key == Key::shift_right;
			const auto key = shift ? Rml::Input::KI_LSHIFT : Rml::Input::KI_UNKNOWN;
			if (_e.kind == KeyKind::down)
				d.rmlContext->ProcessKeyDown(key, pulpInput::toRmlModifiers(_e.modifiers));
			else
				d.rmlContext->ProcessKeyUp(key, pulpInput::toRmlModifiers(_e.modifiers));
			d.enqueueUpdate();
			return false;	// modifier state stays the host's as well
		}

		if (d.shortcutKeys)
		{
			const auto pressed = std::find(d.shortcutPressed.begin(), d.shortcutPressed.end(), _e.key);
			if (_e.kind == KeyKind::up)
			{
				if (pressed != d.shortcutPressed.end())
				{
					d.shortcutPressed.erase(pressed);
					return true;
				}
			}
			else if (_e.repeat && pressed != d.shortcutPressed.end())
			{
				return true;
			}
			else
			{
				constexpr uint32_t blocking = pulp::native::modifier_shift | pulp::native::modifier_control | pulp::native::modifier_option | pulp::native::modifier_command;
				const bool shortcutKey = _e.key == Key::up || _e.key == Key::down || _e.key == Key::left_bracket || _e.key == Key::right_bracket;
				// only a plain key, with the document holding nothing (no field, list or menu: they keep their own keys) and no
				// pointer button down (a knob being dragged)
				if (shortcutKey && !_e.repeat && d.shortcutArmed && !d.pointerDown && !(_e.modifiers & blocking) &&
					d.naturalHold() == pulp::native::KeyboardFocus::none && d.shortcutKeys(_e))
				{
					d.shortcutPressed.push_back(_e.key);
					return true;
				}
			}
		}

		const int mods = pulpInput::toRmlModifiers(_e.modifiers);
		const auto key = pulpInput::toRmlKey(_e.key);
		bool res = false;
		d.textHandledByKey = false;

		if (_e.kind == KeyKind::down)
		{
			// one entry per held key, auto-repeat included
			const auto held = std::find_if(d.pressedKeys.begin(), d.pressedKeys.end(), [&](const auto& _k) { return _k.key == _e.key; });
			if (held == d.pressedKeys.end())
				d.pressedKeys.push_back({_e.key, _e.modifiers});

			const auto* focus = d.rmlContext->GetFocusElement();
			const auto text = pulpInput::textForKey(_e, focus && focus->GetTagName() == "textarea");
			if (!text.empty() && consumed(d.rmlContext->ProcessTextInput(text)))
				res = true;

			if (key != Rml::Input::KI_UNKNOWN && consumed(d.rmlContext->ProcessKeyDown(key, mods)))
				res = true;

			// An unconsumed key goes on to the surface's text input, which would type the
			// same character again: drop that one.
			d.textHandledByKey = !text.empty() && !res;
		}
		else
		{
			const auto it = std::find_if(d.pressedKeys.begin(), d.pressedKeys.end(), [&](const auto& _k) { return _k.key == _e.key; });
			if (it != d.pressedKeys.end())
			{
				d.pressedKeys.erase(it);
				if (consumed(d.rmlContext->ProcessKeyUp(key, mods)))
					res = true;
			}
		}

		// Enter or Escape can end a field's focus
		d.syncKeyboardHold();
		// A surface that sends a key's character apart from the key (Win32) leaves the character out of the key
		// event: a printable key RmlUi consumed would then never become text. In a text field it is declined, so the
		// surface sends its character as text input, which types it.
		if (res && _e.kind == KeyKind::down && pulpInput::characterFollowsKey(_e) && d.wantedHold() == pulp::native::KeyboardFocus::text)
			res = false;
		if (res)
			d.enqueueUpdate();
		return res;
	}

	void RmlComponent::onText(const std::string& _text)
	{
		auto& d = *m_impl;
		// The key handler already typed this key's character, as upstream types the original framework's
		// text character; the surface's text input for the same key is dropped.
		if (d.textHandledByKey)
		{
			d.textHandledByKey = false;
			return;
		}
		if (!d.rmlContext || _text.empty())
			return;
		{
			RmlInterfaces::ScopedAccess access(*this);
			d.rmlContext->ProcessTextInput(_text);
		}
		d.enqueueUpdate();
	}

	namespace
	{
		struct FileDragSource final : DragSource
		{
			FileDragSource(Rml::Element* _element, std::vector<std::string> _files) : DragSource(_element), files(std::move(_files)) {}

			std::unique_ptr<DragData> createDragData() override
			{
				auto data = std::make_unique<FileDragData>();
				data->files = files;
				return data;
			}

			std::vector<std::string> files;
		};
	}

	bool RmlComponent::onFileDrag(const pulp::native::DropEvent& _e)
	{
		auto& d = *m_impl;
		if (!d.rmlContext || !d.document || !d.documentRendered)
			return false;
		bool accepted = true;
		{
			RmlInterfaces::ScopedAccess access(*this);
			const auto pos = toRmlPosition(*this, _e.x, _e.y);
			switch (_e.phase)
			{
			case pulp::native::DropPhase::enter:
				if (!d.fileDraggable)
				{
					// as upstream: a stand-in element under the pointer carries the files, and an injected press and
					// small moves start an RmlUi drag of it, so the document's drop targets see an ordinary drag
					constexpr float size = 100.0f;
					Rml::ElementPtr draggable = d.document->CreateElement("div");
					d.fileDragSource = std::make_unique<FileDragSource>(draggable.get(), _e.paths);
					draggable->SetProperty(Rml::PropertyId::Position, Rml::Property(Rml::Style::Position::Absolute));
					draggable->SetProperty(Rml::PropertyId::Left, Rml::Property(static_cast<float>(pos.x) - size / 2.0f, Rml::Unit::PX));
					draggable->SetProperty(Rml::PropertyId::Top, Rml::Property(static_cast<float>(pos.y) - size / 2.0f, Rml::Unit::PX));
					draggable->SetProperty(Rml::PropertyId::Width, Rml::Property(size, Rml::Unit::PX));
					draggable->SetProperty(Rml::PropertyId::Height, Rml::Property(size, Rml::Unit::PX));
					draggable->SetProperty(Rml::PropertyId::ZIndex, Rml::Property(1000, Rml::Unit::NUMBER));
					draggable->SetProperty(Rml::PropertyId::Drag, Rml::Style::Drag::DragDrop);
					d.fileDraggable = d.document->AppendChild(std::move(draggable));
					d.rmlContext->Update();
					d.rmlContext->ProcessMouseMove(pos.x, pos.y, 0);
					d.rmlContext->ProcessMouseButtonDown(0, 0);
					d.rmlContext->ProcessMouseMove(pos.x + 1, pos.y - 1, 0);
					d.rmlContext->ProcessMouseMove(pos.x - 1, pos.y + 1, 0);
					d.rmlContext->ProcessMouseMove(pos.x, pos.y, 0);
				}
				break;
			case pulp::native::DropPhase::move:
				if (d.fileDraggable)
					d.rmlContext->ProcessMouseMove(pos.x, pos.y, 0);
				break;
			case pulp::native::DropPhase::exit:
			case pulp::native::DropPhase::drop:
				if (d.fileDraggable)
				{
					if (_e.phase == pulp::native::DropPhase::drop)
						d.rmlContext->ProcessMouseButtonUp(0, 0);
					d.fileDraggable->GetParentNode()->RemoveChild(d.fileDraggable);
					d.fileDraggable = nullptr;
					d.fileDragSource.reset();
				}
				if (_e.phase == pulp::native::DropPhase::exit)
					d.rmlContext->ProcessMouseLeave();
				accepted = _e.phase == pulp::native::DropPhase::drop;
				break;
			}
		}
		d.enqueueUpdate();
		return accepted;
	}

	void RmlComponent::onFocus(const bool _focused)
	{
		auto& d = *m_impl;
		if (_focused == d.keyboardFocus)
			return;
		d.keyboardFocus = _focused;

		if (!_focused)
		{
			d.shortcutArmed = false;
			d.shortcutPressed.clear();
			RmlInterfaces::ScopedAccess access(*this);
			if (d.rmlContext)
			{
				d.rmlContext->ProcessMouseLeave();
				// key-ups only reach a focused editor: release everything still held
				std::vector<RmlComponentImpl::PressedKey> released;
				released.swap(d.pressedKeys);
				for (const auto& k : released)
					d.rmlContext->ProcessKeyUp(pulpInput::toRmlKey(k.key), pulpInput::toRmlModifiers(k.modifiers));
			}
			evFocusLost(this);
		}
		d.enqueueUpdate();
	}

	void RmlComponent::setShortcutKeys(std::function<bool(const pulp::native::KeyEvent&)> _shortcut)
	{
		m_impl->shortcutKeys = std::move(_shortcut);
	}

	int RmlComponent::keyboardHold() const
	{
		auto& d = *m_impl;
		return d.backend && d.backend->hasSurface() ? static_cast<int>(d.backend->keyboardFocus()) : 0;
	}
}
#else
namespace juceRmlUi
{
	// no native surface on this platform yet: no input reaches the component
	void RmlComponent::onPointer(const pulp::native::PointerEvent&) {}
	void RmlComponent::onWheel(const pulp::native::WheelEvent&) {}
	bool RmlComponent::onKey(const pulp::native::KeyEvent&) { return false; }
	void RmlComponent::onText(const std::string&) {}
	void RmlComponent::onFocus(const bool _focused) { m_impl->keyboardFocus = _focused; }
	bool RmlComponent::onFileDrag(const pulp::native::DropEvent&) { return false; }
	int RmlComponent::keyboardHold() const { return 0; }
	void RmlComponent::setShortcutKeys(std::function<bool(const pulp::native::KeyEvent&)>) {}
}
#endif
