#include "gmEditorFactory.h"

#include "gmEditorView.h"
#include "gmFormatProcessor.h"

#include "editorWindowPulp.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"

#include "juceRmlUi/juceRmlComponent.h"

#include "RmlUi/Core/ElementDocument.h"

#include <pulp/format/editor_host.hpp>
#include <pulp/native/input.hpp>
#include "jucePluginEditorLib/patchmanager/patchmanager.h"
#if !defined(__APPLE__)
#include <pulp/platform/main_thread.hpp>
#include "pulpGl3Backend.h"
#endif

#include <atomic>
#include <chrono>
#include <mutex>
#if defined(_WIN32)
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <memory>

namespace pulpPluginLib
{
	namespace
	{
		std::atomic<int> g_liveEditors{0};
		std::atomic<bool> g_presetStepKeys{false};	// gmEditorPresetStepKeys
		std::atomic<bool> g_askBack{false};	// gmEditorAskBackOffAspectHostSizes
		// a host's sizes count as settled once none came for this long: a live frame drag is not fought
		constexpr std::chrono::milliseconds g_askBackSettle{120};
		std::atomic<std::chrono::steady_clock::time_point (*)()> g_askBackClock{nullptr};	// gmEditorAskBackClockForTest
		std::chrono::steady_clock::time_point askBackNow()
		{
			const auto clock = g_askBackClock.load();
			return clock ? clock() : std::chrono::steady_clock::now();
		}
		class GmEditor;
		GmEditor* g_lastEditor = nullptr;	// main thread only

		bool traceOn()
		{
			static const bool on = std::getenv("GM_PULP_TRACE_INSTANCES") != nullptr;
			return on;
		}

		int countElements(Rml::Element* _e)
		{
			int n = 1;
			for (int i = 0; i < _e->GetNumChildren(); ++i)
				n += countElements(_e->GetChild(i));
			return n;
		}

		jucePluginEditorLib::Processor* editorProcessor(pulp::format::Processor& _processor)
		{
			auto* gm = dynamic_cast<GmFormatProcessor*>(&_processor);
			return gm ? dynamic_cast<jucePluginEditorLib::Processor*>(&gm->getGmProcessor()) : nullptr;
		}


#ifdef GM_PULP_EDITOR_TEST_HOOKS
		// Test builds only: with gmTestEditorResizeTiming naming a file, every size the editor asks the host for (its
		// corner grip) and every size the host gives it is timed to the first frame presented at that size, one line
		// each: "<grip|host> <w>x<h> <ms>", or "... superseded" when another size came before one presented. The
		// shipping build has neither this nor the variable's name (the release-lacks-test-hooks checks).
		class ResizeTiming
		{
		public:
			static ResizeTiming* open()
			{
				const char* path = std::getenv("gmTestEditorResizeTiming");
				return path && *path ? new ResizeTiming(path) : nullptr;
			}
			~ResizeTiming() { if (m_file) std::fclose(m_file); }

			void mark(const char* _kind, const int _w, const int _h, const double _scale)
			{
				std::scoped_lock lock(m_mutex);
				const int tw = static_cast<int>(_w * _scale), th = static_cast<int>(_h * _scale);
				if (m_pending && m_tw == tw && m_th == th)
					return;	// the host following the editor's own request: timed from the request
				if (m_pending)
					std::fprintf(m_file, "%s %dx%d superseded\n", m_kind, m_w, m_h);
				m_pending = true;
				m_kind = _kind;
				m_w = _w; m_h = _h; m_tw = tw; m_th = th;
				m_t0 = std::chrono::steady_clock::now();
				std::fflush(m_file);
			}

			// the host negotiating a size (VST3 checkSizeConstraint, CLAP adjust_size): what it proposed, what it got
			void negotiated(const uint32_t _w, const uint32_t _h, const uint32_t _aw, const uint32_t _ah)
			{
				std::scoped_lock lock(m_mutex);
				std::fprintf(m_file, "adjust %ux%u -> %ux%u\n", _w, _h, _aw, _ah);
				std::fflush(m_file);
			}

