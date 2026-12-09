// The AU parameter id rule against P0's measured host surface of the original (362 parameters):
// every row's id is auParameterId(identity). Control: the same hash without the sign bit cleared
// must disagree on rows whose hash sets it, so the comparison can fail.

#include "pulpParameterHost.h"

#include "baseLib/json.h"

#include <cstdio>

int main(const int _argc, char** _argv)
{
	if (_argc != 2)
	{
		std::fprintf(stderr, "usage: %s <host-surface-rows.json>\n", _argv[0]);
		return 2;
	}

	baseLib::json::Value rows;
	if (!baseLib::json::parseFile(rows, _argv[1]) || !rows.getArray())
	{
		std::fprintf(stderr, "cannot read %s\n", _argv[1]);
		return 2;
	}

	size_t total = 0, match = 0, controlMismatch = 0;
	for (const auto& row : *rows.getArray())
	{
		const auto identity = row["identity"].toString();
		const auto expected = static_cast<uint32_t>(row["id"].toInt64());
		++total;
		if (pulpPluginLib::auParameterId(identity) == expected)
			++match;
		uint32_t raw = 0;
		for (const char c : identity)
			raw = 31 * raw + static_cast<uint8_t>(c);
		if (raw != expected)
			++controlMismatch;
	}

	std::printf("rows %zu, ids matching the rule %zu, control (no sign clear) mismatching %zu\n", total, match, controlMismatch);
	const bool ok = total == 362 && match == total && controlMismatch > 0;
	std::printf("%s\n", ok ? "OK" : "FAIL");
	return ok ? 0 : 1;
}
