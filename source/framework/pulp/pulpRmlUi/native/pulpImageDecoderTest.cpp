// Tests the Pulp image decoder against the original's decoded skin textures.
//
// The expected bytes are computed here from the source pixels with the rule
// stated once, below, not by calling the decoder's own premultiply(). The rule
// is the one measured on the original's uploaded textures ; g_measured holds pairs
// recorded from it, so the test also
// checks the decoder against the original's own bytes. Each comparison is
// paired with a control that a different decoder would fail.
//
// Usage: pulpImageDecoderTest [skin directory...]
// Every PNG under the directories is decoded; the run fails if none is found.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "juceRmlUi/rmlDataProvider.h"
#include "juceRmlUi/rmlImageDecoder.h"
#include "juceRmlUi/rmlRendererProxy.h"

#include "pulpImageDecoder.h"

#include "lodepng.h"

#include "RmlUi/Core/CoreInstance.h"

#include <chrono>
#include <cstdio>
#include <thread>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
	int g_failures = 0;

	// toBuffer() takes the core instance for logging only; an uninitialised one serves.
	Rml::CoreInstance& core()
	{
		static Rml::CoreInstance instance;
		return instance;
	}

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	// The original's premultiplication as measured: round(c * a / 255).
	uint8_t expectedChannel(const unsigned _c, const unsigned _a)
	{
		return static_cast<uint8_t>((_c * _a + 127) / 255);
	}

	// (straight colour, alpha, the original's premultiplied byte), recorded from the
	// installed NodalRed2x's uploaded textures by tools/pulp/texture-probe: a spread
	// of the 4,540 pairs where the original differs from (c * a + 0x7f) >> 8.
	struct MeasuredPair { uint8_t c, a, original; };
	constexpr MeasuredPair g_measured[] = {
		{1, 128, 1}, {17, 203, 14}, {25, 240, 24}, {32, 164, 21}, {37, 183, 27}, {41, 240, 39}, {45, 230, 41}, {49, 159, 31},
		{52, 189, 39}, {55, 216, 47}, {58, 231, 53}, {61, 220, 53}, {64, 150, 38}, {66, 211, 55}, {69, 139, 38}, {71, 214, 60},
		{73, 229, 66}, {76, 136, 41}, {78, 182, 56}, {80, 203, 64}, {82, 220, 71}, {85, 137, 46}, {87, 219, 75}, {92, 107, 39},
		{98, 210, 81}, {103, 247, 100}, {106, 254, 106}, {109, 245, 105}, {113, 225, 100}, {120, 254, 120}, {125, 248, 122}, {132, 202, 105},
		{135, 232, 123}, {138, 247, 134}, {146, 249, 143}, {153, 211, 127}, {159, 211, 132}, {163, 231, 148}, {170, 169, 113}, {173, 166, 113},
		{175, 68, 47}, {176, 168, 116}, {177, 253, 176}, {179, 249, 175}, {182, 144, 103}, {185, 183, 133}, {190, 169, 126}, {195, 251, 192},
		{201, 204, 161}, {206, 235, 190}, {209, 243, 199}, {213, 213, 178}, {218, 126, 108}, {222, 102, 89}, {225, 250, 221}, {229, 237, 213},
		{232, 251, 228}, {235, 156, 144}, {237, 187, 174}, {239, 243, 228}, {242, 84, 80}, {244, 253, 242}, {249, 254, 248}, {252, 230, 227},
	};

	std::vector<uint8_t> expectedFromStraight(const std::vector<uint8_t>& _straight)
	{
		std::vector<uint8_t> e(_straight.size());
		for (size_t i = 0; i < e.size(); i += 4)
		{
			for (size_t c = 0; c < 3; ++c)
				e[i + c] = expectedChannel(_straight[i + c], _straight[i + 3]);
			e[i + 3] = _straight[i + 3];
		}
		return e;
	}

	size_t countDifferent(const std::vector<uint8_t>& _a, const std::vector<uint8_t>& _b)
	{
		if (_a.size() != _b.size())
			return SIZE_MAX;
		size_t n = 0;
		for (size_t i = 0; i < _a.size(); ++i)
			n += _a[i] != _b[i];
		return n;
	}

	std::vector<uint8_t> encode(const std::vector<uint8_t>& _raw, const unsigned _w, const unsigned _h, const LodePNGColorType _type, const unsigned _depth)
	{
		lodepng::State state;
		state.info_raw.colortype = _type;
		state.info_raw.bitdepth = _depth;
		state.info_png.color.colortype = _type;
		state.info_png.color.bitdepth = _depth;
		state.encoder.auto_convert = 0;
		std::vector<uint8_t> png;
		if (lodepng::encode(png, _raw, _w, _h, state) != 0)
			return {};
		return png;
	}

	bool decodeTexture(const std::vector<uint8_t>& _png, std::vector<uint8_t>& _out, Rml::Vector2i& _size)
	{
		auto image = juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(_png.data()), static_cast<uint32_t>(_png.size()));
		if (!image)
			return false;
		_size = image->getSize();
		return image->toBuffer(core(), _out, _size);
	}

	void testRgba8AlphaEdges()
	{
		const unsigned alphas[] = {0, 1, 2, 127, 128, 254, 255};
		const unsigned colours[] = {0, 1, 127, 128, 254, 255};
		const unsigned w = std::size(colours), h = std::size(alphas);
		std::vector<uint8_t> straight;
		for (const auto a : alphas)
			for (const auto c : colours)
				straight.insert(straight.end(), {static_cast<uint8_t>(c), static_cast<uint8_t>(255 - c), static_cast<uint8_t>(c / 2), static_cast<uint8_t>(a)});

		const auto png = encode(straight, w, h, LCT_RGBA, 8);
		std::vector<uint8_t> out;
		Rml::Vector2i size;
		const bool ok = !png.empty() && decodeTexture(png, out, size);
		check(ok && size == Rml::Vector2i(static_cast<int>(w), static_cast<int>(h)), "RGBA8: decodes at its size");

		const auto expected = expectedFromStraight(straight);
		check(countDifferent(out, expected) == 0, "RGBA8: bytes equal the original's premultiplied pixels over alpha 0..255 edges");
		check(countDifferent(straight, expected) > 0, "RGBA8 control: a straight-alpha buffer differs from the expected bytes");

		// a rounding that shifts by 8 instead of dividing by 255 is a different decoder
		std::vector<uint8_t> shifted = straight;
		for (size_t i = 0; i < shifted.size(); i += 4)
			for (size_t c = 0; c < 3; ++c)
				shifted[i + c] = straight[i + 3] == 0 ? 0 : straight[i + 3] == 255 ? straight[i + c]
					: static_cast<uint8_t>((straight[i + c] * straight[i + 3] + 0x7f) >> 8);
		check(countDifferent(shifted, expected) > 0, "RGBA8 control: a (c * a + 0x7f) >> 8 premultiply differs from the expected bytes");
	}

	// The decoder against the original's own bytes: one pixel per measured pair.
	void testMeasuredPairs()
	{
		std::vector<uint8_t> straight;
		for (const auto& p : g_measured)
			straight.insert(straight.end(), {p.c, p.c, p.c, p.a});
		const auto png = encode(straight, static_cast<unsigned>(std::size(g_measured)), 1, LCT_RGBA, 8);
		std::vector<uint8_t> out;
		Rml::Vector2i size;
		const bool ok = !png.empty() && decodeTexture(png, out, size);
		size_t wrong = 0, oldRuleWrong = 0;
		for (size_t i = 0; ok && i < std::size(g_measured); ++i)
		{
			const auto& p = g_measured[i];
			wrong += out[i * 4] != p.original || out[i * 4 + 1] != p.original || out[i * 4 + 2] != p.original || out[i * 4 + 3] != p.a;
			oldRuleWrong += static_cast<uint8_t>((p.c * p.a + 0x7f) >> 8) != p.original;
		}
		check(ok && wrong == 0, "measured: every pixel equals the original's byte for its (colour, alpha)");
		check(oldRuleWrong == std::size(g_measured), "measured control: (c * a + 0x7f) >> 8 misses every measured pair");
	}

	void testRgba16HighByte()
	{
		const unsigned w = 4, h = 2;
		std::vector<uint8_t> raw16;	// big endian, as PNG stores it
		std::vector<uint8_t> straight;
		for (unsigned i = 0; i < w * h; ++i)
		{
			const uint8_t hi[4] = {static_cast<uint8_t>(i * 30), static_cast<uint8_t>(200 - i * 20), 77, static_cast<uint8_t>(i * 36)};
			for (const auto v : hi)
			{
				raw16.push_back(v);
				raw16.push_back(0xff);	// a low byte a scaling decoder would round up
			}
			straight.insert(straight.end(), std::begin(hi), std::end(hi));
		}
		const auto png = encode(raw16, w, h, LCT_RGBA, 16);
		std::vector<uint8_t> out;
		Rml::Vector2i size;
		check(!png.empty() && decodeTexture(png, out, size), "RGBA16: decodes");
		check(countDifferent(out, expectedFromStraight(straight)) == 0, "RGBA16: keeps the high byte of each channel");
	}

	void testGreyAlphaAndOpaque()
	{
		const unsigned w = 3, h = 1;
		const std::vector<uint8_t> ga = {10, 0, 128, 128, 250, 255};
		std::vector<uint8_t> straight;
		for (size_t i = 0; i < ga.size(); i += 2)
			straight.insert(straight.end(), {ga[i], ga[i], ga[i], ga[i + 1]});
		std::vector<uint8_t> out;
		Rml::Vector2i size;
		check(decodeTexture(encode(ga, w, h, LCT_GREY_ALPHA, 8), out, size) && countDifferent(out, expectedFromStraight(straight)) == 0,
		      "grey+alpha: expanded to RGBA and premultiplied");

		const std::vector<uint8_t> rgb = {1, 2, 3, 200, 100, 50, 255, 255, 255};
		std::vector<uint8_t> opaque;
		for (size_t i = 0; i < rgb.size(); i += 3)
			opaque.insert(opaque.end(), {rgb[i], rgb[i + 1], rgb[i + 2], 255});
		check(decodeTexture(encode(rgb, w, h, LCT_RGB, 8), out, size) && countDifferent(out, opaque) == 0,
		      "RGB8: four bytes per pixel, alpha 255");
	}

	// Encodes with optional colour-space chunks, an Adam7 pass order or an RGB colour key.
	std::vector<uint8_t> encodeWith(const std::vector<uint8_t>& _raw, const unsigned _w, const unsigned _h, const LodePNGColorType _type, const bool _chunks, const bool _interlace, const bool _colourKey)
	{
		lodepng::State state;
		state.info_raw.colortype = _type;
		state.info_raw.bitdepth = 8;
		state.info_png.color.colortype = _type;
		state.info_png.color.bitdepth = 8;
		state.encoder.auto_convert = 0;
		state.info_png.interlace_method = _interlace ? 1 : 0;
		if (_chunks)
		{
			state.info_png.gama_defined = 1;
			state.info_png.gama_gamma = 45455;
			state.info_png.chrm_defined = 1;
			state.info_png.chrm_white_x = 31270; state.info_png.chrm_white_y = 32900;
			state.info_png.chrm_red_x = 64000; state.info_png.chrm_red_y = 33000;
			state.info_png.chrm_green_x = 30000; state.info_png.chrm_green_y = 60000;
			state.info_png.chrm_blue_x = 15000; state.info_png.chrm_blue_y = 6000;
			state.info_png.srgb_defined = 1;
			state.info_png.srgb_intent = 0;
		}
		if (_colourKey)
		{
			state.info_png.color.key_defined = 1;
			state.info_png.color.key_r = 1; state.info_png.color.key_g = 254; state.info_png.color.key_b = 0;
		}
		std::vector<uint8_t> png;
		if (lodepng::encode(png, _raw, _w, _h, state) != 0)
			return {};
		return png;
	}

	// The decoder's texture bytes equal a plain LodePNG decode (its own inflate, no hooks) with the stated rule applied.
	void checkAgainstReference(const std::vector<uint8_t>& _png, const std::string& _what)
	{
		std::vector<uint8_t> out, straight;
		Rml::Vector2i dims;
		unsigned w = 0, h = 0;
		const bool ok = !_png.empty() && juceRmlUi::pulpImage::decodePremultiplied(reinterpret_cast<const char*>(_png.data()), static_cast<uint32_t>(_png.size()), out, dims) &&
		                lodepng::decode(straight, w, h, _png.data(), _png.size(), LCT_RGBA, 8) == 0;
		check(ok && dims == Rml::Vector2i(static_cast<int>(w), static_cast<int>(h)) && countDifferent(out, expectedFromStraight(straight)) == 0, _what + ": bytes equal the LodePNG reference with the stated rule");
	}

	void testVariants()
	{
		// every alpha and colour edge, and a gradient so a colour conversion would show
		std::vector<uint8_t> rgba;
		const unsigned w = 37, h = 29;
		for (unsigned y = 0; y < h; ++y)
			for (unsigned x = 0; x < w; ++x)
				rgba.insert(rgba.end(), {static_cast<uint8_t>(x * 7), static_cast<uint8_t>(y * 8), static_cast<uint8_t>((x * y) & 255), static_cast<uint8_t>((x + y * 5) % 256)});
		std::vector<uint8_t> rgb;
		for (size_t i = 0; i < rgba.size(); i += 4)
			rgb.insert(rgb.end(), {rgba[i], rgba[i + 1], rgba[i + 2]});

		checkAgainstReference(encodeWith(rgba, w, h, LCT_RGBA, false, false, false), "RGBA8 gradient");
		checkAgainstReference(encodeWith(rgba, w, h, LCT_RGBA, true, false, false), "RGBA8 with gAMA, cHRM and sRGB chunks (no gamma correction)");
		checkAgainstReference(encodeWith(rgba, w, h, LCT_RGBA, false, true, false), "RGBA8 Adam7 interlaced");
		checkAgainstReference(encodeWith(rgb, w, h, LCT_RGB, false, false, false), "RGB8");
		checkAgainstReference(encodeWith(rgb, w, h, LCT_RGB, true, false, false), "RGB8 with colour-space chunks");
		checkAgainstReference(encodeWith(rgb, w, h, LCT_RGB, false, false, true), "RGB8 with a tRNS colour key");
		{
			// the key colour (1, 254, 0) must be transparent through the fallback, which proves the control above exercises it
			std::vector<uint8_t> keyed = rgb;
			keyed[0] = 1; keyed[1] = 254; keyed[2] = 0;
			const auto png = encodeWith(keyed, w, h, LCT_RGB, false, false, true);
			std::vector<uint8_t> out; Rml::Vector2i d;
			check(!png.empty() && juceRmlUi::pulpImage::decodePremultiplied(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size()), out, d) && out[3] == 0 && out[0] == 0,
			      "RGB8 colour key: the keyed pixel is transparent (fallback path)");
		}
		std::vector<uint8_t> grey;
		for (unsigned i = 0; i < w * h; ++i)
			grey.push_back(static_cast<uint8_t>(i * 3));
		checkAgainstReference(encode(grey, w, h, LCT_GREY, 8), "grey8");
		std::vector<uint8_t> rgba16;
		for (size_t i = 0; i < rgba.size(); ++i) { rgba16.push_back(rgba[i]); rgba16.push_back(static_cast<uint8_t>(rgba[i] ^ 0x5a)); }
		checkAgainstReference(encode(rgba16, w, h, LCT_RGBA, 16), "RGBA16");

		auto truncated = encodeWith(rgba, w, h, LCT_RGBA, false, false, false);
		truncated.resize(truncated.size() / 2);
		std::vector<uint8_t> out; Rml::Vector2i d;
		check(!juceRmlUi::pulpImage::decodePremultiplied(reinterpret_cast<const char*>(truncated.data()), static_cast<uint32_t>(truncated.size()), out, d), "truncated PNG: refused");
		{
			// a flipped byte inside IDAT breaks its CRC: refused on both paths
			auto bad = encodeWith(rgba, w, h, LCT_RGBA, false, false, false);
			bad[bad.size() / 2] ^= 0x40;
			check(!juceRmlUi::pulpImage::decodePremultiplied(reinterpret_cast<const char*>(bad.data()), static_cast<uint32_t>(bad.size()), out, d), "corrupted IDAT: refused");
		}
		const char garbage[] = "not a png at all, not a png at all, not";
		check(!juceRmlUi::pulpImage::decodePremultiplied(garbage, sizeof(garbage), out, d), "garbage: refused");
	}

	// decode() answers from the PNG header and fills the pixels in the background; toBuffer() waits for them.
	void testDeferredDecode()
	{
		const unsigned w = 53, h = 41;
		std::vector<uint8_t> rgba;
		for (unsigned i = 0; i < w * h; ++i)
			rgba.insert(rgba.end(), {static_cast<uint8_t>(i), static_cast<uint8_t>(i >> 2), static_cast<uint8_t>(255 - i), static_cast<uint8_t>(i * 3)});
		const auto png = encodeWith(rgba, w, h, LCT_RGBA, false, false, false);
		const auto expected = expectedFromStraight(rgba);

		// many decodes in flight at once, collected out of order
		std::vector<std::shared_ptr<juceRmlUi::DecodedImage>> images;
		for (int i = 0; i < 64; ++i)
			images.push_back(juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size())));
		size_t wrong = 0, wrongSize = 0;
		for (int i = 63; i >= 0; --i)
		{
			std::vector<uint8_t> out;
			wrongSize += !images[i] || images[i]->getSize() != Rml::Vector2i(static_cast<int>(w), static_cast<int>(h));
			wrong += !images[i] || !images[i]->toBuffer(core(), out, images[i]->getSize()) || countDifferent(out, expected) != 0;
		}
		check(wrongSize == 0, "deferred: every image reports its size from the header");
		check(wrong == 0, "deferred: 64 decodes in flight all give the reference bytes");

		// a second toBuffer() of the same image gives the same bytes
		{
			std::vector<uint8_t> a, b;
			check(images[0]->toBuffer(core(), a, images[0]->getSize()) && images[0]->toBuffer(core(), b, images[0]->getSize()) && a == b && countDifferent(a, expected) == 0, "deferred: toBuffer twice gives the same bytes");
		}

		// dropped without ever reading the pixels: the destructor waits for its decode, so nothing runs afterwards
		for (int i = 0; i < 64; ++i)
			(void)juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size()));
		check(true, "deferred: images dropped before their decode finished");

		// a PNG whose header reads but whose data is cut short keeps the declared size and is drawn as the placeholder colour
		auto cut = png;
		cut.resize(cut.size() / 2);
		auto bad = juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(cut.data()), static_cast<uint32_t>(cut.size()));
		std::vector<uint8_t> out;
		bool placeholder = bad && bad->getSize() == Rml::Vector2i(static_cast<int>(w), static_cast<int>(h)) && bad->toBuffer(core(), out, bad->getSize()) && out.size() == size_t(w) * h * 4;
		for (size_t i = 0; placeholder && i < out.size(); i += 4)
			placeholder = out[i] == 0xff && out[i + 1] == 0x00 && out[i + 2] == 0xff && out[i + 3] == 0xff;
		check(placeholder, "deferred: a truncated PNG is drawn as the placeholder colour at the declared size");
		check(countDifferent(out, expected) > 0, "deferred control: the placeholder is not the image's pixels");
	}

	// The premultiply is a multiply and shift; it must equal round(c * a / 255) for every colour and alpha.
	void testPremultiplyRule()
	{
		std::vector<uint8_t> pixels;
		for (unsigned c = 0; c < 256; ++c)
			for (unsigned a = 0; a < 256; ++a)
				pixels.insert(pixels.end(), {static_cast<uint8_t>(c), static_cast<uint8_t>(c), static_cast<uint8_t>(c), static_cast<uint8_t>(a)});
		const auto expected = expectedFromStraight(pixels);
		auto got = pixels;
		juceRmlUi::pulpImage::premultiply(got);
		check(countDifferent(got, expected) == 0, "premultiply: equals (c * a + 127) / 255 for all 65536 (colour, alpha) pairs");
		check(countDifferent(pixels, expected) > 0, "premultiply control: the straight pixels differ from the expected ones");
	}

