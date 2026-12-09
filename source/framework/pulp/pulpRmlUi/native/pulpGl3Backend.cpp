// The OpenGL 3 backend (pulpGl3Backend.h). The renderer setup and the frame follow upstream's framework OpenGL path
// (juceRmlComponent.cpp: newOpenGLContextCreated, renderOpenGL): version and texture limit from the context, GL3
// renderer config, a black clear, the proxy's command list replayed until empty, a BGRA readback for screenshots.

#if defined(__linux__)
// before glad: its macros break the EGL prototypes otherwise
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif

#include "pulpGl3Backend.h"
#include "pulpGl3Loader.h"

#include "juceRmlUi/juceRmlComponent.h"
#include "juceRmlUi/RmlUi_Renderer_GL3.h"

#include "RmlUi/Core/Log.h"

#if GM_PULP_NATIVE_SURFACE
#include <pulp/native/gl_surface.hpp>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

namespace juceRmlUi
{
	namespace
	{
		constexpr RendererProxy::RendererConfig g_renderConfigGL3{true, true, true};
		constexpr uint32_t g_minimumGlVersion = 33;

		// ---- an offscreen OpenGL context, current on the render thread

		class OffscreenContext
		{
		public:
			virtual ~OffscreenContext() = default;
			// render thread
			virtual bool makeCurrent() = 0;
			virtual void releaseCurrent() = 0;
		};

#if GM_PULP_NATIVE_SURFACE
		// Pulp's offscreen GlSurface (CGL on macOS); its own framebuffer is not used, the backend sizes its own
		class SurfaceContext final : public OffscreenContext
		{
		public:
			static std::unique_ptr<OffscreenContext> create()
			{
				pulp::native::GlSurfaceOptions options;
				options.requests = {{3, 3, pulp::native::GlProfile::core, 0}};
				auto surface = pulp::native::GlSurface::create_offscreen(16, 16, options);
				if (!surface)
					return {};
				auto c = std::make_unique<SurfaceContext>();
				c->m_surface = std::move(surface);
				return c;
			}
			bool makeCurrent() override { return m_surface->context().make_current(); }
			void releaseCurrent() override { m_surface->context().release_current(); }

		private:
			std::unique_ptr<pulp::native::GlSurface> m_surface;
		};
#endif
#if defined(__linux__)
		// EGL without a window: Mesa's surfaceless platform (llvmpipe when there is no GPU), a 3.3 core context made
		// current with no surface (EGL_KHR_surfaceless_context)
		class EglContext final : public OffscreenContext
		{
		public:
			static std::unique_ptr<OffscreenContext> create()
			{
				auto c = std::make_unique<EglContext>();
				return c->init() ? std::move(c) : nullptr;
			}
			~EglContext() override
			{
				if (m_display != EGL_NO_DISPLAY)
				{
					if (m_context != EGL_NO_CONTEXT)
						eglDestroyContext(m_display, m_context);
					eglTerminate(m_display);
				}
			}
			bool makeCurrent() override { return eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, m_context) == EGL_TRUE; }
			void releaseCurrent() override { eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); }

		private:
			bool init()
			{
				auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
				if (getPlatformDisplay)
					m_display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
				if (m_display == EGL_NO_DISPLAY)
					m_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
				if (m_display == EGL_NO_DISPLAY || !eglInitialize(m_display, nullptr, nullptr))
					return false;
				if (!eglBindAPI(EGL_OPENGL_API))
					return false;
				const EGLint configAttribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
				EGLConfig config = nullptr;
				EGLint count = 0;
				if (!eglChooseConfig(m_display, configAttribs, &config, 1, &count) || count < 1)
					config = nullptr;	// EGL_KHR_no_config_context: no config needed
				const EGLint contextAttribs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
					EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
				m_context = eglCreateContext(m_display, config, EGL_NO_CONTEXT, contextAttribs);
				return m_context != EGL_NO_CONTEXT;
			}

			EGLDisplay m_display = EGL_NO_DISPLAY;
			EGLContext m_context = EGL_NO_CONTEXT;
		};
