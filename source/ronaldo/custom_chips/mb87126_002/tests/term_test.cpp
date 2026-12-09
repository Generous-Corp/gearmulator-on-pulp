// MB87126::term against the plain statement of the rule: the product of operand, mantissa and range scale, with the
// 24 x 12 bit overflow case negative, divided by 2^21 truncating toward zero on the (p + 1) side for negatives.
// Every selector word (all 65536 DD values) against operands at the edges and a fixed pseudo-random spread.
#include "mb87126.h"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace
{
	int64_t reference(const int32_t _operand, const uint16_t _dd)
	{
		const int32_t mantissa = static_cast<int16_t>(static_cast<int16_t>(_dd << 4) >> 4);
		const uint32_t range = 3 - ((_dd >> 12) & 3);
		const int64_t scale = range == 0 ? 1 : (int64_t(256) << (2 * range));
		const int64_t p = _operand == -(1 << 23) && mantissa == -2048 ? -(int64_t(1) << 34) * scale
																		: int64_t(_operand) * mantissa * scale;
		constexpr int64_t unity = int64_t(1) << 21;
		return p < 0 ? (p + 1) / unity : p / unity;
	}
}

int main()
{
	std::vector<int32_t> operands = {0, 1, -1, 2, -2, 255, -256, 4095, -4096, (1 << 23) - 1, -(1 << 23), -(1 << 23) + 1, (1 << 22), -(1 << 22)};
	uint32_t seed = 12345u;
	for(int i = 0; i < 2000; ++i)
	{
		seed = seed * 1664525u + 1013904223u;
		operands.push_back(static_cast<int32_t>(seed >> 8) - (1 << 23));	// the 24-bit signed range
	}
	uint64_t checked = 0, bad = 0;
	for(const auto operand : operands)
	{
		for(uint32_t dd = 0; dd < 65536; ++dd)
		{
			const auto got = mb87126_002Lib::MB87126::term(operand, static_cast<uint16_t>(dd));
			const auto want = reference(operand, static_cast<uint16_t>(dd));
			++checked;
			if(got != want && ++bad <= 5)
				std::fprintf(stderr, "term(%d, 0x%04x) = %lld, want %lld\n", operand, dd, static_cast<long long>(got), static_cast<long long>(want));
		}
	}
	std::printf("mb87126 term: %llu cases, %llu mismatches\n", static_cast<unsigned long long>(checked), static_cast<unsigned long long>(bad));
	return bad ? 1 : 0;
}
