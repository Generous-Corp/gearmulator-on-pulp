// The released Pulp SDK's Windows libraries are built against a newer MSVC STL than some installed toolsets carry. Its
// vectorized std::replace calls __std_replace_2 from the STL's separately compiled library; a toolset without it fails to
// link with an unresolved external. This is that entry point, for such a toolset only (PulpNativeFromSource.cmake probes
// for the symbol and adds this file only when the toolset lacks it). A toolset that has it never links this.
#include <cstdint>

extern "C" void __cdecl __std_replace_2(void* _First, void* _Last, const std::uint16_t _Old_val, const std::uint16_t _New_val) noexcept
{
	auto* first = static_cast<std::uint16_t*>(_First);
	const auto* last = static_cast<std::uint16_t*>(_Last);
	for (; first != last; ++first)
	{
		if (*first == _Old_val)
			*first = _New_val;
	}
}
