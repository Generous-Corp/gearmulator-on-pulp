#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "RmlUi/Core/Types.h"

namespace Rml
{
	class CoreInstance;
}

namespace juceRmlUi
{
	// An image decoded from a skin resource. The renderer proxy keeps it until the render
	// thread turns it into a texture.
	class DecodedImage
	{
	public:
		virtual ~DecodedImage() = default;

		virtual Rml::Vector2i getSize() const = 0;

		// Writes the pixels in the layout Rml::RenderInterface::GenerateTexture expects
		// (premultiplied RGBA), resampled to _size first if it differs from getSize().
		virtual bool toBuffer(Rml::CoreInstance& _coreInstance, std::vector<uint8_t>& _buffer, Rml::Vector2i _size) = 0;
	};

	// Image decoding for the renderer proxy. The implementation is chosen at link time:
	// rmlImageDecoderJuce.cpp decodes with JUCE, another frontend links
	// its own.
	namespace imageDecoder
	{
		// Decodes an image file held in memory. Returns null if it cannot be decoded.
		std::shared_ptr<DecodedImage> decode(const char* _data, uint32_t _size);

		// The image shown in place of one that is missing or cannot be decoded.
		std::shared_ptr<DecodedImage> createPlaceholder();
	}
}
