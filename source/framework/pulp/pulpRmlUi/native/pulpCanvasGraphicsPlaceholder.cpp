// Placeholder for createCanvasGraphics until the canvas slice's rasterizer exists
// (pulpRmlUi/native/canvas/). It draws nothing: every canvas stays transparent, and
// EL-canvas / LUA-canvas stay expected-fail (see the conformance test list).
// The build uses the canvas slice's implementation instead as soon as it is there.

#include "juceRmlUi/rmlCanvasGraphics.h"

#include "pulpCanvasGraphicsFactory.h"
#include "pulpCanvasRaster.h"

namespace juceRmlUi
{
	namespace
	{
		class NullCanvasGraphics final : public CanvasGraphics
		{
		public:
			explicit NullCanvasGraphics(CanvasRaster& _raster) : m_raster(_raster) {}

			int getWidth() const override { return m_raster.width(); }
			int getHeight() const override { return m_raster.height(); }
			void setColour(uint32_t) override {}
			void setLinearGradient(const CanvasLinearGradient&) override {}
			void setImageFill(const CanvasImage&, float, float) override {}
			void fillAll() override {}
			void fillAll(uint32_t) override {}
			void fillRect(const CanvasRect&) override {}
			void fillRect(const CanvasRectI&) override {}
			void fillEllipse(const CanvasRect&) override {}
			void drawLine(float, float, float, float) override {}
			void drawLine(float, float, float, float, float) override {}
			void fillPath(const CanvasPath&) override {}
			void fillPath(const CanvasPath&, float, float) override {}
			void strokePath(const CanvasPath&, const CanvasStroke&) override {}
			void writePixels(const CanvasImage&) override {}
			void clearRect(const CanvasRectI&) override {}
			void clear() override { m_raster.clear(); }
			void saveState() override {}
			void restoreState() override {}
			void reduceClipRegion(const CanvasPath&) override {}
			void reduceClipRegion(const CanvasRectI&) override {}
			CanvasRectI getClipBounds() const override { return {0, 0, m_raster.width(), m_raster.height()}; }
			void addTranslation(float, float) override {}
			CanvasPath createStrokedPath(const CanvasPath& _path, const CanvasStroke&) const override { return _path; }
			CanvasRectI getPathBounds(const CanvasPath&) const override { return {0, 0, m_raster.width(), m_raster.height()}; }
			std::vector<uint32_t> createGradientLookupTable(const CanvasLinearGradient&, const int _count) const override { return std::vector<uint32_t>(static_cast<size_t>(_count), 0); }

		private:
			CanvasRaster& m_raster;
		};
	}

	std::unique_ptr<CanvasGraphics> createCanvasGraphics(CanvasRaster& _raster)
	{
		return std::make_unique<NullCanvasGraphics>(_raster);
	}
}