#if defined(__APPLE__)
	size_t liveHeapBytes()
	{
		juceRmlUi::pulpImage::waitForPendingDecodes();	// queued decodes of dropped images still hold their PNG bytes until a worker skips them
		malloc_zone_pressure_relief(nullptr, 0);
		malloc_statistics_t stats{};
		malloc_zone_statistics(nullptr, &stats);
		return stats.size_in_use;
	}

	// Decoding, reading and dropping images over and over leaves no memory behind, whether the pixels were read or not.
	void testNoGrowth()
	{
		const unsigned w = 400, h = 300;
		std::vector<uint8_t> rgba;
		for (unsigned i = 0; i < w * h; ++i)
			rgba.insert(rgba.end(), {static_cast<uint8_t>(i), static_cast<uint8_t>(i >> 3), static_cast<uint8_t>(i >> 5), static_cast<uint8_t>(i >> 1)});
		const auto png = encodeWith(rgba, w, h, LCT_RGBA, false, false, false);
		auto round = [&](const bool _read) {
			std::vector<std::shared_ptr<juceRmlUi::DecodedImage>> images;
			for (int i = 0; i < 24; ++i)
				images.push_back(juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size())));
			if (_read)
				for (auto& im : images)
				{
					std::vector<uint8_t> out;
					im->toBuffer(core(), out, im->getSize());
				}
		};
		for (const bool read : {true, false})
		{
			round(read);	// warm-up: allocator caches and one-time framework state
			const size_t before = liveHeapBytes();
			for (int r = 0; r < 12; ++r)
				round(read);
			const double grownMb = (static_cast<double>(liveHeapBytes()) - static_cast<double>(before)) / 1048576.0;
			std::printf("  heap growth over 12 rounds of 24 images (%s): %.2f MB\n", read ? "read" : "dropped unread", grownMb);
			check(grownMb < 1.0, std::string("no growth: 288 decoded images, ") + (read ? "read" : "dropped unread") + ", then freed");
		}
	}
