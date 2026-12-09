#pragma once

// The OpenGL 3 backend of the RmlUi editor component: gearmulator's RenderInterface_GL3 (the renderer upstream's framework
// build uses on Windows and Linux) with RmlUi's glad loader. So far offscreen only: frames go into the backend's own
// framebuffer object, for captures and tests. The context comes from Pulp's offscreen GlSurface where the SDK has one
// (macOS: CGL) and from EGL otherwise (Linux: surfaceless Mesa, llvmpipe without a GPU).

#include "pulpRenderBackend.h"

#include <memory>

namespace juceRmlUi
{
	struct Gl3OffscreenOptions
	{
		// device pixels per logical point, as a window's backing scale would be
		double scale = 1.0;
		// use RmlUi's GL3 renderer even on a software rasterizer (upstream falls back to its own software renderer
		// there; the Pulp lane has none)
		bool allowSoftwareRasterizer = true;
	};

	struct Gl3WindowOptions
	{
		bool allowSoftwareRasterizer = true;
		// 0 swaps at once, 1 waits for the vertical blank
		int swapInterval = 1;
	};

#if GM_PULP_NATIVE_SURFACE
	// A child window of the host's window with a GL 3.3 core context (Pulp's windowed GlSurface: WGL on Windows). Null
	// where the SDK has no windowed GL backend (macOS, and Linux until its X11 backend lands). Input is not wired: the
	// GlSurface has no input API yet.
	std::unique_ptr<RenderBackend> createGl3WindowBackend(const Gl3WindowOptions& _options);
#endif

	// Null where no offscreen OpenGL context can be made.
	std::unique_ptr<RenderBackend> createGl3OffscreenBackend(const Gl3OffscreenOptions& _options);
}
