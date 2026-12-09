#pragma once

// The drawing operations the canvas tests compare across builds. Each draws into a
// 64x48 surface through CanvasGraphics only, so the original build (JuceCanvasGraphics) and
// the Pulp build (createCanvasGraphics) run exactly the same calls.
//
// _dx moves everything right (the 1 px control), _altStop changes one gradient or image
// colour (the stop control). Operations without a gradient ignore _altStop.

#include "juceRmlUi/rmlCanvasGraphics.h"

#include <cmath>
#include <vector>

namespace juceRmlUi::canvasOps
{
	constexpr int g_width = 64;
	constexpr int g_height = 48;

	struct Op
	{
		const char* name;
		bool hasStopControl;
		void (*draw)(CanvasGraphics&, float _dx, bool _altStop);
	};

	inline void background(CanvasGraphics& _g)
	{
		_g.fillAll(0xff202830);
	}

	inline CanvasLinearGradient redToBlue(const float _x1, const float _x2, const bool _alt)
	{
		CanvasLinearGradient g;
		g.x1 = _x1;
		g.x2 = _x2;
		g.stops = { { 0.0f, 0xffff0000 }, { 1.0f, _alt ? 0xff00ff00 : 0xff0000ff } };
		return g;
	}

	inline const std::vector<Op>& ops()
	{
		static const std::vector<Op> list = {
			{ "fillRect-float", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					g.setColour(0xffffcc00);
					g.fillRect(CanvasRect{ 10.25f + dx, 8.5f, 30.5f, 20.75f });
				} },
			{ "fillRect-int", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					g.setColour(0x80ffcc00);
					g.fillRect(CanvasRectI{ 10 + static_cast<int>(dx), 8, 30, 20 });
				} },
			{ "fillEllipse", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					g.setColour(0xff00ffff);
					g.fillEllipse({ 8.5f + dx, 6.0f, 40.0f, 30.0f });
				} },
			{ "linearGradient", true, [](CanvasGraphics& g, float dx, bool alt)
				{
					background(g);
					g.setLinearGradient(redToBlue(8.0f + dx, 56.0f + dx, alt));
					g.fillRect(CanvasRect{ 8.0f + dx, 8.0f, 48.0f, 32.0f });
				} },
			{ "linearGradient-translucent", true, [](CanvasGraphics& g, float dx, bool alt)
				{
					background(g);
					CanvasLinearGradient lg;
					lg.x1 = 4.0f + dx; lg.y1 = 4.0f;
					lg.x2 = 60.0f + dx; lg.y2 = 44.0f;
					lg.stops = { { 0.0f, 0xffffffff }, { 0.5f, alt ? 0x80ff0000 : 0x8000ff00 }, { 1.0f, 0x00000000 } };
					g.setLinearGradient(lg);
					g.fillAll();
				} },
			{ "lookupTable-imageFill", true, [](CanvasGraphics& g, float dx, bool alt)
				{
					background(g);
					const auto lut = g.createGradientLookupTable(redToBlue(0.0f, 1.0f, alt), 64);
					CanvasImage image;
					image.width = 40;
					image.height = 24;
					image.pixels.resize(static_cast<size_t>(image.width) * image.height);
					for (int y = 0; y < image.height; ++y)
						for (int x = 0; x < image.width; ++x)
							image.pixels[static_cast<size_t>(y) * image.width + x] = lut[static_cast<size_t>((x * 63) / (image.width - 1))];
					g.setImageFill(image, 12.0f + dx, 10.0f);
					g.fillRect(CanvasRect{ 12.0f + dx, 10.0f, 40.0f, 24.0f });
				} },
			{ "fillPath-triangle", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasPath p;
					p.startNewSubPath(6.0f + dx, 42.0f);
					p.lineTo(32.3f + dx, 5.6f);
					p.lineTo(58.0f + dx, 42.0f);
					p.closeSubPath();
					g.setColour(0xffffcc00);
					g.fillPath(p);
				} },
			{ "fillPath-arc", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasPath p;
					p.startNewSubPath(32.0f + dx, 24.0f);
					p.addCentredArc(32.0f + dx, 24.0f, 20.0f, 16.0f, 0.3f, 0.2f, 4.5f, false);
					p.closeSubPath();
					g.setColour(0xff40ff80);
					g.fillPath(p);
				} },
			{ "fillPath-curves", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasPath p;
					p.startNewSubPath(6.0f + dx, 40.0f);
					p.quadraticTo(20.0f + dx, 2.0f, 34.0f + dx, 30.0f);
					p.cubicTo(44.0f + dx, 48.0f, 54.0f + dx, 0.0f, 60.0f + dx, 30.0f);
					p.lineTo(60.0f + dx, 44.0f);
					p.closeSubPath();
					g.setColour(0xffff6040);
					g.fillPath(p);
				} },
			{ "fillPath-offset-rects", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasPath p;
					p.addRectangle(0.0f, 0.0f, 5.0f, 7.0f);
					p.addRectangle(6.0f, 0.0f, -3.0f, 7.0f);
					g.setColour(0xffe0e0e0);
					for (int i = 0; i < 6; ++i)
						g.fillPath(p, 4.0f + dx + 9.5f * i, 6.0f + 5.25f * (i % 3));
				} },
			{ "stroke-miter-butt", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasPath p;
					p.startNewSubPath(6.0f + dx, 40.0f);
					p.lineTo(20.0f + dx, 8.0f);
					p.lineTo(34.0f + dx, 36.0f);
					p.lineTo(58.0f + dx, 30.0f);
					g.setColour(0xff00ffff);
					g.strokePath(p, { 4.0f, CanvasJoin::Mitered, CanvasCap::Butt });
				} },
			{ "stroke-round-round", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasPath p;
					p.startNewSubPath(6.0f + dx, 40.0f);
					p.lineTo(20.0f + dx, 8.0f);
					p.lineTo(34.0f + dx, 36.0f);
					p.lineTo(58.0f + dx, 30.0f);
					g.setColour(0xff00ffff);
					g.strokePath(p, { 5.0f, CanvasJoin::Curved, CanvasCap::Rounded });
				} },
			{ "stroke-bevel-square-closed", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasPath p;
					p.startNewSubPath(10.0f + dx, 10.0f);
					p.lineTo(54.0f + dx, 14.0f);
					p.lineTo(30.0f + dx, 40.0f);
					p.closeSubPath();
					p.startNewSubPath(6.0f + dx, 44.0f);
					p.lineTo(20.0f + dx, 44.0f);
					g.setColour(0xffff00ff);
					g.strokePath(p, { 3.0f, CanvasJoin::Beveled, CanvasCap::Square });
				} },
			{ "stroke-sharp-miter", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasPath p;
					p.startNewSubPath(6.0f + dx, 40.0f);
					p.lineTo(32.0f + dx, 10.0f);
					p.lineTo(38.0f + dx, 40.0f);
					p.lineTo(40.0f + dx, 12.0f);
					g.setColour(0xffffffff);
					g.strokePath(p, { 3.0f, CanvasJoin::Mitered, CanvasCap::Butt });
				} },
			{ "drawLine", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					g.setColour(0xffffffff);
					g.drawLine(4.0f + dx, 4.0f, 60.0f + dx, 30.0f);
					g.drawLine(4.0f + dx, 20.0f, 30.0f + dx, 44.0f, 3.0f);
					g.drawLine(40.0f + dx, 40.5f, 60.0f + dx, 40.5f);
				} },
			{ "clip-path", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					g.saveState();
					CanvasPath clip;
					clip.addCentredArc(32.0f + dx, 24.0f, 18.0f, 18.0f, 0.0f, 0.0f, 6.2831853f, true);
					clip.closeSubPath();
					g.reduceClipRegion(clip);
					g.setColour(0xffffcc00);
					g.fillAll();
					g.restoreState();
					g.setColour(0xff0000ff);
					g.fillRect(CanvasRectI{ 0, 0, 8, 8 });
				} },
			{ "clearRect-clip", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					g.saveState();
					g.reduceClipRegion(CanvasRectI{ 10 + static_cast<int>(dx), 6, 30, 30 });
					g.clearRect({ 4, 4, 40, 20 });
					g.restoreState();
				} },
			{ "translation", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					g.saveState();
					g.addTranslation(10.5f + dx, 6.0f);
					g.setColour(0xff80ff00);
					g.fillRect(CanvasRect{ 0.0f, 0.0f, 20.0f, 12.0f });
					const auto clip = g.getClipBounds();
					g.setColour(0xffff0000);
					g.fillRect(CanvasRectI{ clip.x + clip.width - 6, clip.y + clip.height - 6, 4, 4 });
					g.restoreState();
				} },
			{ "writePixels", false, [](CanvasGraphics& g, float dx, bool)
				{
					background(g);
					CanvasImage image;
					image.width = 20;
					image.height = 10;
					image.pixels.resize(200);
					const int shift = static_cast<int>(dx);
					for (int y = 0; y < 10; ++y)
						for (int x = 0; x < 20; ++x)
							image.pixels[static_cast<size_t>(y) * 20 + x] = ((x + shift) % 3 == 0) ? 0xffff0000 : 0x80004080;
					g.writePixels(image);
				} },
		};
		return list;
	}
}