#endif

	double nowMs()
	{
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	std::vector<uint8_t> bigPng(const unsigned _w, const unsigned _h)
	{
		std::vector<uint8_t> rgba(size_t(_w) * _h * 4);
		uint32_t x = 12345;
		for (size_t i = 0; i < rgba.size(); i += 4)
		{
			x = x * 1664525u + 1013904223u;
			rgba[i] = static_cast<uint8_t>((i >> 10) + (x >> 29));
			rgba[i + 1] = static_cast<uint8_t>((i >> 12) + (x >> 28));
			rgba[i + 2] = static_cast<uint8_t>(x >> 27);
			rgba[i + 3] = static_cast<uint8_t>(200 + (x >> 30));
		}
		return encodeWith(rgba, _w, _h, LCT_RGBA, false, false, false);
	}

	// Closing an editor must not wait for skin decodes: an image dropped while its decode runs returns at once, and a frame's wait
	// for decodes ends when its component starts to close.
	void testCloseDoesNotWaitForDecodes()
	{
		const auto png = bigPng(3200, 2400);
		std::vector<uint8_t> out; Rml::Vector2i dims;
		const double t0 = nowMs();
		const bool ok = juceRmlUi::pulpImage::decodePremultiplied(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size()), out, dims);
		const double decodeMs = nowMs() - t0;
		std::printf("  one large decode takes %.1f ms\n", decodeMs);
		check(ok && decodeMs > 30.0, "close: the test image takes long enough to decode to show a wait");

		{
			// dropped while the worker is inside the decode
			auto image = juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size()));
			std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(decodeMs / 4)));
			const double t = nowMs();
			image.reset();
			const double dropMs = nowMs() - t;
			std::printf("  dropped mid-decode in %.2f ms\n", dropMs);
			check(dropMs < decodeMs / 4, "close: an image dropped while its decode runs does not wait for it");
			juceRmlUi::pulpImage::waitForPendingDecodes();
		}
