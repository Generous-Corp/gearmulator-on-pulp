// The Metal backend of the RmlUi editor component: gearmulator's RenderInterface_Metal on Pulp's native Metal surface
// (MetalContext, client-presents), with the surface's input, cursor and keyboard. The code that was the Metal half of
// pulpRmlComponent.mm, moved here unchanged in what it draws.

#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#include "pulpRenderBackend.h"
#include "pulpMetalContext.h"

#include "juceRmlUi/juceRmlComponent.h"
#include "juceRmlUi/RmlUi_Renderer_Metal.h"

#include <pulp/native/metal_surface.hpp>

#include "RmlUi/Core/Core.h"
#include "RmlUi/Core/Log.h"

namespace juceRmlUi
{
	namespace
	{
		constexpr RendererProxy::RendererConfig g_renderConfigMetal{true, true, true};
		// as upstream: a fake GL version, so the advancedrenderer theme is active
		constexpr uint32_t g_metalGlVersion = 33;

		// The largest 2D texture the device takes: 16384 on Apple GPUs and Mac family 2.
		uint32_t deviceMaxTextureSize(id<MTLDevice> _device)
		{
			if (!_device)
				return 0;
			if ([_device supportsFamily:MTLGPUFamilyApple3] || [_device supportsFamily:MTLGPUFamilyMac2])
				return 16384;
			return 8192;
		}

		class MetalBackend final : public RenderBackend, MetalContext::Listener
		{
		public:
			MetalBackend() = default;
			~MetalBackend() override
			{
				// the render thread draws into the warm drawable: it ends first
				m_context.detach();
				m_context.waitForTeardown();
				[m_warmDrawable release];
				[m_warmLayer release];
			}

			bool valid() const { return m_context.isValid(); }

			Kind kind() const override { return Kind::Metal; }
			void setListener(RenderBackend::Listener* _listener) override
			{
				m_listener = _listener;
				m_context.setListener(_listener ? this : nullptr);
			}

			bool attachTo(void* _parent) override { return m_context.attachTo(_parent); }
			void detach() override { m_context.detach(); }
			bool stopping() const override { return m_context.stopping(); }
			void invalidate() override { m_context.invalidate(); }
			void waitForTeardown() override { m_context.waitForTeardown(); }

			void retryFrame() override { m_context.retryFrame(); }
			double displayRefreshRate() const override { return m_context.displayRefreshRate(); }
			void triggerRepaint() override { m_context.triggerRepaint(); }
			void updateDrawableSize() override { m_context.updateDrawableSize(); }
			void setViewSize(const double _width, const double _height) override { m_context.setViewSize(_width, _height); }

			double getRenderingScale() const override { return m_context.getRenderingScale(); }
			bool isOnScreen() const override { return m_context.isOnScreen(); }
			int getViewportWidth() const override { return m_context.getViewportWidth(); }
			int getViewportHeight() const override { return m_context.getViewportHeight(); }

			std::unique_ptr<Rml::RenderInterface> createRenderInterface(Rml::CoreInstance& _core, RendererProxy& _proxy, const int _frameCap) override
			{
				auto renderer = std::make_unique<RenderInterface_Metal>(_core, m_context.getDevice());
				if (!*renderer)
				{
					Rml::Log::Message(_core, Rml::Log::LT_ERROR, "Failed to initialize Metal renderer");
					logRenderer("none", {}, 0, 0, _frameCap);
					return {};
				}
				id<MTLDevice> device = (__bridge id<MTLDevice>)m_context.getDevice();
				// The renderer proxy's texture limit: upstream's Metal path never sets one, so its
				// default applies and larger skin images are resampled down to it.
				logRenderer("metal", device.name ? std::string(device.name.UTF8String) : std::string(),
					_proxy.getMaximumTextureSize(), deviceMaxTextureSize(device), _frameCap);
				return renderer;
			}

			RendererProxy::RendererConfig rendererConfig() const override { return g_renderConfigMetal; }
			uint32_t glVersion() const override { return g_metalGlVersion; }

			bool acquireFrame() override
			{
				m_drawable = m_context.nextDrawable();
				return m_drawable != nullptr;
			}

			bool supportsWarmFrames() const override { return true; }

