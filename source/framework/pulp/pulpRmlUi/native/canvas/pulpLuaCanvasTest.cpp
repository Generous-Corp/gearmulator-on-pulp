// Tests the Lua canvas of the Pulp build: upstream's Lua canvas types
// (juceRmlUi/rmlLuaCanvas.cpp, compiled unchanged) run a script against a CanvasContext
// drawing through createCanvasGraphics into a CanvasRaster, the way the canvas element
// paints, and the pixels are checked. The original reference (canvasJuceReference) runs the
// same script through the same types on JuceCanvasGraphics.
//
// Rows:
//   LUA-canvas  the drawing API draws what the script asks for: a background fill,
//               a linear gradient, a radial gradient in an arc path, a filled path
//               and a stroked path are sampled at known pixels. Control: the same
//               script with every shape moved 1 px right must fail the checks.
//   with --reference <dir>, the pixels are compared with the original build's render
//               of the same script (canvasJuceReference).
//               The reference's repeat render gives its floor; the reference moved
//               1 px is the control, which must read above the threshold.
//
// Usage: pulpLuaCanvasTest <fixture dir> <output dir> [--reference <dir> --max-diff-share <fraction>]

#include <string>
#include <vector>

#include "juceRmlUi/rmlDataProvider.h"
#include "juceRmlUi/rmlInterfaces.h"

#include "juceRmlUi/rmlCanvasGraphics.h"
#include "juceRmlUi/rmlLuaCanvas.h"

#include "pulpCanvasGraphicsFactory.h"
#include "pulpCanvasRaster.h"

#include "RmlUi/Lua/LuaType.h"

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

namespace Rml::Lua
{
	RMLUI_LUATYPE_DECLARE(juceRmlUi::Context2D)
}