			void refused(const uint32_t _w, const uint32_t _h, const uint32_t _nw, const uint32_t _nh)
			{
				std::scoped_lock lock(m_mutex);
				m_pending = false;
				std::fprintf(m_file, "refused %ux%u (nearest %ux%u)\n", _w, _h, _nw, _nh);
				std::fflush(m_file);
			}

			void presented(const int _pw, const int _ph)
			{
				std::scoped_lock lock(m_mutex);
				if (!m_pending || std::abs(_pw - m_tw) > 1 || std::abs(_ph - m_th) > 1)
					return;
				std::fprintf(m_file, "%s %dx%d %.3f\n", m_kind, m_w, m_h, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_t0).count());
				std::fflush(m_file);
				m_pending = false;
			}

		private:
			explicit ResizeTiming(const char* _path) : m_file(std::fopen(_path, "a"))
			{
				if (m_file)
				{
					std::fprintf(m_file, "# pid %d\n", static_cast<int>(getpid()));
					std::fflush(m_file);
				}
			}
			std::mutex m_mutex;
			FILE* m_file = nullptr;
			bool m_pending = false;
			const char* m_kind = "";
			int m_w = 0, m_h = 0, m_tw = 0, m_th = 0;
			std::chrono::steady_clock::time_point m_t0;
		};
#endif

		class GmEditor final : public pulp::format::Editor
		{
		public:
			GmEditor(jucePluginEditorLib::Processor& _processor, pulp::format::EditorContext& _context)
				: m_window(std::make_unique<jucePluginEditorLib::EditorWindowPulp>(_processor)), m_context(&_context)
			{
				const auto live = ++g_liveEditors;
				g_lastEditor = this;
				// the skin asks for a size (a scale change, a skin with another size): the host is asked to follow
				m_window->onRequestSize = [&_context, this](const jucePluginEditorLib::WindowSize& _size)
				{
#ifdef GM_PULP_EDITOR_TEST_HOOKS
					if (m_timing)
						m_timing->mark("grip", _size.width, _size.height, renderScale());
#endif
					_context.request_resize({static_cast<uint32_t>(_size.width), static_cast<uint32_t>(_size.height), m_scale});
				};
				if (traceOn())
				{
					const auto s = m_window->getSize();
					auto* editor = m_window->getState().getEditor();
					auto* doc = editor ? editor->getDocument() : nullptr;
					std::fprintf(stderr, "GM_TRACE editor constructed (live %d), skin %s, document %s, size %dx%d\n", live,
						m_window->getState().getCurrentSkin().filename.c_str(), doc ? "loaded" : "none", s.width, s.height);
				}
			}

			// The preset step keys, when the product turned them on: the editor's own patch manager steps the current part
			void installPresetStepKeys()
			{
				if (!g_presetStepKeys)
					return;
				auto* editor = m_window->getState().getEditor();
				auto* rml = editor ? editor->getRmlComponent() : nullptr;
				if (!rml)
					return;
				rml->setShortcutKeys([editor](const pulp::native::KeyEvent& _e)
				{
					auto* pm = editor->getPatchManager();
					if (!pm)
						return false;
					const auto part = editor->getProcessor().getController().getCurrentPart();
					const bool next = _e.key == pulp::native::Key::down || _e.key == pulp::native::Key::right_bracket;
					return next ? pm->selectNextPreset(part) : pm->selectPrevPreset(part);
				});
			}

			~GmEditor() override
			{
				if (g_lastEditor == this)
					g_lastEditor = nullptr;
				m_window.reset();
				const auto live = --g_liveEditors;
				if (traceOn())
					std::fprintf(stderr, "GM_TRACE editor destroyed (live %d)\n", live);
			}