			// a layer of its own, never in a view: what is drawn into it is never shown
			bool acquireWarmFrame(const int _width, const int _height) override
			{
				if (_width <= 0 || _height <= 0)
					return false;
				@autoreleasepool
				{
					[CATransaction begin];
					[CATransaction setDisableActions:YES];
					if (!m_warmLayer)
					{
						m_warmLayer = [[CAMetalLayer alloc] init];
						m_warmLayer.device = (__bridge id<MTLDevice>)m_context.getDevice();
						m_warmLayer.pixelFormat = static_cast<MTLPixelFormat>(m_context.getPixelFormat());
						m_warmLayer.framebufferOnly = NO;
					}
					m_warmLayer.drawableSize = CGSizeMake(_width, _height);
					[CATransaction commit];
					[m_warmDrawable release];
					m_warmDrawable = [[m_warmLayer nextDrawable] retain];
				}
				m_drawable = (__bridge void*)m_warmDrawable;
				return m_drawable != nullptr;
			}

			bool drawFrame(Rml::RenderInterface& _renderer, const int _width, const int _height, const std::function<bool()>& _replay, RmlImage* _readback) override
			{
				auto* metal = dynamic_cast<RenderInterface_Metal*>(&_renderer);
				if (!metal)
					return false;

				metal->SetViewport(_width, _height);
				metal->BeginFrame(m_drawable);

				_replay();

				if (_readback)
				{
					_readback->width = static_cast<uint32_t>(_width);
					_readback->height = static_cast<uint32_t>(_height);
					_readback->pixels.resize(static_cast<size_t>(_width) * _height * 4);
					return metal->EndFrame(_readback->pixels.data(), _readback->width, _readback->height, _readback->width * 4);
				}
				metal->EndFrame();
				return true;
			}

			bool hasSurface() const override { return m_context.getSurface() != nullptr; }
			void setInputHandler(pulp::native::InputHandler _handler) override
			{
				if (auto* s = m_context.getSurface())
					s->set_input_handler(std::move(_handler));
			}
			void setCursor(const pulp::native::Cursor _cursor) override
			{
				if (auto* s = m_context.getSurface())
					s->set_cursor(_cursor);
			}
			pulp::native::KeyboardFocus keyboardFocus() const override
			{
				auto* s = m_context.getSurface();
				return s ? s->keyboard_focus() : pulp::native::KeyboardFocus::none;
			}
			void setKeyboardFocus(const pulp::native::KeyboardFocus _focus) override
			{
				if (auto* s = m_context.getSurface())
					s->set_keyboard_focus(_focus);
			}
			// the corner resizer measures its drag on the screen: the host moves and resizes the view under a pointer that
			// stays put while it follows each step, so a position in the view moves by whatever the host moved the view's
			// corner, and a drag measured in the view feeds that back into the next size
			bool viewPointToScreen(const double _x, const double _y, double& _sx, double& _sy) const override
			{
				NSView* view = (__bridge NSView*)nativeView();
				if (!view || !view.window)
					return false;
				const NSPoint local = NSMakePoint(_x, view.isFlipped ? _y : view.bounds.size.height - _y);
				const NSPoint screen = [view.window convertPointToScreen:[view convertPoint:local toView:nil]];
				_sx = screen.x;
				_sy = -screen.y;
				return true;
			}
			void* nativeView() const override
			{
				auto* s = m_context.getSurface();
				return s && m_context.isAttached() ? s->view() : nullptr;
			}

		private:
			void metalContextCreated(MetalContext&) override
			{
				if (m_listener)
					m_listener->backendCreated(*this);
			}
			void renderMetal(MetalContext&) override
			{
				if (m_listener)
					m_listener->renderBackend(*this);
			}
			void metalContextClosing(MetalContext&) override
			{
				if (m_listener)
					m_listener->backendClosing(*this);
			}

			MetalContext m_context;
			RenderBackend::Listener* m_listener = nullptr;
			void* m_drawable = nullptr;	// render thread
			CAMetalLayer* m_warmLayer = nil;	// render thread: acquireWarmFrame
			id<CAMetalDrawable> m_warmDrawable = nil;
		};
	}

	std::unique_ptr<RenderBackend> createMetalRenderBackend()
	{
		if (!RmlMetal::IsSupported())
			return {};
		auto backend = std::make_unique<MetalBackend>();
		if (!backend->valid())
			return {};
		return backend;
	}
}
