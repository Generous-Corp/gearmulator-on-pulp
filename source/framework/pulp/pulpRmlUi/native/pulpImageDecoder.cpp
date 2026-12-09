// Pulp counterpart of juceRmlUi/rmlImageDecoderJuce.cpp.
//
// Decodes skin images with LodePNG (zlib licence, from the RmlUi submodule) to the
// bytes the original hands its renderer: an 8-bit straight-alpha RGBA decode
// (16-bit channels keep their high byte, palette, grey and tRNS are expanded, no
// gamma correction), then per channel c' = round(c * a / 255), i.e.
// (c * a + 127) / 255, which gives 0 at a == 0 and c at a == 255.
//
// The rounding is measured, not transcribed: the original's uploaded skin textures
// (22 textures, 20,004 distinct (colour, alpha) pairs, recorded from the installed
// NodalRed2x by a texture probe) equal this rule byte for byte.
//
// On Apple platforms LodePNG inflates through the system's zlib, which is about a third
// faster than its own inflate and gives the same bytes; the premultiply runs as a plain
// multiply and shift that the compiler vectorises. Decoding the pixels happens on a worker
// while the document loads (see PulpImage), since layout needs only an image's size.

#include "juceRmlUi/rmlImageDecoder.h"

#include "pulpImageDecoder.h"

#include "lodepng.h"

#include "RmlUi/Core/Log.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <cstring>
#include <condition_variable>
#include <memory>
#include <mutex>

#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#include <zlib.h>
#endif

namespace juceRmlUi
{
	namespace
	{
		std::atomic<uint64_t> g_backgroundResamples{0};

		// GM_PULP_TRACE_FRAMES=1: one line per resample, where it ran and how long it took (measurements)
		std::vector<uint8_t> tracedResample(const char* _where, const std::vector<uint8_t>& _rgba, const Rml::Vector2i _from, const Rml::Vector2i _to)
		{
			static const bool trace = std::getenv("GM_PULP_TRACE_FRAMES") != nullptr;
			if (!trace)
				return pulpImage::resample(_rgba, _from, _to);
			auto ms = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
			const double start = ms();
			auto out = pulpImage::resample(_rgba, _from, _to);
			const double end = ms();
			std::fprintf(stderr, "GM_RESAMPLE wall_ms=%.2f where=%s from=%dx%d to=%dx%d ms=%.2f\n", end, _where, _from.x, _from.y, _to.x, _to.y, end - start);
			return out;
		}

		std::vector<uint8_t> placeholderRgba(const Rml::Vector2i _size)
		{
			std::vector<uint8_t> rgba(static_cast<size_t>(_size.x) * _size.y * 4);
			for (size_t i = 0; i < rgba.size(); i += 4)
			{
				rgba[i + 0] = 0xff;
				rgba[i + 1] = 0x00;
				rgba[i + 2] = 0xff;
				rgba[i + 3] = 0xff;
			}
			return rgba;
		}

		// Decode blocks queued or running anywhere in this library. The library's static destructor waits for them, so an
		// unload cannot run while a worker is still in this code.
		struct DecodeGate
		{
			std::mutex mutex;
			std::condition_variable idle;
			size_t pending = 0;
		};

		DecodeGate& decodeGate()
		{
			static DecodeGate& gate = *new DecodeGate;
			return gate;
		}

		struct DecodeGateDrain
		{
			~DecodeGateDrain()
			{
				auto& gate = decodeGate();
				std::unique_lock lock(gate.mutex);
				gate.idle.wait(lock, [&] { return gate.pending == 0; });
			}
		} g_decodeGateDrain;

		// The decoded pixels of one image, filled by a worker while the document goes on loading. Layout needs only the size, which
		// the PNG header gives; the pixels are needed when the renderer uploads the texture.
		struct DecodeJob
		{
			enum class State { queued, running, done };