			bool supports_parent(const pulp::format::NativeParentKind _kind) const override
			{
#if defined(__APPLE__)
				return _kind == pulp::format::NativeParentKind::cocoa_view;
#elif defined(_WIN32)
				return _kind == pulp::format::NativeParentKind::win32_window;
#else
				return _kind == pulp::format::NativeParentKind::x11_window;
#endif
			}

			bool attach(const pulp::format::NativeParent& _parent) override
			{
				if (traceOn())
					std::fprintf(stderr, "GM_TRACE editor attach: parent kind %d handle %p window id %llu\n", static_cast<int>(_parent.kind), _parent.handle,
						static_cast<unsigned long long>(_parent.window_id));
				// an X11 parent is an integer window id, the others a pointer
				void* const handle = _parent.kind == pulp::format::NativeParentKind::x11_window
					? reinterpret_cast<void*>(static_cast<std::uintptr_t>(_parent.window_id))
					: _parent.handle;
				if (!supports_parent(_parent.kind) || !handle)
					return false;
				const bool ok = m_window->attach(handle);
#ifdef GM_PULP_EDITOR_TEST_HOOKS
				if (!m_timing)
					m_timing.reset(ResizeTiming::open());
				if (ok && m_timing)
					if (auto* editor = m_window->getState().getEditor())
						if (auto* rml = editor->getRmlComponent())
							rml->setPresentObserver([t = m_timing.get()](const int _w, const int _h) { t->presented(_w, _h); });
#endif
				if (ok)
					installPresetStepKeys();
#if !defined(__APPLE__)
				if (ok)
					startEventPump();
#endif
				if (traceOn())
				{
					auto* editor = m_window->getState().getEditor();
					auto* doc = editor ? editor->getDocument() : nullptr;
					const auto s = m_window->getSize();
					std::fprintf(stderr, "GM_TRACE editor attached %s, document %s (%d elements), size %dx%d\n", ok ? "ok" : "failed",
						doc ? "loaded" : "none", doc ? countElements(doc) : 0, s.width, s.height);
				}
				return ok;
			}

			void detach() override
			{
#if !defined(__APPLE__)
				stopEventPump();
#endif
				const bool was = m_window->isAttached();
				m_window->detach();
				if (traceOn() && was)
					std::fprintf(stderr, "GM_TRACE editor detached\n");
			}

			// The host's view goes away under the editor. The Pulp editor window has no detach that leaves its parent
			// untouched yet, so this detaches as detach() does: the native surface removes its own view from the parent.
			void invalidate() override
			{
				detach();
			}

			pulp::format::EditorSize size() const override
			{
				const auto s = m_window->getSize();
				return {static_cast<uint32_t>(s.width), static_cast<uint32_t>(s.height), m_scale};
			}

