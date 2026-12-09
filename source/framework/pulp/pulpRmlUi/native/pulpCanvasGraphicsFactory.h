#pragma once

// The Pulp build's CanvasGraphics on a CanvasRaster. Implemented by the canvas slice
// (pulpRmlUi/native/canvas/).

#include <memory>

namespace juceRmlUi
{
	class CanvasGraphics;
	class CanvasRaster;

	std::unique_ptr<CanvasGraphics> createCanvasGraphics(CanvasRaster& _raster);
}