			std::mutex mutex;
			std::condition_variable changed;
			State state = State::queued;
			bool cancelled = false;
			bool failed = false;
			std::vector<uint8_t> png;
			std::vector<uint8_t> rgba;
			Rml::Vector2i size;
			// the texture bytes at the renderer's limit, for an image larger than it (empty otherwise)
			Rml::Vector2i preparedSize;
			std::vector<uint8_t> prepared;

			void run()
			{
				{
					std::lock_guard lock(mutex);
					if (cancelled)
					{
						std::vector<uint8_t>().swap(png);
						state = State::done;
						changed.notify_all();
						return;
					}
					state = State::running;
				}
				std::vector<uint8_t> decoded;
				Rml::Vector2i dims;
				const bool ok = pulpImage::decodePremultiplied(reinterpret_cast<const char*>(png.data()), static_cast<uint32_t>(png.size()), decoded, dims) && dims == size;
				std::vector<uint8_t>().swap(png);
				// larger than the renderer takes: resampled here, off the render thread, to the size it will ask for
				std::vector<uint8_t> resampled;
				const auto target = pulpImage::textureSizeUnderLimit(size);
				if (ok && target != size)
					resampled = tracedResample("background", decoded, size, target);
				std::lock_guard lock(mutex);
				if (!resampled.empty())
				{
					++g_backgroundResamples;
					preparedSize = target;
					prepared = std::move(resampled);
				}
				rgba = ok ? std::move(decoded) : placeholderRgba(size);
				failed = !ok;
				state = State::done;
				changed.notify_all();
			}

			const std::vector<uint8_t>& wait()
			{
				std::unique_lock lock(mutex);
				changed.wait(lock, [this] { return state == State::done; });
				return rgba;
			}

			// The image is going away: a decode not yet started is skipped. One under way is not waited for: it finishes into
			// this job, which the worker's block keeps alive, and the library's static destructor waits for the worker.
			void cancel()
			{
				std::lock_guard lock(mutex);
				cancelled = true;
			}
		};

		class PulpImage final : public DecodedImage
		{
		public:
			PulpImage(std::vector<uint8_t> _rgba, const Rml::Vector2i _size) : m_size(_size), m_job(std::make_shared<DecodeJob>())
			{
				m_job->rgba = std::move(_rgba);
				m_job->state = DecodeJob::State::done;
			}

			// The pixels are decoded in the background; a PNG that then fails to decode is drawn as the placeholder colour.
			PulpImage(std::vector<uint8_t> _png, const Rml::Vector2i _size, const bool) : m_size(_size), m_job(std::make_shared<DecodeJob>())
			{
				m_job->png = std::move(_png);
				m_job->size = _size;
#if defined(__APPLE__)
				__block auto job = m_job;
				{
					auto& gate = decodeGate();
					std::lock_guard lock(gate.mutex);
					++gate.pending;
				}
				dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
					job->run();
					job.reset();
					auto& gate = decodeGate();
					std::lock_guard lock(gate.mutex);
					--gate.pending;
					gate.idle.notify_all();
				});
#else
				m_job->run();
#endif
			}

			// Closing the editor must not wait for pixels nobody will read: a decode not yet started is skipped.
			~PulpImage() override
			{
				m_job->cancel();
			}

			Rml::Vector2i getSize() const override
			{
				return m_size;
			}

			bool toBuffer(Rml::CoreInstance& _core, std::vector<uint8_t>& _buffer, const Rml::Vector2i _size) override
			{
				const auto& rgba = m_job->wait();
				if (m_job->failed)
					Rml::Log::Message(_core, Rml::Log::LT_ERROR, "Failed to decode image data, drawing the placeholder colour");
				if (_size == m_size)
				{
					_buffer = rgba;
					return true;
				}
				if (_size == m_job->preparedSize && !m_job->prepared.empty())
				{
					_buffer = m_job->prepared;
					return true;
				}
				_buffer = tracedResample("render", rgba, m_size, _size);
				return !_buffer.empty();
			}