			bool set_size(const pulp::format::EditorSize& _size) override
			{
				m_scale = _size.scale > 0.0 ? _size.scale : 1.0;
#ifdef GM_PULP_EDITOR_TEST_HOOKS
				if (m_timing)
					m_timing->mark("host", static_cast<int>(_size.width), static_cast<int>(_size.height), renderScale());
#endif
				const jucePluginEditorLib::WindowSize wanted{static_cast<int>(_size.width), static_cast<int>(_size.height)};
				const auto taken = m_window->constrainHostSize(wanted);
				// A host rarely lands on the aspect ratio to the pixel (1137 x 1.5 is 1705.5): a size within a pixel of
				// the nearest one the skin takes is taken as the host gave it. AU v2 has no size negotiation, the
				// container keeps the host's size whatever the editor answers, so a refusal over rounding would leave
				// the document laid out at the old size under a surface at the new one.
				if (std::abs(taken.width - wanted.width) > 1 || std::abs(taken.height - wanted.height) > 1)
				{
#ifdef GM_PULP_EDITOR_TEST_HOOKS
					if (m_timing)
						m_timing->refused(_size.width, _size.height, static_cast<uint32_t>(taken.width), static_cast<uint32_t>(taken.height));
#endif
					// a host that set the size without negotiating it (a live frame drag that calls VST3 onSize or
					// CLAP set_size and never checkSizeConstraint / adjust_size) is asked back for the nearest size
					// the skin takes, on the next tick rather than from inside the host's call
					m_snap = taken;
					m_snapPending = g_askBack.load();
					m_snapAt = askBackNow();
					// past the screen before the user resized: asked back for the fitted size in any format (below)
					m_snapForFit = false;
					if (const auto fitted = m_window->fittedToScreen(taken); !m_window->userResized() && (fitted.width != taken.width || fitted.height != taken.height))
					{
						m_snap = fitted;
						m_snapPending = true;
						m_snapForFit = true;
					}
					if (traceOn())
						std::fprintf(stderr, "GM_TRACE editor size %ux%u refused (nearest %dx%d)\n", _size.width, _size.height, taken.width, taken.height);
					return false;
				}
				// A host size past the screen before the user resized the window: a host that imposes its own size over
				// the fitted opening (a size it saved, the skin's default) would leave the window wider or taller than the
				// screen, its corner resizer out of reach. The size is taken, as an AU v2 container keeps it whatever the
				// editor answers, without storing the scale it produces, and the host is asked back for the fitted size
				// on the next tick. A size the user chose (the corner resizer, a GUI scale) is honoured as it is
				// the editor's own size handed back (a view that joins its window reports the size it has) is no answer to a
				// pending ask-back: that host size is still outstanding
				if (const auto current = m_window->getSize(); wanted.width != current.width || wanted.height != current.height)
					m_snapPending = false;
				if (const auto fitted = m_window->fittedToScreen(wanted); !m_window->userResized() && (fitted.width != wanted.width || fitted.height != wanted.height))
				{
					m_window->hostResizedFitted(wanted);
					m_snap = fitted;
					m_snapPending = true;
					m_snapForFit = true;
					m_snapAt = askBackNow();
					if (traceOn())
						std::fprintf(stderr, "GM_TRACE editor size %dx%d past the screen, asking back for %dx%d\n", wanted.width, wanted.height, fitted.width, fitted.height);
				}
				else if (wanted.width == m_askedBack.width && wanted.height == m_askedBack.height && !m_window->userResized())
					m_window->hostResizedFitted(wanted);	// the host answering the ask-back for the fit: stores nothing either
				else
					m_window->hostResized(wanted);
				m_askedBack = {0, 0};
				// the editor's view takes the size: a CLAP host asks for it through set_size and leaves the view to
				// the plug-in; under AU v2 the container has already given it this size
				if (auto* editor = m_window->getState().getEditor())
					if (auto* rml = editor->getRmlComponent())
						gmSetNativeViewSize(rml->getNativeView(), wanted.width, wanted.height);
				if (traceOn())
				{
					auto* editor = m_window->getState().getEditor();
					auto* rml = editor ? editor->getRmlComponent() : nullptr;
					std::fprintf(stderr, "GM_TRACE editor size %dx%d, surface %dx%d\n", wanted.width, wanted.height,
						rml ? rml->getWidth() : 0, rml ? rml->getHeight() : 0);
				}
				return true;
			}

			pulp::format::ViewSize size_hints() const override
			{
				const auto s = m_window->getSize();
				const auto& l = m_window->getLimits();
				pulp::format::ViewSize hints;
				hints.preferred_width = static_cast<uint32_t>(s.width);
				hints.preferred_height = static_cast<uint32_t>(s.height);
				hints.min_width = static_cast<uint32_t>(l.minWidth);
				hints.min_height = static_cast<uint32_t>(l.minHeight);
				hints.max_width = static_cast<uint32_t>(l.maxWidth);
				hints.max_height = static_cast<uint32_t>(l.maxHeight);
				hints.aspect_ratio = l.aspectRatio;
				return hints;
			}

