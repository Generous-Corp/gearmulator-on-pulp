#pragma once

// The parameter values a host state carries beside the processor's own bytes, as a trailer after them.
//
// The Pulp CLAP and VST3 adapters write every parameter's id and value (about 8 bytes each, 60 KB for a product with
// 7,500 parameters) next to the processor's bytes, unless the processor says its own bytes restore every parameter
// (pulp::format::Processor::plugin_state_carries_parameters). A product's own bytes are the device's state, from which the
// parameters follow only after the device has booted and answered, and not all of them: a host-written value the device
// does not hold, or holds rounded, is the host's. The trailer carries those values for the parameters that are not at their
// default, so a restore sets every parameter before it returns, as the full store did, in a fraction of the bytes.
//
//   <the processor's bytes> <n x (id u32, value f32)> <n u32> <version u32> <magic u32>     little-endian
//
// The footer is read from the end, so the processor's own bytes stay exactly what the product wrote (they are what an
// earlier release reads and what the AU keeps under its own key); a release that predates the trailer ignores it.

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace pulpPluginLib
{
	struct GmStateValue
	{
		uint32_t id = 0;
		float value = 0.0f;
	};

	inline constexpr uint32_t gmStateValuesMagic = 0x56504d47u;	// "GMPV"
	inline constexpr uint32_t gmStateValuesVersion = 1;
	inline constexpr size_t gmStateValuesFooterBytes = 12;
	inline constexpr size_t gmStateValueBytes = 8;

	inline uint32_t gmGetU32(const uint8_t* _p)
	{
		return static_cast<uint32_t>(_p[0]) | static_cast<uint32_t>(_p[1]) << 8 | static_cast<uint32_t>(_p[2]) << 16 | static_cast<uint32_t>(_p[3]) << 24;
	}

	namespace detail
	{
		inline void putU32(std::vector<uint8_t>& _out, const uint32_t _v)
		{
			for(int i = 0; i < 4; ++i)
				_out.push_back(static_cast<uint8_t>(_v >> (8 * i)));
		}
		inline uint32_t getU32(const uint8_t* _p)
		{
			return static_cast<uint32_t>(_p[0]) | static_cast<uint32_t>(_p[1]) << 8 | static_cast<uint32_t>(_p[2]) << 16 | static_cast<uint32_t>(_p[3]) << 24;
		}
	}

	// the processor's bytes followed by the trailer for _values
	inline std::vector<uint8_t> gmAppendStateValues(std::vector<uint8_t> _processorBytes, const std::vector<GmStateValue>& _values)
	{
		_processorBytes.reserve(_processorBytes.size() + _values.size() * gmStateValueBytes + gmStateValuesFooterBytes);
		for(const auto& v : _values)
		{
			uint32_t bits;
			std::memcpy(&bits, &v.value, sizeof bits);
			detail::putU32(_processorBytes, v.id);
			detail::putU32(_processorBytes, bits);
		}
		detail::putU32(_processorBytes, static_cast<uint32_t>(_values.size()));
		detail::putU32(_processorBytes, gmStateValuesVersion);
		detail::putU32(_processorBytes, gmStateValuesMagic);
		return _processorBytes;
	}

	struct GmSplitState
	{
		size_t processorBytes = 0;	// the length of the processor's own bytes at the start
		bool hasValues = false;		// a well-formed trailer followed them
		std::vector<GmStateValue> values;
	};

	// Where the processor's bytes end, and the values after them. A blob without a well-formed trailer (an earlier release's, or
	// one whose footer does not describe the bytes before it) is all processor bytes.
	inline GmSplitState gmSplitStateValues(const std::span<const uint8_t> _bytes)
	{
		GmSplitState s;
		s.processorBytes = _bytes.size();
		if(_bytes.size() < gmStateValuesFooterBytes)
			return s;
		const uint8_t* footer = _bytes.data() + _bytes.size() - gmStateValuesFooterBytes;
		if(detail::getU32(footer + 8) != gmStateValuesMagic || detail::getU32(footer + 4) != gmStateValuesVersion)
			return s;
		const size_t n = detail::getU32(footer);
		if(n > (_bytes.size() - gmStateValuesFooterBytes) / gmStateValueBytes)
			return s;
		const size_t start = _bytes.size() - gmStateValuesFooterBytes - n * gmStateValueBytes;
		s.processorBytes = start;
		s.hasValues = true;
		s.values.reserve(n);
		for(size_t i = 0; i < n; ++i)
		{
			const uint8_t* e = _bytes.data() + start + i * gmStateValueBytes;
			GmStateValue v;
			v.id = detail::getU32(e);
			const uint32_t bits = detail::getU32(e + 4);
			std::memcpy(&v.value, &bits, sizeof bits);
			s.values.push_back(v);
		}
		return s;
	}
}