#ifdef __APPLE__
		// the background decode is Apple's worker; elsewhere the decode runs in the constructor and nothing is pending
		{
			// control: reading the pixels does wait for the decode, so the timing above is measuring the wait
			auto image = juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size()));
			std::vector<uint8_t> px;
			const double t = nowMs();
			image->toBuffer(core(), px, image->getSize());
			const double readMs = nowMs() - t;
			check(readMs > decodeMs / 3, "close control: reading the pixels of a decoding image waits for it");
		}
#endif
#ifdef __APPLE__
		{
			// many decodes in flight; the frame's wait ends when the abort flag is set
			std::vector<std::shared_ptr<juceRmlUi::DecodedImage>> images;
			for (int i = 0; i < 24; ++i)
				images.push_back(juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size())));
			// The behaviour is that the wait returns false, which it does only with decodes still pending, because the abort
			// condition held; a wall-clock bound on top would measure the host's load as much as the wait. The flag is raised
			// once the wait has been entered and has polled the condition, so the order of events is checked rather than a time:
			// the wait must not return before the flag, and it must return false.
			std::atomic<bool> abort{false};
			std::atomic<int> polls{0};
			std::atomic<bool> returnedBeforeFlag{false};
			std::thread setter([&]
			{
				const double start = nowMs();
				while (polls.load() < 3 && nowMs() - start < 10000.0)
					std::this_thread::yield();
				abort = true;
			});
			const double t = nowMs();
			const bool completed = juceRmlUi::pulpImage::waitForPendingDecodes([&]
			{
				polls++;
				return abort.load();
			});
			if (!abort.load())
				returnedBeforeFlag = true;
			const double waitMs = nowMs() - t;
			setter.join();
			std::printf("  frame wait ended after %.1f ms (completed=%d, polls=%d)\n", waitMs, completed ? 1 : 0, polls.load());
			check(!completed, "close: the wait for pending decodes ends, unfinished, once the abort condition holds");
			check(!returnedBeforeFlag.load() && polls.load() >= 3, "close: the wait polled the condition and returned only after it was raised");
			images.clear();
			check(juceRmlUi::pulpImage::waitForPendingDecodes(), "close: the unflagged wait still waits for every decode");
			std::atomic<bool> never{false};
			check(juceRmlUi::pulpImage::waitForPendingDecodes([&] { return never.load(); }), "close: a flag that is never set waits to completion");
		}