			void idle() override
			{
#if !defined(__APPLE__)
				// the host's idle tick pumps the window system's events too, for a host with no main-thread loop to give
				m_window->dispatchEvents();
#endif
				if (!m_snapPending || askBackNow() - m_snapAt < g_askBackSettle)
					return;
				m_snapPending = false;
				if (m_snapForFit && m_window->userResized())
					return;	// the user has sized the window since: their size stands
				m_askedBack = m_snap;
				m_context->request_resize({static_cast<uint32_t>(m_snap.width), static_cast<uint32_t>(m_snap.height), m_scale});
			}

			pulp::format::EditorSize adjust_size(const pulp::format::EditorSize& _proposed) const override
			{
				const auto s = m_window->constrainHostSize({static_cast<int>(_proposed.width), static_cast<int>(_proposed.height)});
#ifdef GM_PULP_EDITOR_TEST_HOOKS
				if (m_timing)
					m_timing->negotiated(_proposed.width, _proposed.height, static_cast<uint32_t>(s.width), static_cast<uint32_t>(s.height));
#endif
				return {static_cast<uint32_t>(s.width), static_cast<uint32_t>(s.height), _proposed.scale};
			}

			jucePluginEditorLib::EditorWindowPulp& window() { return *m_window; }

		private:
#ifdef GM_PULP_EDITOR_TEST_HOOKS
			double renderScale() const
			{
				auto* editor = m_window->getState().getEditor();
				auto* rml = editor ? editor->getRmlComponent() : nullptr;
				return rml ? rml->getOpenGLRenderingScale() : 1.0;
			}
			std::unique_ptr<ResizeTiming> m_timing;
#endif
#if !defined(__APPLE__)
			// Where the host lends a run loop (Pulp's main-thread layer, a Linux host's timer support) the surface's events
			// are taken from it: the loop watches the surface's descriptor, so the editor runs when the window system has
			// something and not before. A loop that cannot watch descriptors gets a 120 Hz timer instead, and one with
			// no loop at all the host's idle tick (above).
			void startEventPump()
			{
				if (!pulp::platform::main_thread_supported() || m_pump || m_pumpWatch)
					return;
				m_pumpScope = std::make_unique<pulp::platform::MainThreadScope>();
				const int fd = m_window->windowEventFd();
				if (fd >= 0)
					m_pumpWatch = m_pumpScope->watch_fd(fd, [this] { m_window->dispatchEvents(); });
				if (traceOn())
					std::fprintf(stderr, "GM_TRACE editor event pump: %s\n", m_pumpWatch ? "descriptor watch" : "8 ms timer");
				if (m_pumpWatch)
					return;
				m_pump = std::make_unique<pulp::platform::MainThreadTimer>(*m_pumpScope, [this] { m_window->dispatchEvents(); });
				m_pump->fire_every(std::chrono::milliseconds(8));
			}
			void stopEventPump()
			{
				m_pumpWatch.reset();
				m_pump.reset();
				m_pumpScope.reset();
			}
			std::unique_ptr<pulp::platform::MainThreadScope> m_pumpScope;
			std::unique_ptr<pulp::platform::MainThreadTimer> m_pump;
			pulp::platform::MainThreadScope::FdWatch m_pumpWatch;
#endif
			std::unique_ptr<jucePluginEditorLib::EditorWindowPulp> m_window;
			double m_scale = 1.0;
			pulp::format::EditorContext* m_context = nullptr;
			jucePluginEditorLib::WindowSize m_snap{0, 0};	// the size to ask a host for that set an off-aspect one
			bool m_snapPending = false;
			bool m_snapForFit = false;	// the pending ask-back is for the screen fit (dropped once the user resizes)
			jucePluginEditorLib::WindowSize m_askedBack{0, 0};	// the size the last ask-back requested, until the host answers
			std::chrono::steady_clock::time_point m_snapAt;	// the last off-aspect size the host set
		};