		private:
			Rml::Vector2i m_size;
			std::shared_ptr<DecodeJob> m_job;
		};
	}

	namespace
	{
		struct PngHeader
		{
			uint32_t width = 0, height = 0;
			uint8_t bitDepth = 0, colorType = 0;
		};

		uint32_t readBe32(const uint8_t* _p)
		{
			return (uint32_t(_p[0]) << 24) | (uint32_t(_p[1]) << 16) | (uint32_t(_p[2]) << 8) | uint32_t(_p[3]);
		}

		// Reads IHDR and scans the chunks before the first IDAT. False for anything that is not a well-formed PNG start.
		bool readPngHeader(const uint8_t* _data, const size_t _size, PngHeader& _out)
		{
			static constexpr uint8_t signature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
			if (!_data || _size < 33 || std::memcmp(_data, signature, 8) != 0 || readBe32(_data + 8) != 13 || std::memcmp(_data + 12, "IHDR", 4) != 0)
				return false;
			_out.width = readBe32(_data + 16);
			_out.height = readBe32(_data + 20);
			_out.bitDepth = _data[24];
			_out.colorType = _data[25];
			size_t pos = 33;	// after IHDR and its CRC
			while (pos + 8 <= _size)
			{
				const uint32_t length = readBe32(_data + pos);
				const char* type = reinterpret_cast<const char*>(_data + pos + 4);
				if (std::memcmp(type, "IDAT", 4) == 0)
					break;
				if (length > _size || pos + 12 + size_t(length) > _size)
					return false;
				pos += 12 + size_t(length);
			}
			return _out.width > 0 && _out.height > 0;
		}

#if defined(__APPLE__)
		// LodePNG's zlib hook: inflate through the system library. The output buffer is malloc'd, as LodePNG frees it.
		unsigned inflateWithSystemZlib(unsigned char** _out, size_t* _outSize, const unsigned char* _in, const size_t _inSize, const LodePNGDecompressSettings* _settings)
		{
			z_stream stream{};
			if (inflateInit(&stream) != Z_OK)
				return 83;
			size_t capacity = _settings && _settings->custom_context ? *static_cast<const size_t*>(_settings->custom_context) : 0;
			capacity = std::max<size_t>(capacity, std::max<size_t>(_inSize * 4, 1 << 16));
			auto* buffer = static_cast<unsigned char*>(std::malloc(capacity));
			if (!buffer)
			{
				inflateEnd(&stream);
				return 83;
			}
			stream.next_in = const_cast<Bytef*>(_in);
			stream.avail_in = static_cast<uInt>(_inSize);
			int result = Z_OK;
			for (;;)
			{
				stream.next_out = buffer + stream.total_out;
				stream.avail_out = static_cast<uInt>(std::min<size_t>(capacity - stream.total_out, 0x7fffffffu));
				result = inflate(&stream, Z_NO_FLUSH);
				if (result == Z_STREAM_END)
					break;
				if ((result != Z_OK && result != Z_BUF_ERROR) || (result == Z_BUF_ERROR && stream.avail_out != 0))
				{
					std::free(buffer);
					inflateEnd(&stream);
					return 83;
				}
				if (stream.avail_out == 0)
				{
					capacity *= 2;
					auto* grown = static_cast<unsigned char*>(std::realloc(buffer, capacity));
					if (!grown)
					{
						std::free(buffer);
						inflateEnd(&stream);
						return 83;
					}
					buffer = grown;
				}
			}
			*_out = buffer;
			*_outSize = stream.total_out;
			inflateEnd(&stream);
			return 0;
		}
#endif
	}

	namespace pulpImage
	{
		void premultiply(std::vector<uint8_t>& _rgba)
		{
			// ((c * a + 128) * 257) >> 16 equals (c * a + 127) / 255 for every c and a in 0..255 (checked exhaustively by the
			// test), and has no branch, so the loop vectorises
			uint8_t* p = _rgba.data();
			const size_t pixels = _rgba.size() / 4;
			for (size_t i = 0; i < pixels; ++i)
			{
				const uint32_t a = p[i * 4 + 3];
				for (size_t c = 0; c < 3; ++c)
					p[i * 4 + c] = static_cast<uint8_t>(((p[i * 4 + c] * a + 128) * 257) >> 16);
			}
		}

		bool decodeStraight(const char* _data, const uint32_t _size, std::vector<uint8_t>& _rgba, Rml::Vector2i& _dims)
		{
			unsigned w = 0, h = 0;
			_rgba.clear();
			if (!_data || !_size)
				return false;
			lodepng::State state;
			state.info_raw.colortype = LCT_RGBA;
			state.info_raw.bitdepth = 8;
#if defined(__APPLE__)
			// inflated size of an 8-bit RGBA image, so the output buffer is allocated once
			PngHeader header;
			size_t expected = 0;
			if (readPngHeader(reinterpret_cast<const uint8_t*>(_data), _size, header))
				expected = (static_cast<size_t>(header.width) * 4 + 1) * header.height;
			state.decoder.zlibsettings.custom_zlib = inflateWithSystemZlib;
			state.decoder.zlibsettings.custom_context = &expected;
#endif
			if (lodepng::decode(_rgba, w, h, state, reinterpret_cast<const unsigned char*>(_data), _size) != 0)
				return false;
			_dims = {static_cast<int>(w), static_cast<int>(h)};
			return w > 0 && h > 0;
		}

		bool waitForPendingDecodes(const std::function<bool()>& _abort)
		{
			auto& gate = decodeGate();
			std::unique_lock lock(gate.mutex);
			if (!_abort)
			{
				gate.idle.wait(lock, [&] { return gate.pending == 0; });
				return true;
			}
			// the abort condition changes on another thread without this lock, so the wait looks at it every few milliseconds
			while (gate.pending != 0)
			{
				if (_abort())
					return false;
				gate.idle.wait_for(lock, std::chrono::milliseconds(2));
			}
			return true;
		}

		bool decodePremultiplied(const char* _data, const uint32_t _size, std::vector<uint8_t>& _rgba, Rml::Vector2i& _dims)
		{
			if (!decodeStraight(_data, _size, _rgba, _dims))
				return false;
			premultiply(_rgba);
			return true;
		}

		namespace
		{
			std::atomic<int> g_textureLimit{0};

			// one output row: the same arithmetic, in the same order, wherever and in whichever order the rows run. Precise
			// floating point (the build is -Ofast): the bytes do not depend on how the compiler inlines or vectorises this
			// row in one place or another.
#pragma float_control(precise, on, push)
			void resampleRow(const std::vector<uint8_t>& _rgba, const Rml::Vector2i _from, const Rml::Vector2i _to, const float _sx, const float _sy,
				const int y, uint8_t* const _out)
			{
				const float fy = std::max(0.0f, (static_cast<float>(y) + 0.5f) * _sy - 0.5f);
				const int y0 = std::min(static_cast<int>(fy), _from.y - 1);
				const int y1 = std::min(y0 + 1, _from.y - 1);
				const float ty = fy - static_cast<float>(y0);
				for (int x = 0; x < _to.x; ++x)
				{
					const float fx = std::max(0.0f, (static_cast<float>(x) + 0.5f) * _sx - 0.5f);
					const int x0 = std::min(static_cast<int>(fx), _from.x - 1);
					const int x1 = std::min(x0 + 1, _from.x - 1);
					const float tx = fx - static_cast<float>(x0);
					for (int c = 0; c < 4; ++c)
					{
						auto at = [&](const int _x, const int _y) { return static_cast<float>(_rgba[(static_cast<size_t>(_y) * _from.x + _x) * 4 + c]); };
						const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * tx;
						const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * tx;
						_out[static_cast<size_t>(x) * 4 + c] = static_cast<uint8_t>(std::lround(top + (bottom - top) * ty));
					}
				}
			}
#pragma float_control(pop)
		}

		uint64_t backgroundResamples()
		{
			return g_backgroundResamples.load();
		}

		void setTextureLimit(const int _maxSize)
		{
			g_textureLimit = std::max(0, _maxSize);
		}

		Rml::Vector2i textureSizeUnderLimit(const Rml::Vector2i _size)
		{
			const int limit = g_textureLimit.load();
			if (limit <= 0)
				return _size;
			return {std::min(_size.x, limit), std::min(_size.y, limit)};
		}

		std::vector<uint8_t> resample(const std::vector<uint8_t>& _rgba, const Rml::Vector2i _from, const Rml::Vector2i _to)
		{
			// Bilinear on premultiplied pixels, not matched to the original. It runs only for
			// an image wider or taller than the renderer proxy's texture limit (4096 px on the
			// Metal path): among the shipped RML skins only Jade's and Jade FX's backgrounds
			// (5404 px wide), the others packing their knob strips into sheets within the limit,
			// and any user skin image that large. Measured on the installed original.
			if (_from.x <= 0 || _from.y <= 0 || _to.x <= 0 || _to.y <= 0)
				return {};
			if (_rgba.size() < static_cast<size_t>(_from.x) * _from.y * 4)
				return {};
			std::vector<uint8_t> out(static_cast<size_t>(_to.x) * _to.y * 4);
			// the scale factors are an exact division in any mode
			const float sx = static_cast<float>(_from.x) / static_cast<float>(_to.x);
			const float sy = static_cast<float>(_from.y) / static_cast<float>(_to.y);
			const size_t rowBytes = static_cast<size_t>(_to.x) * 4;
#if defined(__APPLE__)
			// bands of rows on the system's pool: a 5404x2264 skin image takes 32 ms on one core
			constexpr int band = 64;
			const size_t bands = (static_cast<size_t>(_to.y) + band - 1) / band;
			uint8_t* const dst = out.data();
			const auto* rgba = &_rgba;
			dispatch_apply(bands, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(const size_t _b)
			{
				const int end = std::min(_to.y, static_cast<int>((_b + 1) * band));
				for (int y = static_cast<int>(_b * band); y < end; ++y)
					resampleRow(*rgba, _from, _to, sx, sy, y, dst + static_cast<size_t>(y) * rowBytes);
			});
#else
			for (int y = 0; y < _to.y; ++y)
				resampleRow(_rgba, _from, _to, sx, sy, y, out.data() + static_cast<size_t>(y) * rowBytes);
#endif
			return out;
		}
	}

	namespace imageDecoder
	{
		std::shared_ptr<DecodedImage> decode(const char* _data, const uint32_t _size)
		{
			// A PNG with a readable header is accepted at its declared size and decoded in the background; anything else goes
			// through the full decode here, so unreadable data is refused now.
			PngHeader header;
			constexpr uint64_t maxPixels = uint64_t(1) << 28;
			if (readPngHeader(reinterpret_cast<const uint8_t*>(_data), _size, header) && uint64_t(header.width) * header.height <= maxPixels && header.width <= INT32_MAX && header.height <= INT32_MAX)
				return std::make_shared<PulpImage>(std::vector<uint8_t>(_data, _data + _size), Rml::Vector2i(static_cast<int>(header.width), static_cast<int>(header.height)), true);
			return {};
		}

		std::shared_ptr<DecodedImage> createPlaceholder()
		{
			// Upstream's placeholder: 64x64 opaque magenta. It also prints "Image N/A" on
			// it; this one has no text, as the Pulp build has no CPU text renderer here.
			constexpr int size = 64;
			std::vector<uint8_t> rgba(size * size * 4);
			for (size_t i = 0; i < rgba.size(); i += 4)
			{
				rgba[i + 0] = 0xff;
				rgba[i + 1] = 0x00;
				rgba[i + 2] = 0xff;
				rgba[i + 3] = 0xff;
			}
			return std::make_shared<PulpImage>(std::move(rgba), Rml::Vector2i(size, size));
		}
	}
}