#endif
	}


#if defined(__APPLE__)
	// The proxy keeps a copy of each texture's creating function so a texture can be made again in another renderer. That
	// copy must not hold the decoded pixels: once the texture is made, nothing but the GPU copy may stay.
	class OnePngProvider final : public juceRmlUi::DataProvider
	{
	public:
		explicit OnePngProvider(std::vector<uint8_t> _png) : m_png(std::move(_png)) {}
		const char* getResourceByFilename(const std::string&, uint32_t& _size) override
		{
			_size = static_cast<uint32_t>(m_png.size());
			return reinterpret_cast<const char*>(m_png.data());
		}
		std::vector<std::string> getAllFilenames() override { return {"x.png"}; }
	private:
		std::vector<uint8_t> m_png;
	};

	class CountingRenderer final : public Rml::RenderInterface
	{
	public:
		CountingRenderer() : Rml::RenderInterface(core()) {}
		Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>, Rml::Span<const int>) override { return 1; }
		void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override {}
		void ReleaseGeometry(Rml::CompiledGeometryHandle) override {}
		Rml::TextureHandle LoadTexture(Rml::Vector2i&, const Rml::String&) override { return 0; }
		Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> _data, Rml::Vector2i _dims) override
		{
			++generated;
			dims = _dims;
			hash = 1469598103934665603ull;
			for (const auto b : _data)
				hash = (hash ^ b) * 1099511628211ull;
			return ++next;
		}
		void ReleaseTexture(Rml::TextureHandle) override {}
		void EnableScissorRegion(bool) override {}
		void SetScissorRegion(Rml::Rectanglei) override {}
		int generated = 0;
		uint64_t hash = 0;
		Rml::Vector2i dims;
		Rml::TextureHandle next = 0;
	};

	void testTextureKeepsNoDecodedPixels()
	{
		const auto png = bigPng(3200, 2400);	// 30.7 MB decoded
		OnePngProvider provider(png);
		CountingRenderer renderer;
		juceRmlUi::RendererProxy proxy(core(), provider);
		proxy.setRenderer(&renderer, {});

		const size_t before = liveHeapBytes();
		Rml::Vector2i dims;
		const auto handle = proxy.LoadTexture(dims, "x.png");
		check(handle != 0 && dims.x == 3200 && dims.y == 2400, "texture: the proxy loads the image");
		juceRmlUi::pulpImage::waitForPendingDecodes();
		const size_t decoded = liveHeapBytes() - before;
		check(decoded > 28u * 1024 * 1024, "texture control: the decoded pixels are on the heap before the texture is made");
		proxy.finishFrame();
		proxy.executeRenderFunctions();
		check(renderer.generated == 1, "texture: the texture is made from the decoded image");
		const double keptMb = (static_cast<double>(liveHeapBytes()) - static_cast<double>(before)) / 1048576.0;
		std::printf("  decoded %.1f MB, kept after the texture is made %.1f MB\n", static_cast<double>(decoded) / 1048576.0, keptMb);
		check(keptMb < 3.0, "texture: no decoded pixels stay once the texture is made");

		// the texture is still restorable in another renderer: the file is decoded again
		CountingRenderer second;
		proxy.setRenderer(&second, {});
		proxy.finishFrame();
		proxy.executeRenderFunctions();
		check(second.generated == 1, "texture: a texture is made again in another renderer");
		check(second.hash == renderer.hash && second.dims == renderer.dims && renderer.hash != 0, "texture: the second renderer's texture is byte for byte the first's");
		// and a third, after the second: the restore function keeps working
		CountingRenderer third;
		proxy.setRenderer(&third, {});
		proxy.finishFrame();
		proxy.executeRenderFunctions();
		check(third.generated == 1 && third.hash == renderer.hash, "texture: a third renderer gets the same bytes again");
		juceRmlUi::pulpImage::waitForPendingDecodes();
	}