		class GmEditorFactory final : public pulp::format::EditorFactory
		{
		public:
			bool supports(const pulp::format::EditorRole _role) const override
			{
				return _role == pulp::format::EditorRole::editor;
			}

			std::unique_ptr<pulp::format::Editor> create(pulp::format::Processor& _processor, pulp::format::EditorContext& _context,
				const pulp::format::EditorRole _role) override
			{
				if (!supports(_role))
					return {};
				auto* p = editorProcessor(_processor);
				if (!p)
				{
					if (traceOn())
						std::fprintf(stderr, "GM_TRACE editor not created: the processor is not a product processor\n");
					return {};
				}
				return std::make_unique<GmEditor>(*p, _context);
			}
		};
	}

	pulp::format::EditorFactory* gmEditorFactory()
	{
#if !defined(__APPLE__)
		// Linux: the editor draws with RmlUi's GL3 renderer in a GLX child window of the host's (Pulp's X11 GlSurface); the
		// component has no default backend off Apple
		static const bool backendSet = (juceRmlUi::setRenderBackendFactory([] { return juceRmlUi::createGl3WindowBackend({}); }), true);
		(void)backendSet;
#endif
		static GmEditorFactory factory;
		return &factory;
	}

	int gmLiveEditors()
	{
		return g_liveEditors.load();
	}

	void gmEditorPresetStepKeys(const bool _on)
	{
		g_presetStepKeys = _on;
	}

	void gmEditorAskBackOffAspectHostSizes(const bool _on)
	{
		g_askBack = _on;
	}

	void gmEditorAskBackClockForTest(std::chrono::steady_clock::time_point (*_now)())
	{
		g_askBackClock = _now;
	}
}

#ifdef GM_PULP_EDITOR_TEST_HOOKS
// Test builds only (cmake -DGM_PULP_EDITOR_TEST_HOOKS=ON): C entry points a host-side probe reaches with dlsym, the
// plug-ins exporting them only in such a build. A shipping build has none; the release checks look for them in the
// AU and CLAP of every ordinary build. Both only read the editor.
//
//   gmTestEditorCapture(path)  the most recent editor's own render, read back from its renderer (no screen capture,
//                              no permission), written as PNG; 1 when the request was taken (the file appears once
//                              the next frame renders, which needs the editor on screen)
//   gmTestEditorDump(path)     every element of its document as JSON (id, tag, classes, bound parameter, box, text)
//   GM_PULP_TEST_SCREEN=WxH    (environment, read when the plug-in loads) the screen area, in points, the editor is
//                              fitted to instead of the real one, so a capture measures a skin at its default size on a
//                              machine whose screen is smaller than the skin; "none": as a process that sees no screen

#include "juceRmlUi/rmlInterfaces.h"

#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementText.h"

#if defined(__APPLE__)
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#define GM_TEST_EXPORT __attribute__((visibility("default")))
#else
#define GM_TEST_EXPORT __declspec(dllexport)
#endif

#include <fstream>
#include <string>

namespace
{
	struct TestScreenFromEnvironment
	{
		TestScreenFromEnvironment()
		{
			int w = 0, h = 0;
			const char* v = std::getenv("GM_PULP_TEST_SCREEN");
			if (v && std::strcmp(v, "none") == 0)
				jucePluginEditorLib::EditorWindowPulp::setVisibleScreenSizeForTest(jucePluginEditorLib::EditorWindowPulp::NoScreenForTest);
			else if (v && std::sscanf(v, "%dx%d", &w, &h) == 2 && w > 0 && h > 0)
				jucePluginEditorLib::EditorWindowPulp::setVisibleScreenSizeForTest({w, h});
		}
	};
	const TestScreenFromEnvironment g_testScreenFromEnvironment;