#endif

		std::unique_ptr<OffscreenContext> createOffscreenContext()
		{
#if GM_PULP_NATIVE_SURFACE
			if (auto context = SurfaceContext::create())
				return context;
#endif
#if defined(__linux__)
			// the X11 surface has no offscreen context: Mesa's surfaceless EGL serves captures and tests there
			return EglContext::create();
#else
			return {};
#endif
		}

		bool isSoftwareRenderer(std::string _renderer)
		{
			std::transform(_renderer.begin(), _renderer.end(), _renderer.begin(), [](const unsigned char _c) { return static_cast<char>(std::tolower(_c)); });
			for (const char* s : {"llvmpipe", "softpipe", "swrast", "gdi generic", "software", "microsoft basic render"})
				if (_renderer.find(s) != std::string::npos)
					return true;
			return false;
		}

		// The GL3 renderer for the context current on this thread, or null with the reason logged. Sets the version the
		// component's theme switch reads and the proxy's texture limit, and logs the renderer line.
		std::unique_ptr<Rml::RenderInterface> createGl3RenderInterface(Rml::CoreInstance& _core, RendererProxy& _proxy, const int _frameCap,
			const bool _allowSoftware, const char* _surface, uint32_t& _glVersion)
		{
			if (!gl3::loadGl())
			{
				Rml::Log::Message(_core, Rml::Log::LT_ERROR, "OpenGL: no 3.3 core entry points in this context");
				logRenderer("none", {}, 0, 0, _frameCap);
				return {};
			}
			const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
			const std::string rendererName = renderer ? renderer : "";
			const bool software = isSoftwareRenderer(rendererName);

			while (glGetError() != GL_NO_ERROR) {}
			GLint major = 0, minor = 0;
			glGetIntegerv(GL_MAJOR_VERSION, &major);
			glGetIntegerv(GL_MINOR_VERSION, &minor);
			_glVersion = glGetError() == GL_NO_ERROR ? static_cast<uint32_t>(major * 10 + minor) : 20;
			GLint maxSize = 0;
			glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);

			if (_glVersion < g_minimumGlVersion || (software && !_allowSoftware))
			{
				Rml::Log::Message(_core, Rml::Log::LT_ERROR, "OpenGL %d.%d (%s): no GL3 renderer", major, minor, rendererName.c_str());
				logRenderer("none", rendererName, 0, 0, _frameCap);
				return {};
			}

			// as upstream's GL3 path
			_proxy.setTextureParameters(static_cast<uint32_t>(maxSize), true);
			logRenderer(software ? "gl3-software" : "gl3", rendererName, _proxy.getMaximumTextureSize(), static_cast<uint32_t>(maxSize), _frameCap, _surface);
			return std::make_unique<RenderInterface_GL3>(_core);
		}

		class Gl3OffscreenBackend final : public RenderBackend
		{
		public:
			Gl3OffscreenBackend(std::unique_ptr<OffscreenContext> _context, const Gl3OffscreenOptions& _options)
				: m_context(std::move(_context)), m_options(_options)
			{
			}

			~Gl3OffscreenBackend() override { stop(); }

			Kind kind() const override { return Kind::Gl3; }
			void setListener(Listener* _listener) override { m_listener = _listener; }

			bool attachTo(void*) override
			{
				if (m_thread)
					return true;
				m_exit = false;
				m_thread = std::make_unique<std::thread>([this] { renderLoop(); });
				return true;
			}
			void detach() override { stop(); }
			void invalidate() override { stop(); }

			void triggerRepaint() override
			{
				{
					std::scoped_lock lock(m_mutex);
					m_repaint = true;
				}
				m_cv.notify_one();
			}
			void updateDrawableSize() override {}
			void setViewSize(const double _width, const double _height) override
			{
				m_width = static_cast<int>(std::lround(_width * m_options.scale));
				m_height = static_cast<int>(std::lround(_height * m_options.scale));
			}

			double getRenderingScale() const override { return m_options.scale; }
			bool isOnScreen() const override { return m_thread != nullptr; }
			int getViewportWidth() const override { return m_width; }
			int getViewportHeight() const override { return m_height; }

			std::unique_ptr<Rml::RenderInterface> createRenderInterface(Rml::CoreInstance& _core, RendererProxy& _proxy, const int _frameCap) override
			{
				return createGl3RenderInterface(_core, _proxy, _frameCap, m_options.allowSoftwareRasterizer, "offscreen", m_glVersion);
			}

			RendererProxy::RendererConfig rendererConfig() const override { return g_renderConfigGL3; }
			uint32_t glVersion() const override { return m_glVersion; }

			bool acquireFrame() override { return true; }

			bool drawFrame(Rml::RenderInterface& _renderer, const int _width, const int _height, const std::function<bool()>& _replay, RmlImage* _readback) override
			{
				auto* gl = dynamic_cast<RenderInterface_GL3*>(&_renderer);
				if (!gl || !ensureFramebuffer(_width, _height))
					return false;

				gl3::setDefaultFramebuffer(m_fbo);
				glBindFramebuffer(GL_FRAMEBUFFER, 0);	// the backend's framebuffer, through the redirect
				glViewport(0, 0, _width, _height);
				glClearColor(0, 0, 0, 1);
				glClear(GL_COLOR_BUFFER_BIT);

				gl->SetViewport(_width, _height);
				gl->BeginFrame();
				while (_replay()) {}
				gl->EndFrame();
				glFinish();

				if (!_readback)
					return true;

				// GL reads bottom-up; the component's images are top-down, BGRA as upstream reads them
				_readback->width = static_cast<uint32_t>(_width);
				_readback->height = static_cast<uint32_t>(_height);
				_readback->pixels.resize(static_cast<size_t>(_width) * _height * 4);
				glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
				glPixelStorei(GL_PACK_ALIGNMENT, 1);
				glReadPixels(0, 0, _width, _height, GL_BGRA, GL_UNSIGNED_BYTE, _readback->pixels.data());
				const size_t row = static_cast<size_t>(_width) * 4;
				std::vector<uint8_t> tmp(row);
				for (int y = 0; y < _height / 2; ++y)
				{
					auto* a = _readback->pixels.data() + row * y;
					auto* b = _readback->pixels.data() + row * (_height - 1 - y);
					std::memcpy(tmp.data(), a, row);
					std::memcpy(a, b, row);
					std::memcpy(b, tmp.data(), row);
				}
				return glGetError() == GL_NO_ERROR;
			}

#if GM_PULP_NATIVE_SURFACE
			bool hasSurface() const override { return false; }
			void setInputHandler(pulp::native::InputHandler) override {}
			void setCursor(pulp::native::Cursor) override {}
			pulp::native::KeyboardFocus keyboardFocus() const override { return pulp::native::KeyboardFocus::none; }
			void setKeyboardFocus(pulp::native::KeyboardFocus) override {}
#endif
			void* nativeView() const override { return nullptr; }

		private:
			bool ensureFramebuffer(const int _width, const int _height)
			{
				if (m_fbo && m_fboWidth == _width && m_fboHeight == _height)
					return true;
				releaseFramebuffer();
				glGenFramebuffers(1, &m_fbo);
				glGenRenderbuffers(1, &m_color);
				glBindRenderbuffer(GL_RENDERBUFFER, m_color);
				glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, _width, _height);
				gl3::setDefaultFramebuffer(0);
				glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
				glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_color);
				const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
				m_fboWidth = _width;
				m_fboHeight = _height;
				return ok;
			}

			void releaseFramebuffer()
			{
				if (m_color)
					glDeleteRenderbuffers(1, &m_color);
				if (m_fbo)
					glDeleteFramebuffers(1, &m_fbo);
				m_color = m_fbo = 0;
			}

			void renderLoop()
			{
				if (!m_context->makeCurrent())
					return;
				if (m_listener)
					m_listener->backendCreated(*this);
				while (true)
				{
					{
						std::unique_lock lock(m_mutex);
						m_cv.wait(lock, [this] { return m_repaint || m_exit; });
						if (m_exit)
							break;
						m_repaint = false;
					}
					if (m_listener)
						m_listener->renderBackend(*this);
				}
				if (m_listener)
					m_listener->backendClosing(*this);
				releaseFramebuffer();
				m_context->releaseCurrent();
			}

			void stop()
			{
				if (!m_thread)
					return;
				{
					std::scoped_lock lock(m_mutex);
					m_exit = true;
				}
				m_cv.notify_one();
				m_thread->join();
				m_thread.reset();
			}

			std::unique_ptr<OffscreenContext> m_context;
			const Gl3OffscreenOptions m_options;
			Listener* m_listener = nullptr;

			std::unique_ptr<std::thread> m_thread;
			std::mutex m_mutex;
			std::condition_variable m_cv;
			bool m_repaint = false;
			bool m_exit = false;

			std::atomic<int> m_width{0};
			std::atomic<int> m_height{0};
			uint32_t m_glVersion = 0;

			GLuint m_fbo = 0;
			GLuint m_color = 0;
			int m_fboWidth = 0;
			int m_fboHeight = 0;
		};

