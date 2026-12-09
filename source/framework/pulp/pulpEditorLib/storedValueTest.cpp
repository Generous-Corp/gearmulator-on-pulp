// Parameter::setStoredValue in the Pulp build against what the original build's the framework's Value type listener does, measured by
// tools/pulp/value-timing/valueTiming.cpp: the listener (onValueChanged here) is not called before the main thread's
// loop turns and once after; two sets in a row call once with the last value; the same value again calls none; a
// set and a set back call once. On a JE-8086 processor's first parameter, no editor, data under a temporary
// TUS_DATA_FOLDER.

#include "pulpMessageBox.h"

#include "jucePluginLib/controller.h"
#include "jucePluginLib/parameter.h"
#include "jucePluginLib/processor.h"

#include <CoreFoundation/CoreFoundation.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

#include <unistd.h>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

namespace
{
	int g_failures = 0;
	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	void pump()
	{
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.2, false);
	}
}

int main()
{
	namespace fs = std::filesystem;
	const auto root = fs::temp_directory_path() / ("pulpStoredValueTest-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
	genericUI::MessageBox::setHeadless(true);

	{
		auto processor = gmCreateProcessor();
		auto* p = processor->getController().getParameter(0, 0);
		check(p != nullptr, "the first parameter exists");
		if (!p)
			return 1;
		pump();	// whatever construction posted

		int calls = 0;
		int seen = -1;
		const auto id = p->onValueChanged.addListener([&](pluginLib::Parameter* _p) { ++calls; seen = _p->getUnnormalizedValue(); });
		const int a = p->getUnnormalizedValue();

		p->setStoredValue(a + 1);
		check(calls == 0, "one set: not called before the loop turns (" + std::to_string(calls) + ")");
		pump();
		check(calls == 1 && seen == a + 1, "one set: called once after, with the value (" + std::to_string(calls) + ")");

		calls = 0;
		p->setStoredValue(a + 2);
		p->setStoredValue(a + 3);
		check(calls == 0, "two sets in a row: not called before the loop turns (" + std::to_string(calls) + ")");
		pump();
		check(calls == 1 && seen == a + 3, "two sets in a row: called once, with the last value (" + std::to_string(calls) + ")");

		calls = 0;
		p->setStoredValue(a + 3);
		pump();
		check(calls == 0, "the same value again: not called (" + std::to_string(calls) + ")");

		calls = 0;
		p->setStoredValue(a + 4);
		p->setStoredValue(a + 3);
		pump();
		check(calls == 1 && seen == a + 3, "a set and a set back: called once (" + std::to_string(calls) + ")");

		p->onValueChanged.removeListener(id);
	}

	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