	juceRmlUi::RmlComponent* lastComponent()
	{
		auto* e = pulpPluginLib::g_lastEditor;
		if (!e)
			return nullptr;
		auto* editor = e->window().getState().getEditor();
		return editor ? editor->getRmlComponent() : nullptr;
	}

#if !defined(__APPLE__)
	// Windows: the render read back as a top-down 32-bit BGRA BMP (premultiplied alpha), the one image format written
	// without a codec in the plug-in; the probe converts it off the host.
	bool writePng(const juceRmlUi::RmlImage& _image, const std::string& _path)
	{
		if (_image.width == 0 || _image.height == 0 || _image.pixels.size() < size_t(_image.width) * _image.height * 4)
			return false;
		std::ofstream out(_path, std::ios::binary);
		if (!out)
			return false;
		const auto put32 = [&out](const uint32_t _v) { out.write(reinterpret_cast<const char*>(&_v), 4); };
		const auto put16 = [&out](const uint16_t _v) { out.write(reinterpret_cast<const char*>(&_v), 2); };
		const uint32_t bytes = _image.width * _image.height * 4;
		put16(0x4D42); put32(54 + bytes); put32(0); put32(54);
		put32(40); put32(_image.width); put32(static_cast<uint32_t>(-static_cast<int32_t>(_image.height))); put16(1); put16(32); put32(0); put32(bytes); put32(0); put32(0); put32(0); put32(0);
		out.write(reinterpret_cast<const char*>(_image.pixels.data()), bytes);
		return static_cast<bool>(out);
	}
#else
	bool writePng(const juceRmlUi::RmlImage& _image, const std::string& _path)
	{
		if (_image.width == 0 || _image.height == 0 || _image.pixels.size() < size_t(_image.width) * _image.height * 4)
			return false;
		CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
		CGDataProviderRef dp = CGDataProviderCreateWithData(nullptr, _image.pixels.data(), _image.pixels.size(), nullptr);
		// the renderer reads back BGRA, premultiplied
		CGImageRef img = CGImageCreate(_image.width, _image.height, 8, 32, size_t(_image.width) * 4, cs,
			kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little, dp, nullptr, false, kCGRenderingIntentDefault);
		CFStringRef pathRef = CFStringCreateWithCString(nullptr, _path.c_str(), kCFStringEncodingUTF8);
		CFURLRef url = CFURLCreateWithFileSystemPath(nullptr, pathRef, kCFURLPOSIXPathStyle, false);
		CGImageDestinationRef dst = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
		bool ok = false;
		if (dst && img)
		{
			CGImageDestinationAddImage(dst, img, nullptr);
			ok = CGImageDestinationFinalize(dst);
		}
		if (dst) CFRelease(dst);
		CFRelease(url);
		CFRelease(pathRef);
		if (img) CGImageRelease(img);
		CGDataProviderRelease(dp);
		CGColorSpaceRelease(cs);
		return ok;
	}
#endif
}

