// Every resource of the framework-generated and the CMake-generated namespace must match: name, size, original file
// name, lookup by name, and each data byte. The generated data may carry a longer zero tail, so the two bytes
// after the size are checked on the generated side only.
#include "refData.h"
#include "genData.h"

#include <cstdio>
#include <cstring>

namespace
{
	int failures = 0;
	void expect(bool _ok, const char* _what, const char* _name)
	{
		if (_ok)
			return;
		++failures;
		std::printf("MISMATCH %s: %s\n", _name, _what);
	}
}

int main()
{
	expect(refData::namedResourceListSize == genData::namedResourceListSize, "list size", "all");
	if (refData::namedResourceListSize != genData::namedResourceListSize)
		return 1;

	for (int i = 0; i < refData::namedResourceListSize; ++i)
	{
		const char* name = refData::namedResourceList[i];
		expect(std::strcmp(name, genData::namedResourceList[i]) == 0, "identifier", name);
		expect(std::strcmp(refData::originalFilenames[i], genData::originalFilenames[i]) == 0, "original file name", name);

		int refSize = -1, genSize = -1;
		const char* ref = refData::getNamedResource(name, refSize);
		const char* gen = genData::getNamedResource(name, genSize);
		expect(ref && gen, "lookup", name);
		expect(refSize == genSize, "size", name);
		if (ref && gen && refSize == genSize)
		{
			expect(std::memcmp(ref, gen, static_cast<size_t>(refSize)) == 0, "data bytes", name);
			expect(gen[genSize] == 0 && gen[genSize + 1] == 0, "zero tail", name);
		}
		expect(std::strcmp(refData::getNamedResourceOriginalFilename(name), genData::getNamedResourceOriginalFilename(name)) == 0,
			"original file name lookup", name);
		std::printf("%-40s %8d bytes\n", name, genSize);
	}

	int unused = 0;
	expect(refData::getNamedResource("no_such_resource", unused) == nullptr && genData::getNamedResource("no_such_resource", unused) == nullptr,
		"unknown name", "no_such_resource");
	expect(refData::getNamedResourceOriginalFilename("no_such_resource") == nullptr
		&& genData::getNamedResourceOriginalFilename("no_such_resource") == nullptr, "unknown original name", "no_such_resource");

	std::printf(failures ? "FAIL %d\n" : "PASS %d resources\n", failures ? failures : refData::namedResourceListSize);
	return failures ? 1 : 0;
}