#endif

	// The resample as it ran on the render thread, one core, row after row: the bytes the background and banded resample
	// must reproduce exactly.
#pragma float_control(precise, on, push)
	std::vector<uint8_t> resampleOneCore(const std::vector<uint8_t>& _rgba, const Rml::Vector2i _from, const Rml::Vector2i _to)
	{
		std::vector<uint8_t> out(static_cast<size_t>(_to.x) * _to.y * 4);
		const float sx = static_cast<float>(_from.x) / static_cast<float>(_to.x);
		const float sy = static_cast<float>(_from.y) / static_cast<float>(_to.y);
		for (int y = 0; y < _to.y; ++y)
		{
			const float fy = std::max(0.0f, (static_cast<float>(y) + 0.5f) * sy - 0.5f);
			const int y0 = std::min(static_cast<int>(fy), _from.y - 1);
			const int y1 = std::min(y0 + 1, _from.y - 1);
			const float ty = fy - static_cast<float>(y0);
			for (int x = 0; x < _to.x; ++x)
			{
				const float fx = std::max(0.0f, (static_cast<float>(x) + 0.5f) * sx - 0.5f);
				const int x0 = std::min(static_cast<int>(fx), _from.x - 1);
				const int x1 = std::min(x0 + 1, _from.x - 1);
				const float tx = fx - static_cast<float>(x0);
				for (int c = 0; c < 4; ++c)
				{
					auto at = [&](const int _x, const int _y) { return static_cast<float>(_rgba[(static_cast<size_t>(_y) * _from.x + _x) * 4 + c]); };
					const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * tx;
					const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * tx;
					out[(static_cast<size_t>(y) * _to.x + x) * 4 + c] = static_cast<uint8_t>(std::lround(top + (bottom - top) * ty));
				}
			}
		}
		return out;
	}