namespace
{
	std::string jsonString(const std::string& _s)
	{
		std::string r = "\"";
		for (const unsigned char c : _s)
		{
			if (c == '"' || c == '\\') { r += '\\'; r += char(c); }
			else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); r += b; }
			else r += char(c);
		}
		return r + "\"";
	}

	// one element in the fields and units of the upstream MCP server's get_element (mcpDomTools.cpp): tag, id, class,
	// childCount, attributes, box {x, y, width, height} (border box, absolute, the context's px), visible, innerRml
	// (200 characters at most), children {tag, id}; plus text, the element's own text, and pseudo, its active state
	// pseudo-classes (checked, disabled, hover, active, focus)
	void dumpElement(Rml::Element* _e, std::ostream& _out, bool& _first)
	{
		if (!dynamic_cast<Rml::ElementText*>(_e))
		{
			std::string text;
			std::string attributes;
			std::string children;
			for (int i = 0; i < _e->GetNumChildren(); ++i)
			{
				auto* c = _e->GetChild(i);
				if (auto* t = dynamic_cast<Rml::ElementText*>(c))
					text += t->GetText();
				if (c && c->GetTagName() != "#text" && i < 50)
					children += std::string(children.empty() ? "" : ", ") + "{\"tag\": " + jsonString(c->GetTagName()) +
						(c->GetId().empty() ? std::string("") : ", \"id\": " + jsonString(c->GetId())) + "}";
			}
			for (const auto& [name, variant] : _e->GetAttributes())
				attributes += std::string(attributes.empty() ? "" : ", ") + jsonString(name) + ": " +
					jsonString(variant.Get<Rml::String>(_e->GetCoreInstance()));
			// the element's state as the skin styles it (a button's LED is :checked)
			std::string pseudo;
			for (const char* p : {"checked", "disabled", "hover", "active", "focus"})
				if (_e->IsPseudoClassSet(p))
					pseudo += std::string(pseudo.empty() ? "" : " ") + p;
			auto inner = _e->GetInnerRML();
			if (inner.size() > 200)
				inner = inner.substr(0, 200) + "...";
			const auto pos = _e->GetAbsoluteOffset(Rml::BoxArea::Border);
			const auto size = _e->GetBox().GetSize(Rml::BoxArea::Border);
			_out << (_first ? "\n  " : ",\n  ") << "{\"tag\": " << jsonString(_e->GetTagName()) << ", \"id\": " << jsonString(_e->GetId())
				<< ", \"class\": " << jsonString(_e->GetClassNames()) << ", \"childCount\": " << _e->GetNumChildren()
				<< ", \"attributes\": {" << attributes << "}, \"box\": {\"x\": " << pos.x << ", \"y\": " << pos.y << ", \"width\": " << size.x
				<< ", \"height\": " << size.y << "}, \"visible\": " << (_e->IsVisible() ? "true" : "false") << ", \"innerRml\": " << jsonString(inner)
				<< ", \"children\": [" << children << "], \"text\": " << jsonString(text) << ", \"pseudo\": " << jsonString(pseudo) << "}";
			_first = false;
		}
		for (int i = 0; i < _e->GetNumChildren(); ++i)
			dumpElement(_e->GetChild(i), _out, _first);
	}
}

// Every element of the open editor's document as JSON, each in get_element's fields (above), with the context's size
// and dp ratio. 1 when written.
extern "C" GM_TEST_EXPORT int gmTestEditorDump(const char* _path)
{
	auto* rml = lastComponent();
	if (!rml || !_path)
		return 0;
	juceRmlUi::RmlInterfaces::ScopedAccess access(*rml);
	auto* doc = rml->getDocument();
	auto* ctx = rml->getContext();
	if (!doc || !ctx)
		return 0;
	std::ofstream out(_path);
	if (!out)
		return 0;
	const auto dims = ctx->GetDimensions();
	out << "{\"context\": {\"w\": " << dims.x << ", \"h\": " << dims.y << ", \"dpRatio\": " << ctx->GetDensityIndependentPixelRatio()
		<< "}, \"elements\": [";
	bool first = true;
	dumpElement(doc, out, first);
	out << "\n]}\n";
	const bool ok = static_cast<bool>(out);
	std::fprintf(stderr, "GM_TRACE editor dump %s %s\n", _path, ok ? "written" : "failed");
	return ok ? 1 : 0;
}

extern "C" GM_TEST_EXPORT int gmTestEditorCapture(const char* _path)
{
	auto* rml = lastComponent();
	if (!rml || !_path)
		return 0;
	const std::string path = _path;
	return rml->takeScreenshot([path](const juceRmlUi::RmlImage& _image)
	{
		const bool ok = writePng(_image, path);
		std::fprintf(stderr, "GM_TRACE editor capture %s %ux%u %s\n", path.c_str(), _image.width, _image.height, ok ? "written" : "failed");
	}) ? 1 : 0;
}

#endif