#if GM_PULP_NATIVE_SURFACE
		// GlSurface::native_window() is in Pulp 1.124.0 and later; with an older SDK the backend reports no view
		template<typename Surface>
		auto nativeWindowOf(const Surface& _surface, int) -> decltype(_surface.native_window()) { return _surface.native_window(); }
		template<typename Surface>
		void* nativeWindowOf(const Surface&, long) { return nullptr; }

		// A child window of the host's, with a GL 3.3 core context, through Pulp's windowed GlSurface (WGL on Windows).
		// The render thread owns the context; the client swaps, as the GlSurface contract has it. The surface has no
		// input or keyboard API for GL yet, so this backend reports none (hasSurface false) and the host's window gets
		// no pointer or key events through it.
		class Gl3WindowBackend final : public RenderBackend
		{
		public:
			Gl3WindowBackend(std::unique_ptr<pulp::native::GlSurface> _surface, const Gl3WindowOptions& _options)
				: m_surface(std::move(_surface)), m_options(_options)
			{
				// teardown order of the GlSurface: the render thread stops before the context is destroyed
				m_surface->set_release_handler([this] { stopThread(); });
				m_surface->set_listener([this](const pulp::native::SurfaceEvent&) { triggerRepaint(); });
			}

			~Gl3WindowBackend() override
			{
				m_surface->detach();
				stopThread();
			}

			Kind kind() const override { return Kind::Gl3; }
			void setListener(Listener* _listener) override { m_listener = _listener; }

			bool attachTo(void* _parent) override
			{
				if (m_thread)
					return true;
				if (!m_surface->attach(_parent))
					return false;
				m_exit = false;
				m_thread = std::make_unique<std::thread>([this] { renderLoop(); });
				return true;
			}
			void detach() override { m_surface->detach(); stopThread(); }
			void invalidate() override { m_surface->invalidate(); stopThread(); }

			void triggerRepaint() override
			{
				{
					std::scoped_lock lock(m_mutex);
					m_repaint = true;
				}
				m_cv.notify_one();
			}
			void updateDrawableSize() override { triggerRepaint(); }
			void setViewSize(double, double) override {}

			double getRenderingScale() const override
			{
				const double s = m_surface->geometry().scale;
				return s > 0.0 ? s : 1.0;
			}
			bool isOnScreen() const override { return m_surface->attached() && m_surface->geometry().in_window; }
			int getViewportWidth() const override { return static_cast<int>(m_surface->geometry().drawable_width); }
			int getViewportHeight() const override { return static_cast<int>(m_surface->geometry().drawable_height); }

			std::unique_ptr<Rml::RenderInterface> createRenderInterface(Rml::CoreInstance& _core, RendererProxy& _proxy, const int _frameCap) override
			{
				return createGl3RenderInterface(_core, _proxy, _frameCap, m_options.allowSoftwareRasterizer, "window", m_glVersion);
			}
			RendererProxy::RendererConfig rendererConfig() const override { return g_renderConfigGL3; }
			uint32_t glVersion() const override { return m_glVersion; }

			bool acquireFrame() override { return m_surface->context().make_current(); }

			bool drawFrame(Rml::RenderInterface& _renderer, const int _width, const int _height, const std::function<bool()>& _replay, RmlImage* _readback) override
			{
				auto* gl = dynamic_cast<RenderInterface_GL3*>(&_renderer);
				if (!gl || _width <= 0 || _height <= 0)
					return false;

				gl3::setDefaultFramebuffer(m_surface->context().framebuffer());	// 0: the window's own
				glBindFramebuffer(GL_FRAMEBUFFER, 0);
				glViewport(0, 0, _width, _height);
				glClearColor(0, 0, 0, 1);
				glClear(GL_COLOR_BUFFER_BIT);

				gl->SetViewport(_width, _height);
				gl->BeginFrame();
				while (_replay()) {}
				gl->EndFrame();

				bool ok = true;
				if (_readback)
				{
					_readback->width = static_cast<uint32_t>(_width);
					_readback->height = static_cast<uint32_t>(_height);
					_readback->pixels.resize(static_cast<size_t>(_width) * _height * 4);
					glPixelStorei(GL_PACK_ALIGNMENT, 1);
					glReadPixels(0, 0, _width, _height, GL_BGRA, GL_UNSIGNED_BYTE, _readback->pixels.data());
					const size_t row = static_cast<size_t>(_width) * 4;
					std::vector<uint8_t> tmp(row);
					for (int y = 0; y < _height / 2; ++y)
					{
						auto* a = _readback->pixels.data() + row * y;
						auto* b = _readback->pixels.data() + row * (_height - 1 - y);
						std::memcpy(tmp.data(), a, row);
						std::memcpy(a, b, row);
						std::memcpy(b, tmp.data(), row);
					}
					ok = glGetError() == GL_NO_ERROR;
				}
				return m_surface->context().swap_buffers() && ok;
			}

#if defined(__linux__) || defined(_WIN32)
			// the X11 surface delivers pointer, wheel, key, text and focus events once dispatchEvents() is pumped, and has
			// no cursor API, so the pointer shape stays the host's. The Win32 surface (SDK 1.190.0 and later) calls the
			// handler from its window procedure and sets the cursor itself.
			bool hasSurface() const override { return true; }
			void setInputHandler(pulp::native::InputHandler _handler) override { m_surface->set_input_handler(std::move(_handler)); }
#if defined(_WIN32)
			void setCursor(const pulp::native::Cursor _cursor) override { m_surface->set_cursor(_cursor); }
#else
			void setCursor(pulp::native::Cursor) override {}
#endif
			pulp::native::KeyboardFocus keyboardFocus() const override { return m_keyboardFocus; }
			void setKeyboardFocus(const pulp::native::KeyboardFocus _focus) override
			{
				m_keyboardFocus = _focus;
				m_surface->set_keyboard_focus(_focus);
			}
			int eventFd() const override { return m_surface->event_fd(); }
			void dispatchEvents() override { m_surface->dispatch_events(); }
#else
			// no windowed surface input on this platform
			bool hasSurface() const override { return false; }
			void setInputHandler(pulp::native::InputHandler) override {}
			void setCursor(pulp::native::Cursor) override {}
			pulp::native::KeyboardFocus keyboardFocus() const override { return pulp::native::KeyboardFocus::none; }
			void setKeyboardFocus(pulp::native::KeyboardFocus) override {}
#endif
			void* nativeView() const override { return nativeWindowOf(*m_surface, 0); }

		private:
			void renderLoop()
			{
				if (!m_surface->context().make_current())
					return;
				if (m_listener)
					m_listener->backendCreated(*this);
				while (true)
				{
					{
						std::unique_lock lock(m_mutex);
						m_cv.wait(lock, [this] { return m_repaint || m_exit; });
						if (m_exit)
							break;
						m_repaint = false;
					}
					if (m_listener)
						m_listener->renderBackend(*this);
				}
				if (m_listener)
					m_listener->backendClosing(*this);
				m_surface->context().release_current();
			}

			// idempotent: the GlSurface's release handler and detach both reach it
			void stopThread()
			{
				{
					std::scoped_lock lock(m_mutex);
					m_exit = true;
				}
				m_cv.notify_one();
				if (m_thread && m_thread->joinable() && m_thread->get_id() != std::this_thread::get_id())
					m_thread->join();
				m_thread.reset();
			}

			std::unique_ptr<pulp::native::GlSurface> m_surface;
			const Gl3WindowOptions m_options;
			Listener* m_listener = nullptr;

			std::unique_ptr<std::thread> m_thread;
			std::mutex m_mutex;
			std::condition_variable m_cv;
			bool m_repaint = false;
			bool m_exit = false;
			uint32_t m_glVersion = 0;
#if defined(__linux__) || defined(_WIN32)
			pulp::native::KeyboardFocus m_keyboardFocus = pulp::native::KeyboardFocus::none;
#endif
		};
#endif
	}

	std::unique_ptr<RenderBackend> createGl3OffscreenBackend(const Gl3OffscreenOptions& _options)
	{
		auto context = createOffscreenContext();
		if (!context)
			return {};
		return std::make_unique<Gl3OffscreenBackend>(std::move(context), _options);
	}

#if GM_PULP_NATIVE_SURFACE
	std::unique_ptr<RenderBackend> createGl3WindowBackend(const Gl3WindowOptions& _options)
	{
		pulp::native::GlSurfaceOptions options;
		options.requests = {{3, 3, pulp::native::GlProfile::core, 0}};
		options.swap_interval = _options.swapInterval;
		auto surface = pulp::native::GlSurface::create(options);
		if (!surface)
			return {};
		return std::make_unique<Gl3WindowBackend>(std::move(surface), _options);
	}
#endif
}
