// glad's implementation (RmlUi Backends/RmlUi_Include_GL3.h) and the default-framebuffer redirect (pulpGl3Loader.h).

#define GLAD_GL_IMPLEMENTATION
#include "pulpGl3Loader.h"

namespace juceRmlUi::gl3
{
	namespace
	{
		thread_local GLuint g_defaultFramebuffer = 0;
		PFNGLBINDFRAMEBUFFERPROC g_bindFramebuffer = nullptr;

		void GLAD_API_PTR bindFramebuffer(const GLenum _target, const GLuint _framebuffer)
		{
			g_bindFramebuffer(_target, _framebuffer ? _framebuffer : g_defaultFramebuffer);
		}
	}

	bool loadGl()
	{
		if (!gladLoaderLoadGL())
			return false;
		if (!glad_glBindFramebuffer || !glad_glBlitFramebuffer || !glad_glCreateShader)
			return false;
		// glad's pointer for glBindFramebuffer is the one every call in the renderer goes through
		if (glad_glBindFramebuffer != &bindFramebuffer)
		{
			g_bindFramebuffer = glad_glBindFramebuffer;
			glad_glBindFramebuffer = &bindFramebuffer;
		}
		return true;
	}

	void setDefaultFramebuffer(const GLuint _framebuffer)
	{
		g_defaultFramebuffer = _framebuffer;
	}
}
