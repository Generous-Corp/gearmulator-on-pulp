#pragma once

// The pieces of the Pulp image decoder that its tests check on their own.

#include <cstdint>
#include <functional>
#include <vector>

#include "RmlUi/Core/Types.h"

namespace juceRmlUi::pulpImage
{
	// The original's premultiplication, round(c * a / 255), applied in place to
	// straight RGBA8 (measured; see pulpImageDecoder.cpp).
	void premultiply(std::vector<uint8_t>& _rgba);

	// The decode step before premultiplication: straight-alpha RGBA8.
	bool decodeStraight(const char* _data, uint32_t _size, std::vector<uint8_t>& _rgba, Rml::Vector2i& _dims);

	// The texture bytes of a PNG: premultiplied RGBA8.
	bool decodePremultiplied(const char* _data, uint32_t _size, std::vector<uint8_t>& _rgba, Rml::Vector2i& _dims);

	// Blocks until every background image decode in this library has finished. A renderer calls it before it takes the
	// document lock for a frame, so the wait for pixels does not hold up the thread that builds the document. With an abort
	// condition the wait ends early, returning false, once it holds: an editor that is closing must not wait for pixels
	// nobody will draw.
	bool waitForPendingDecodes(const std::function<bool()>& _abort = {});

	// Bilinear on premultiplied pixels: the texture of an image larger than the renderer's limit. Rows are computed on
	// several threads where the platform has a pool; each row's bytes do not depend on how the rows are split.
	std::vector<uint8_t> resample(const std::vector<uint8_t>& _rgba, Rml::Vector2i _from, Rml::Vector2i _to);

	// The texture limit of the renderer in use (its largest side, where any size up to it is valid; 0: none known). An
	// image decoded after this is set and larger than the limit is also resampled to it in the background, so the
	// renderer finds the texture's bytes ready. A renderer that asks for another size still gets them computed then.
	// Known limitation: the limit is one per process, the last renderer created sets it. Renderers with different limits
	// in one process would each get correct bytes, but only the last one's would be ready; every macOS renderer is Metal
	// at 4096, so they agree there.
	void setTextureLimit(int _maxSize);

	// The texture size an image of _size gets under the limit set (each side clamped to it).
	Rml::Vector2i textureSizeUnderLimit(Rml::Vector2i _size);

	// textures resampled in the background since the library loaded (tests: which path a texture's bytes took)
	uint64_t backgroundResamples();
}
