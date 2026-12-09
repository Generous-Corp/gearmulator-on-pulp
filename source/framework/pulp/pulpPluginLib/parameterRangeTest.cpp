// ParameterRange (patch 0014): the members the plug-in library and the editors use.

#include "jucePluginLib/parameterrange.h"

#include <cstdio>

int main()
{
	int failures = 0;
	auto check = [&](const bool _ok, const char* _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what);
		failures += _ok ? 0 : 1;
	};

	pluginLib::ParameterRange r;
	check(r.getStart() == 0 && r.getEnd() == 0 && r.getLength() == 0, "default: 0..0");
	r.setStart(-64);
	r.setEnd(63);
	check(r.getStart() == -64 && r.getEnd() == 63 && r.getLength() == 127, "set: -64..63, length 127");
	check(r.clipValue(100) == 63 && r.clipValue(-100) == -64 && r.clipValue(5) == 5, "clipValue: both ends inclusive");
	check(r.clipValue(63) == 63, "clipValue control: the end itself is kept");

	pluginLib::ParameterRange a;
	a.setEnd(10);
	a.setStart(20);
	check(a.getStart() == 20 && a.getEnd() == 20, "setStart past the end moves the end along");
	pluginLib::ParameterRange b(5, 10);
	b.setEnd(2);
	check(b.getStart() == 2 && b.getEnd() == 2, "setEnd before the start moves the start along");

	std::printf("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
	return failures ? 1 : 0;
}