namespace
{
	constexpr int g_width = 200;
	constexpr int g_height = 120;

	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		std::fflush(stdout);
		if (!_ok)
			++g_failures;
	}

	class DirectoryProvider final : public juceRmlUi::DataProvider
	{
	public:
		explicit DirectoryProvider(const std::string& _dir)
		{
			for (const auto& e : std::filesystem::directory_iterator(_dir))
			{
				std::ifstream f(e.path(), std::ios::binary);
				m_files[e.path().filename().string()] = std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			}
		}

		const char* getResourceByFilename(const std::string& _name, uint32_t& _dataSize) override
		{
			const auto it = m_files.find(std::filesystem::path(_name).filename().string());
			if (it == m_files.end())
				return nullptr;
			_dataSize = static_cast<uint32_t>(it->second.size());
			return it->second.data();
		}

		std::vector<std::string> getAllFilenames() override
		{
			std::vector<std::string> names;
			for (const auto& [name, data] : m_files)
				names.push_back(name);
			return names;
		}

	private:
		std::map<std::string, std::string> m_files;
	};

	// Runs canvasPaint (from the fixture script) into a fresh raster through the
	// Pulp build's CanvasGraphics, as the canvas element's paint does.
	std::vector<uint8_t> render(lua_State* L, const int _offset)
	{
		lua_pushinteger(L, _offset);
		lua_setglobal(L, "canvasOffset");

		juceRmlUi::CanvasRaster raster(g_width, g_height);
		const auto graphics = juceRmlUi::createCanvasGraphics(raster);
		juceRmlUi::Context2D ctx(nullptr);
		ctx.begin(*graphics);
		lua_getglobal(L, "canvasPaint");
		Rml::Lua::LuaType<juceRmlUi::Context2D>::push(L, &ctx, false);
		const bool ok = lua_pcall(L, 1, 0, 0) == 0;
		if (!ok)
		{
			std::fprintf(stderr, "canvasPaint failed: %s\n", lua_tostring(L, -1));
			lua_pop(L, 1);
		}
		ctx.end();
		return ok ? raster.pixels() : std::vector<uint8_t>{};
	}

	struct Rgba
	{
		int r, g, b, a;
	};

	Rgba at(const std::vector<uint8_t>& _p, const int _x, const int _y)
	{
		const auto* q = &_p[(static_cast<size_t>(_y) * g_width + _x) * 4];
		return { q[0], q[1], q[2], q[3] };
	}

	bool near(const Rgba& _c, const Rgba& _want, const int _tolerance)
	{
		return std::abs(_c.r - _want.r) <= _tolerance && std::abs(_c.g - _want.g) <= _tolerance &&
			std::abs(_c.b - _want.b) <= _tolerance && std::abs(_c.a - _want.a) <= _tolerance;
	}

	std::string describe(const Rgba& _c)
	{
		char text[64];
		std::snprintf(text, sizeof(text), "(%d,%d,%d,%d)", _c.r, _c.g, _c.b, _c.a);
		return text;
	}

	// The pixel checks of the script. Returns how many fail; prints each when _print.
	int pixelChecks(const std::vector<uint8_t>& _p, const bool _print)
	{
		struct Probe
		{
			const char* what;
			int x, y;
			Rgba want;
			int tolerance;
		};

		const Probe probes[] = {
			{ "background fill", 4, 4, { 0x20, 0x28, 0x30, 255 }, 0 },
			{ "linear gradient start (red)", 10, 30, { 252, 0, 3, 255 }, 6 },
			{ "linear gradient middle", 50, 30, { 127, 0, 128, 255 }, 6 },
			{ "linear gradient end (blue)", 89, 30, { 3, 0, 252, 255 }, 6 },
			{ "linear gradient rectangle left edge (outside)", 9, 30, { 0x20, 0x28, 0x30, 255 }, 0 },
			// the pixel's centre is 0.7 px out, 2.8 % of the way to the transparent green
			{ "radial gradient centre (near white)", 150, 30, { 241, 248, 241, 255 }, 8 },
			{ "radial gradient half radius (half-transparent, over the background)", 162, 30, { 79, 147, 87, 255 }, 10 },
			{ "outside the radial circle", 150, 57, { 0x20, 0x28, 0x30, 255 }, 0 },
			{ "filled path inside", 60, 100, { 0xff, 0xcc, 0x00, 255 }, 0 },
			{ "filled path outside (above the apex)", 60, 62, { 0x20, 0x28, 0x30, 255 }, 0 },
			{ "stroke on the first segment", 127, 90, { 0x00, 0xff, 0xff, 255 }, 0 },
			{ "stroke round cap at the start", 115, 111, { 0x00, 0xff, 0xff, 255 }, 40 },
			{ "beside the stroke", 121, 90, { 0x20, 0x28, 0x30, 255 }, 0 },
		};

		int failures = 0;
		for (const auto& probe : probes)
		{
			const auto c = at(_p, probe.x, probe.y);
			const bool ok = near(c, probe.want, probe.tolerance);
			if (!ok)
				++failures;
			if (_print)
			{
				char text[200];
				std::snprintf(text, sizeof(text), "LUA-canvas %s at (%d,%d): %s, want %s +-%d", probe.what, probe.x, probe.y,
					describe(c).c_str(), describe(probe.want).c_str(), probe.tolerance);
				check(ok, text);
			}
		}
		return failures;
	}

	void writePng(const std::vector<uint8_t>& _p, const std::filesystem::path& _file)
	{
		lodepng::encode(_file.string(), _p, g_width, g_height);
	}

	std::vector<uint8_t> readRaw(const std::filesystem::path& _file)
	{
		std::ifstream f(_file, std::ios::binary);
		return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	}

	struct Diff
	{
		double share = 1.0;		// pixels whose largest channel difference exceeds 16
		double mean = 255.0;	// mean absolute channel difference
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
		std::snprintf(text, sizeof(text), "share_over_16=%.5f mean_abs=%.4f max=%d", _d.share, _d.mean, _d.max);
		return text;
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc < 3)
	{
		std::fprintf(stderr, "usage: pulpLuaCanvasTest <fixture dir> <output dir> [--reference <dir> --max-diff-share <fraction>]\n");
		return 2;
	}

	const std::string fixtureDir = _argv[1];
	const std::filesystem::path outDir = _argv[2];
	std::string referenceDir;
	double maxDiffShare = -1.0;

	for (int i = 3; i + 1 < _argc; i += 2)
	{
		if (std::strcmp(_argv[i], "--reference") == 0)
			referenceDir = _argv[i + 1];
		else if (std::strcmp(_argv[i], "--max-diff-share") == 0)
			maxDiffShare = std::atof(_argv[i + 1]);
	}

	std::filesystem::create_directories(outDir);

	DirectoryProvider provider(fixtureDir);
	juceRmlUi::RmlInterfaces interfaces(provider);
	const juceRmlUi::RmlInterfaces::ScopedAccess access(interfaces);

	auto* L = interfaces.getCoreInstance().lua_state;
	uint32_t size = 0;
	const auto* script = provider.getResourceByFilename("canvas_paint.lua", size);
	if (!script || luaL_loadbuffer(L, script, size, "canvas_paint.lua") != 0 || lua_pcall(L, 0, 0, 0) != 0)
	{
		std::fprintf(stderr, "FAIL loading canvas_paint.lua: %s\n", script ? lua_tostring(L, -1) : "missing");
		return 1;
	}

	const auto pixels = render(L, 0);
	check(pixels.size() == static_cast<size_t>(g_width) * g_height * 4, "the script painted the canvas");
	if (pixels.empty())
		return 1;

	writePng(pixels, outDir / "pulp.png");
	{
		std::ofstream f(outDir / "pulp.rgba", std::ios::binary);
		f.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
	}

	pixelChecks(pixels, true);

	// control: the checks see a 1 px move
	const auto moved = render(L, 1);
	const auto movedFailures = moved.empty() ? -1 : pixelChecks(moved, false);
	check(movedFailures > 0, "LUA-canvas control: the script moved 1 px right fails " + std::to_string(movedFailures) + " pixel checks");

	// a second render repeats the first exactly
	check(render(L, 0) == pixels, "LUA-canvas repeat render is identical");

	if (!referenceDir.empty())
	{
		const auto reference = readRaw(std::filesystem::path(referenceDir) / "juce.rgba");
		const auto repeat = readRaw(std::filesystem::path(referenceDir) / "juce-repeat.rgba");
		const auto referenceMoved = readRaw(std::filesystem::path(referenceDir) / "juce-offset1.rgba");

		check(reference.size() == pixels.size(), "LUA-canvas the JUCE reference has the canvas size");

		const auto floor = compare(reference, repeat);
		const auto ours = compare(pixels, reference);
		const auto control = compare(pixels, referenceMoved);

		std::printf("LUA-canvas floor (JUCE vs JUCE repeat): %s\n", describe(floor).c_str());
		std::printf("LUA-canvas Pulp vs JUCE: %s\n", describe(ours).c_str());
		std::printf("LUA-canvas control (Pulp vs JUCE moved 1 px): %s\n", describe(control).c_str());

		const auto threshold = std::max(floor.share, maxDiffShare);
		check(ours.share <= threshold, "LUA-canvas Pulp vs JUCE within the threshold (share " + std::to_string(ours.share) + " <= " + std::to_string(threshold) + ")");
		check(control.share > threshold, "LUA-canvas control: 1 px move exceeds the threshold (share " + std::to_string(control.share) + " > " + std::to_string(threshold) + ")");
	}

	std::printf("%s pulpLuaCanvasTest failures=%d\n", g_failures ? "FAIL" : "PASS", g_failures);
	return g_failures ? 1 : 0;
}
