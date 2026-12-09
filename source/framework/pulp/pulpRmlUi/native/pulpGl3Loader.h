#pragma once

// The OpenGL loader for gearmulator's GL3 renderer (juceRmlUi/RmlUi_Renderer_GL3.cpp) in the Pulp lane: RmlUi's own glad
// loader (RmlUi Backends/RmlUi_Include_GL3.h, MIT), named as the renderer's RMLUI_GL3_CUSTOM_LOADER. glad declares the
// GL functions globally, which is where the renderer calls them.

#include "RmlUi_Include_GL3.h"

// GL_R: the pixel format the renderer passes for single-channel textures. the original framework's headers define it (0x2002, the legacy
// texture-coordinate name), glad's core header does not; the same value keeps the renderer's behaviour as upstream's,
// where a core context rejects that format the same way.
#ifndef GL_R
#define GL_R 0x2002
#endif

namespace juceRmlUi::gl3
{
	// Loads the GL entry points for the context current on this thread (glad's built-in loader: the system GL library's
	// own lookup). False when the context offers no OpenGL 3.3 core entry points.
	bool loadGl();

	// The framebuffer the renderer's "framebuffer 0" means on this thread: the window's default framebuffer (0), or an
	// offscreen backend's own. The GL3 renderer ends each frame by drawing to framebuffer 0; an offscreen surface has
	// none, so binds of 0 are sent to this one. Set before the renderer's EndFrame.
	void setDefaultFramebuffer(GLuint _framebuffer);
}
