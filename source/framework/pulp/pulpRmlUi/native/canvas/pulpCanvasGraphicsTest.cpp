// Per-operation pixel tests of the Pulp build's CanvasGraphics (createCanvasGraphics on
// a CanvasRaster), against the original build's renders of the same calls (canvasOps.h,
// rendered by canvasJuceReference).
//
// For each operation:
//   - a few pixels are checked against values that follow from the operation alone
//     (no reference needed), so the test means something without the original build;
//   - with --reference, the share of pixels that differ from the original render by more
//     than 16 in any channel must stay within the threshold, the larger of the framework
//     render's own repeat floor and --max-diff-share;
//   - controls: the operation moved 1 px right must differ from our render and, against
//     the original render, exceed the threshold; for gradients, whose 1 px move is too smooth
//     to exceed it, a changed colour must exceed it instead.
//
// Usage: pulpCanvasGraphicsTest <output dir> [--reference <dir>] [--max-diff-share <fraction>]

#include "canvasOps.h"

#include "pulpCanvasGraphicsFactory.h"
#include "pulpCanvasRaster.h"

#include "lodepng.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace
{
	using namespace juceRmlUi;

	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		std::fflush(stdout);
		if (!_ok)
			++g_failures;
	}

	std::vector<uint8_t> render(const canvasOps::Op& _op, const float _dx, const bool _alt)
	{
		CanvasRaster raster(canvasOps::g_width, canvasOps::g_height);
		{
			const auto g = createCanvasGraphics(raster);
			_op.draw(*g, _dx, _alt);
		}
		return raster.pixels();
	}

	struct Rgba
	{
		int r, g, b, a;
	};

	Rgba at(const std::vector<uint8_t>& _p, const int _x, const int _y)
	{
		const auto* q = &_p[(static_cast<size_t>(_y) * canvasOps::g_width + _x) * 4];
		return { q[0], q[1], q[2], q[3] };
	}

	std::string describe(const Rgba& _c)
	{
		char text[64];
		std::snprintf(text, sizeof(text), "(%d,%d,%d,%d)", _c.r, _c.g, _c.b, _c.a);
		return text;
	}

	bool near(const Rgba& _c, const Rgba& _w, const int _t)
	{
		return std::abs(_c.r - _w.r) <= _t && std::abs(_c.g - _w.g) <= _t && std::abs(_c.b - _w.b) <= _t && std::abs(_c.a - _w.a) <= _t;
	}

	// Pixels that follow from the operation itself: interiors, untouched background,
	// exact blending of a half-transparent colour, cleared pixels, written pixels.
	struct Probe
	{
		const char* op;
		int x, y;
		Rgba want;
		int tolerance;
	};

	constexpr Rgba g_bg{ 0x20, 0x28, 0x30, 255 };

	const Probe g_probes[] = {
		{ "fillRect-float", 20, 18, { 0xff, 0xcc, 0x00, 255 }, 0 },
		{ "fillRect-float", 9, 18, g_bg, 0 },
		{ "fillRect-int", 20, 18, { (0xff * 128 + 0x20 * 127 + 127) / 255, (0xcc * 128 + 0x28 * 127 + 127) / 255, (0x30 * 127 + 127) / 255, 255 }, 1 },
		{ "fillRect-int", 9, 18, g_bg, 0 },
		{ "fillRect-int", 10, 8, { (0xff * 128 + 0x20 * 127 + 127) / 255, (0xcc * 128 + 0x28 * 127 + 127) / 255, (0x30 * 127 + 127) / 255, 255 }, 1 },
		{ "fillEllipse", 28, 21, { 0x00, 0xff, 0xff, 255 }, 0 },
		{ "fillEllipse", 9, 7, g_bg, 0 },
		{ "linearGradient", 8, 20, { 255, 0, 0, 255 }, 8 },
		{ "linearGradient", 55, 20, { 0, 0, 255, 255 }, 8 },
		{ "linearGradient", 31, 20, { 128, 0, 127, 255 }, 8 },
		{ "fillPath-triangle", 32, 38, { 0xff, 0xcc, 0x00, 255 }, 0 },
		{ "fillPath-triangle", 8, 10, g_bg, 0 },
		{ "fillPath-arc", 37, 31, { 0x40, 0xff, 0x80, 255 }, 0 },
		{ "fillPath-arc", 32, 10, g_bg, 0 },
		{ "stroke-miter-butt", 13, 24, { 0x00, 0xff, 0xff, 255 }, 0 },
		{ "stroke-miter-butt", 13, 33, g_bg, 0 },
		{ "drawLine", 32, 17, { 255, 255, 255, 255 }, 160 },
		{ "clip-path", 32, 24, { 0xff, 0xcc, 0x00, 255 }, 0 },
		{ "clip-path", 60, 4, g_bg, 0 },
		{ "clip-path", 4, 4, { 0, 0, 0xff, 255 }, 0 },
		{ "clearRect-clip", 20, 10, { 0, 0, 0, 0 }, 0 },
		{ "clearRect-clip", 6, 10, g_bg, 0 },
		{ "clearRect-clip", 20, 30, g_bg, 0 },
		{ "translation", 20, 10, { 0x80, 0xff, 0x00, 255 }, 0 },
		{ "translation", 60, 44, { 0xff, 0x00, 0x00, 255 }, 0 },
		{ "writePixels", 0, 0, { 0xff, 0x00, 0x00, 255 }, 0 },
		{ "writePixels", 1, 0, { 0x00, 0x40, 0x80, 0x80 }, 0 },
		{ "writePixels", 25, 5, g_bg, 0 },
	};

	struct Diff
	{
		double share = 1.0;
		double mean = 255.0;
		int max = 255;
	};

	Diff compare(const std::vector<uint8_t>& _a, const std::vector<uint8_t>& _b)
	{
		Diff d;
		if (_a.size() != _b.size() || _a.empty())
			return d;
		size_t over = 0;
		double sum = 0.0;
		int maxDiff = 0;
		for (size_t i = 0; i < _a.size(); i += 4)
		{
			int pixelMax = 0;
			for (size_t c = 0; c < 4; ++c)
			{
				const auto diff = std::abs(static_cast<int>(_a[i + c]) - static_cast<int>(_b[i + c]));
				sum += diff;
				pixelMax = std::max(pixelMax, diff);
			}
			maxDiff = std::max(maxDiff, pixelMax);
			if (pixelMax > 16)
				++over;
		}
		d.share = static_cast<double>(over) / static_cast<double>(_a.size() / 4);
		d.mean = sum / static_cast<double>(_a.size());
		d.max = maxDiff;
		return d;
	}

	std::string describe(const Diff& _d)
	{
		char text[128];
		std::snprintf(text, sizeof(text), "share_over_16=%.4f mean_abs=%.3f max=%d", _d.share, _d.mean, _d.max);
		return text;
	}

	std::vector<uint8_t> readRaw(const std::filesystem::path& _file)
	{
		std::ifstream f(_file, std::ios::binary);
		return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc < 2)
	{
		std::fprintf(stderr, "usage: pulpCanvasGraphicsTest <output dir> [--reference <dir>] [--max-diff-share <fraction>]\n");
		return 2;
	}

	const std::filesystem::path outDir = _argv[1];
	std::string referenceDir;
	double maxDiffShare = 0.0;
	for (int i = 2; i + 1 < _argc; i += 2)
	{
		if (std::strcmp(_argv[i], "--reference") == 0)
			referenceDir = _argv[i + 1];
		else if (std::strcmp(_argv[i], "--max-diff-share") == 0)
			maxDiffShare = std::atof(_argv[i + 1]);
	}
	std::filesystem::create_directories(outDir);

	for (const auto& op : canvasOps::ops())
	{
		const std::string name = op.name;
		const auto ours = render(op, 0.0f, false);
		lodepng::encode((outDir / (name + ".png")).string(), ours, canvasOps::g_width, canvasOps::g_height);
		{
			std::ofstream f(outDir / (name + ".rgba"), std::ios::binary);
			f.write(reinterpret_cast<const char*>(ours.data()), static_cast<std::streamsize>(ours.size()));
		}

		check(render(op, 0.0f, false) == ours, name + ": repeat render is identical");

		const auto moved = render(op, 1.0f, false);
		check(moved != ours, name + " control: the 1 px move changes the render");
		if (op.hasStopControl)
			check(render(op, 0.0f, true) != ours, name + " control: the changed colour changes the render");

		for (const auto& probe : g_probes)
		{
			if (name != probe.op)
				continue;
			const auto c = at(ours, probe.x, probe.y);
			char text[200];
			std::snprintf(text, sizeof(text), "%s pixel (%d,%d) %s, want %s +-%d", probe.op, probe.x, probe.y,
				describe(c).c_str(), describe(probe.want).c_str(), probe.tolerance);
			check(near(c, probe.want, probe.tolerance), text);
		}

		if (referenceDir.empty())
			continue;

		const std::filesystem::path ref(referenceDir);
		const auto juce = readRaw(ref / (name + ".rgba"));
		const auto floor = compare(juce, readRaw(ref / (name + "-repeat.rgba")));
		const auto diff = compare(ours, juce);
		const auto control = compare(moved, juce);
		const auto threshold = std::max(floor.share, maxDiffShare);

		std::printf("MEASURE %s floor: %s | pulp vs juce: %s | moved vs juce: %s\n", name.c_str(),
			describe(floor).c_str(), describe(diff).c_str(), describe(control).c_str());
		check(diff.share <= threshold, name + ": Pulp vs JUCE within the threshold");
		// A smooth gradient moved 1 px changes too few pixels by more than 16 levels to
		// read above the threshold; its control is the changed colour below.
		if (!op.hasStopControl)
			check(control.share > threshold, name + " control: the 1 px move exceeds the threshold");

		if (op.hasStopControl)
		{
			const auto stopControl = compare(render(op, 0.0f, true), juce);
			std::printf("MEASURE %s changed colour vs juce: %s\n", name.c_str(), describe(stopControl).c_str());
			check(stopControl.share > threshold, name + " control: the changed colour exceeds the threshold");
		}
	}

	std::printf("%s pulpCanvasGraphicsTest failures=%d\n", g_failures ? "FAIL" : "PASS", g_failures);
	return g_failures ? 1 : 0;
}
