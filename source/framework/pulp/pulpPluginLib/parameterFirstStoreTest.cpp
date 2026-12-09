// What a parameter sends the synth after its first stored value, against the framework's Value type's behaviour:
//
// The framework's Value type starts out holding the range start as a floating-point number and compares with the type, so the first
// integer stored is a change even when it equals the range start. sendToSynth() takes that first change as the
// initial update and sends nothing; every later change is sent. A soft knob value is such a parameter: the boot patch
// derives it (often 0), a program change then derives the next one, and that one has to reach the synth, because the
// synth's global dump, and so the saved state, lists what was sent to it.
//
// The exit code is the number of failures.

#include "jucePluginLib/controller.h"
#include "jucePluginLib/dummydevice.h"
#include "jucePluginLib/mainThread.h"
#include "jucePluginLib/parameter.h"
#include "jucePluginLib/processor.h"

#include "synthLib/os.h"

#include <CoreFoundation/CoreFoundation.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	class TestProcessor final : public pluginLib::Processor
	{
	public:
		TestProcessor() : Processor(BusesProperties().withOutput("Out", pluginLib::stereoBus(), true),
			Properties{"PulpFirstStoreTest", "The Usual Suspects", true, true, false, false, "PuFs", "", {}})
		{
		}
		synthLib::Device* newDevice(const synthLib::DeviceCreateParams&) override { return new pluginLib::DummyDevice({}); }
		pluginLib::Controller* createController() override { return nullptr; }
	};

	class TestController final : public pluginLib::Controller
	{
	public:
		TestController(pluginLib::Processor& _p, const std::string& _json) : Controller(_p, _json) {}

		void sendParameterChange(const pluginLib::Parameter&, const pluginLib::ParamValue _value, pluginLib::Parameter::Origin) override
		{
			sent.push_back(_value);
		}
		bool parseSysexMessage(const pluginLib::SysEx&, synthLib::MidiEventSource) override { return false; }
		void onStateLoaded() override {}

		std::vector<pluginLib::ParamValue> sent;
	};

	// the parameter's change notifications run on the main thread, a run loop turn delivers them
	void settle()
	{
		for (int i = 0; i < 5; ++i)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
	}

	std::vector<pluginLib::ParamValue> sentAfter(TestController& _c, const pluginLib::Description& _d, const std::vector<int>& _values, const pluginLib::Parameter::Origin _origin)
	{
		_c.sent.clear();
		pluginLib::Parameter p(_c, _d, 0, 0, [](uint8_t, bool) { return std::string(); });

		for (const auto v : _values)
		{
			p.setUnnormalizedValue(v, _origin);
			settle();
		}
		return _c.sent;
	}

	std::string str(const std::vector<pluginLib::ParamValue>& _v)
	{
		std::string s = "[";
		for (const auto v : _v)
			s += (s.size() > 1 ? "," : "") + std::to_string(v);
		return s + "]";
	}
}

int main()
{
	const auto root = std::filesystem::temp_directory_path() / ("pulp-first-store-test-" + std::to_string(::getpid()));
	std::filesystem::create_directories(root);
	setenv("TUS_DATA_FOLDER", (root.string() + "/").c_str(), 1);

	const std::string json = "pulpFirstStoreTest-" + std::to_string(::getpid()) + ".json";
	const auto jsonPath = std::filesystem::path(synthLib::getModulePath()) / json;
	{
		std::ofstream f(jsonPath);
		f << R"({"parameterdescriptiondefaults":{"isPublic":true,"isBipolar":false,"toText":{"format":"%d"},"name":"","class":"","min":0,"max":127},"valuelists":{},)"
		  << R"("parameterdescriptions":[{"page":115,"index":11,"name":"Knob","displayName":"Knob","min":0,"max":127,"default":0,"isPublic":true,"isDiscrete":false,"isBool":false}]})";
	}

	{
		TestProcessor processor;
		TestController controller(processor, json);
		check(controller.getParameterDescriptions().isValid() && !controller.getParameterDescriptions().getDescriptions().empty(), "the test descriptions load");

		const auto& desc = controller.getParameterDescriptions().getDescriptions().front();

		// the first store is the range start, as the boot patch's soft knob value is; the next one must be sent
		auto sent = sentAfter(controller, desc, {0, 5}, pluginLib::Parameter::Origin::Derived);
		check(sent == std::vector<pluginLib::ParamValue>{5}, "a first store of the range start is the initial update, the next change is sent: " + str(sent));

		sent = sentAfter(controller, desc, {0, 5, 9, 0}, pluginLib::Parameter::Origin::Derived);
		check(sent == std::vector<pluginLib::ParamValue>({5, 9, 0}), "every change after the first is sent, back to the start included: " + str(sent));

		// control: a first store that is not the range start was always the initial update
		sent = sentAfter(controller, desc, {7, 5}, pluginLib::Parameter::Origin::Derived);
		check(sent == std::vector<pluginLib::ParamValue>{5}, "a first store away from the range start is the initial update, the next change is sent: " + str(sent));

		// control: an unchanged value is not sent again
		sent = sentAfter(controller, desc, {0, 5, 5}, pluginLib::Parameter::Origin::Derived);
		check(sent == std::vector<pluginLib::ParamValue>{5}, "a repeated value is not sent twice: " + str(sent));

		// a stale value that a task queued right behind it puts right is not sent in between (a soft knob rebound by one
		// task and re-derived by the next); the synth's saved state lists what was sent to it
		{
			controller.sent.clear();
			pluginLib::Parameter p(controller, desc, 0, 0, [](uint8_t, bool) { return std::string(); });
			pluginLib::MainThreadQueue queue;
			p.setUnnormalizedValue(5, pluginLib::Parameter::Origin::Derived);
			settle();
			controller.sent.clear();
			p.setUnnormalizedValue(0, pluginLib::Parameter::Origin::Derived);	// the stale value
			queue.post([&p] { p.setUnnormalizedValue(5, pluginLib::Parameter::Origin::Derived); });	// put right by the next task
			settle();
			check(controller.sent.empty(), "a stale value put right by the next queued task is not sent: " + str(controller.sent));

			// control: the same stale value left alone is sent, so the instrument sees what is sent
			p.setUnnormalizedValue(0, pluginLib::Parameter::Origin::Derived);
			settle();
			check(controller.sent == std::vector<pluginLib::ParamValue>{0}, "a stale value nothing puts right is sent: " + str(controller.sent));
		}

		// the editor path: the same rule for a value the user sets
		sent = sentAfter(controller, desc, {0, 5}, pluginLib::Parameter::Origin::Ui);
		check(sent == std::vector<pluginLib::ParamValue>{5}, "the same rule holds for a value set from the editor: " + str(sent));
	}

	std::filesystem::remove(jsonPath);
	std::filesystem::remove_all(root);
	std::printf("%s: %d failure(s)\n", g_failures ? "FAIL" : "PASS", g_failures);
	return g_failures;
}