#pragma float_control(pop)

	std::vector<uint8_t> noise(const Rml::Vector2i _size, uint32_t _seed)
	{
		std::vector<uint8_t> v(static_cast<size_t>(_size.x) * _size.y * 4);
		for (auto& b : v)
		{
			_seed = _seed * 1664525u + 1013904223u;
			b = static_cast<uint8_t>(_seed >> 24);
		}
		return v;
	}

	// An image larger than the renderer's limit: its texture bytes are made in the background and equal, byte for byte,
	// those the render thread made before (one core, at upload).
	void testBackgroundResample()
	{
		struct Case { Rml::Vector2i from, to; const char* what; };
		const Case cases[] = {
			{{5404, 2264}, {4096, 2264}, "Jade's editor background, 5404x2264 to the 4096 limit"},
			{{128, 11520}, {128, 4096}, "a knob strip, 128x11520 to the limit"},
			{{97, 1031}, {61, 129}, "odd sizes, both sides down"},
			{{7, 3}, {19, 11}, "up"},
			{{300, 1}, {64, 1}, "one row"},
		};
		for (const auto& c : cases)
		{
			const auto src = noise(c.from, static_cast<uint32_t>(c.from.x * 31 + c.from.y));
			const auto banded = juceRmlUi::pulpImage::resample(src, c.from, c.to);
			const auto oneCore = resampleOneCore(src, c.from, c.to);
			check(!banded.empty() && banded == oneCore, std::string("resample bands: equal to the one-core resample, ") + c.what + " (" +
				std::to_string(countDifferent(banded, oneCore)) + " bytes differ)");
		}

		// a PNG larger than a (test) limit, decoded, read at the limit: the background path, the same bytes
		const unsigned w = 211, h = 67;
		const auto straight = noise({static_cast<int>(w), static_cast<int>(h)}, 7);
		const auto png = encodeWith(straight, w, h, LCT_RGBA, false, false, false);
		const auto premultiplied = expectedFromStraight(straight);
		const Rml::Vector2i full(static_cast<int>(w), static_cast<int>(h)), limited(128, 67);
		const auto expected = resampleOneCore(premultiplied, full, limited);

		juceRmlUi::pulpImage::setTextureLimit(128);
		check(juceRmlUi::pulpImage::textureSizeUnderLimit(full) == limited && juceRmlUi::pulpImage::textureSizeUnderLimit({100, 50}) == Rml::Vector2i(100, 50),
			"texture limit: a side over it is clamped, a smaller image keeps its size");
		const auto before = juceRmlUi::pulpImage::backgroundResamples();
		auto image = juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size()));
		std::vector<uint8_t> atLimit, atFull, other;
		check(image && image->toBuffer(core(), atLimit, limited) && juceRmlUi::pulpImage::backgroundResamples() == before + 1,
			"background resample: an image over the limit is resampled by its decode, not at upload");
		check(atLimit == expected, "background resample: its bytes equal the render-thread resample's (" + std::to_string(countDifferent(atLimit, expected)) + " differ)");
		check(image->toBuffer(core(), atFull, full) && atFull == premultiplied, "background resample: the full size is still there for a renderer that takes it");
		check(image->toBuffer(core(), other, {50, 20}) && other == resampleOneCore(premultiplied, full, {50, 20}),
			"background resample: another size is resampled when asked for, the same way");

		// control: with no limit known, nothing is resampled in the background, and the upload makes the same bytes
		juceRmlUi::pulpImage::setTextureLimit(0);
		const auto before0 = juceRmlUi::pulpImage::backgroundResamples();
		auto image0 = juceRmlUi::imageDecoder::decode(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size()));
		std::vector<uint8_t> atLimit0;
		check(image0 && image0->toBuffer(core(), atLimit0, limited) && juceRmlUi::pulpImage::backgroundResamples() == before0 && atLimit0 == expected,
			"background resample control: no limit, no background resample, the same bytes at upload");
	}

	void testPlaceholderAndResample()
	{
		auto p = juceRmlUi::imageDecoder::createPlaceholder();
		check(p && p->getSize() == Rml::Vector2i(64, 64), "placeholder: 64x64, as upstream");
		const char garbage[] = "not a png";
		check(!juceRmlUi::imageDecoder::decode(garbage, sizeof(garbage)), "garbage: decode returns null");

		std::vector<uint8_t> out;
		check(p->toBuffer(core(), out, {128, 32}) && out.size() == 128u * 32u * 4u, "resample: buffer has the requested size");
	}

	void testCorpus(const std::vector<std::string>& _dirs)
	{
		size_t files = 0, failed = 0, violations = 0, partial = 0, straightWouldDiffer = 0;
		for (const auto& dir : _dirs)
		{
			std::error_code ec;
			for (std::filesystem::recursive_directory_iterator it(dir, ec), end; it != end; it.increment(ec))
			{
				if (ec || !it->is_regular_file() || it->path().extension() != ".png")
					continue;
				std::ifstream f(it->path(), std::ios::binary);
				const std::vector<uint8_t> png((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
				++files;
				std::vector<uint8_t> out, straight;
				Rml::Vector2i size, dims;
				unsigned rw = 0, rh = 0;	// the reference is a plain LodePNG decode: its own inflate, no hooks
				if (!decodeTexture(png, out, size) || lodepng::decode(straight, rw, rh, png.data(), png.size(), LCT_RGBA, 8) != 0)
				{
					++failed;
					std::printf("  cannot decode %s\n", it->path().string().c_str());
					continue;
				}
				const auto expected = expectedFromStraight(straight);
				violations += countDifferent(out, expected) != 0;
				straightWouldDiffer += countDifferent(straight, expected) != 0;
				for (size_t i = 3; i < straight.size(); i += 4)
					partial += straight[i] != 0 && straight[i] != 255;
			}
		}
		std::printf("corpus: %zu PNG files, %zu with partially transparent pixels in total %zu\n", files, straightWouldDiffer, partial);
		check(files > 0, "corpus: found PNG files");
		check(failed == 0, "corpus: every PNG decodes");
		check(violations == 0, "corpus: every texture equals the original's premultiplied pixels");
		check(straightWouldDiffer > 0, "corpus control: a straight-alpha decoder would differ on at least one file");
	}
}

int main(const int _argc, char** _argv)
{
	testRgba8AlphaEdges();
	testMeasuredPairs();
	testRgba16HighByte();
	testGreyAlphaAndOpaque();
	testVariants();
	testPremultiplyRule();
	testDeferredDecode();
	testCloseDoesNotWaitForDecodes();
#if defined(__APPLE__)
	testTextureKeepsNoDecodedPixels();
#endif
#if defined(__APPLE__)
	testNoGrowth();
#endif
	testPlaceholderAndResample();
	testBackgroundResample();

	std::vector<std::string> dirs;
	for (int i = 1; i < _argc; ++i)
		dirs.emplace_back(_argv[i]);
	if (!dirs.empty())
		testCorpus(dirs);

	std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
