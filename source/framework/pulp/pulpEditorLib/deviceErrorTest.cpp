// The device start error, as both builds show it (Processor::reportDeviceError). Data folders live under a
// temporary TUS_DATA_FOLDER.
//
// default        headless message boxes (recorded, answered by the test): a processor whose device reports
//                missing firmware shows "Device Initialization failed" two seconds later, naming the ROM
//                folder, and OK creates and reveals that folder; control: a device that starts shows nothing.
//                Then the same error with an editor open, through Pulp's alert path: the alert is requested on
//                the open editor's view with the same text (a test presenter receives it and leaves it open,
//                so nothing is revealed).
// --no-editor    the same error with no editor open: Pulp needs a free-standing alert for it (ALERT-1). Until
//                the build has it (GM_PULP_ALERT1) the case exits 77, skipped, "pending ALERT-1".
// --headless-env GEARMULATOR_HEADLESS_DIALOGS, the switch validation runs (auval, in-process probes) set on a
//                ROM-less product: control first, without it the error reaches Pulp's alert path; with it the
//                message is recorded instead, with or without an editor, and nothing is revealed.

#include "jucePluginLib/processor.h"
#include "jucePluginLib/dummydevice.h"

#include "juceUiLib/messageBox.h"

#include "pulpMessageBox.h"

#include <pulp/platform/alert.hpp>

#include "synthLib/deviceException.h"

#include <CoreFoundation/CoreFoundation.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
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
		explicit TestProcessor(const bool _firmwareMissing) : Processor(BusesProperties().withOutput("Out", pluginLib::stereoBus(), true),
			Properties{"PulpDeviceErrorTest", "The Usual Suspects", true, true, false, false, "PuDe", "", {}}), m_firmwareMissing(_firmwareMissing)
		{
		}
		synthLib::Device* newDevice(const synthLib::DeviceCreateParams&) override
		{
			if (m_firmwareMissing)
				throw synthLib::DeviceException(synthLib::DeviceError::FirmwareMissing, "A firmware rom (512k .bin) is required, but was not found.");
			return new pluginLib::DummyDevice({});
		}
		pluginLib::Controller* createController() override { return nullptr; }
	private:
		const bool m_firmwareMissing;
	};

	using genericUI::MessageBox;

	std::vector<MessageBox::Dialog> deviceDialogs()
	{
		std::vector<MessageBox::Dialog> r;
		for (const auto& d : MessageBox::getDialogs())
			if (d.header == "Device Initialization failed")
				r.push_back(d);
		return r;
	}

	// runs the main thread's queue for _seconds
	void pumpFor(const double _seconds)
	{
		const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(_seconds);
		while (std::chrono::steady_clock::now() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
	}
}

namespace
{
	// the error through Pulp's alert path; _view: the open editor's view to register, or null for none
	void alertPathCase(const std::string& _label, void* _view)
	{
		struct Seen { pulp::platform::AlertRequest request; void* parent = nullptr; };
		std::vector<Seen> seen;
		genericUI::pulpMessageBox::TestDialogs dialogs([&seen](const pulp::platform::AlertRequest& _r, const pulp::platform::AlertButtonPlan&, std::function<void(long)>)
		{
			// left open: answering it would reveal the ROM folder in the real file manager
			seen.push_back({_r, genericUI::pulpMessageBox::resolveParent(nullptr)});
		});
		MessageBox::setHeadless(false);

		{
			std::unique_ptr<genericUI::pulpMessageBox::DefaultParent> editor;
			if (_view)
				editor = std::make_unique<genericUI::pulpMessageBox::DefaultParent>(_view);

			TestProcessor p(true);
			const auto romFolder = p.getPublicRomFolder();
			p.getPlugin();
			pumpFor(3.0);

			check(seen.size() == 1, _label + ": one alert requested (" + std::to_string(seen.size()) + ")");
			if (!seen.empty())
			{
				check(seen.front().request.title == "Device Initialization failed", _label + ": title");
				check(seen.front().request.message.find("The firmware file needs to be copied to\n" + romFolder + "\n") != std::string::npos, _label + ": names the ROM folder");
				check(seen.front().request.style == pulp::platform::AlertStyle::warning, _label + ": warning style");
				check(seen.front().parent == _view, _label + ": shown on " + (_view ? "the open editor's view" : "no view"));
			}
		}

		MessageBox::setHeadless(true);
	}
}

namespace
{
	// _env: GEARMULATOR_HEADLESS_DIALOGS set; _view: an open editor's view or null. Returns {alert requests, recorded}
	std::pair<size_t, size_t> headlessEnvCase(const bool _env, void* _view)
	{
		size_t requests = 0;
		genericUI::pulpMessageBox::TestDialogs dialogs([&requests](const pulp::platform::AlertRequest&, const pulp::platform::AlertButtonPlan&, std::function<void(long)>)
		{
			++requests;	// left open: answering would reveal the ROM folder
		});
		MessageBox::setHeadless(false);	// only the environment may make it headless here
		if (_env)
			setenv("GEARMULATOR_HEADLESS_DIALOGS", "1", 1);
		else
			unsetenv("GEARMULATOR_HEADLESS_DIALOGS");
		const auto recordedBefore = deviceDialogs().size();
		const auto revealedBefore = MessageBox::getRevealedPaths().size();
		{
			std::unique_ptr<genericUI::pulpMessageBox::DefaultParent> editor;
			if (_view)
				editor = std::make_unique<genericUI::pulpMessageBox::DefaultParent>(_view);
			TestProcessor p(true);
			p.getPlugin();
			pumpFor(3.0);
		}
		unsetenv("GEARMULATOR_HEADLESS_DIALOGS");
		check(MessageBox::getRevealedPaths().size() == revealedBefore, std::string(_env ? "env" : "control") + ": nothing revealed");
		MessageBox::setHeadless(true);
		return {requests, deviceDialogs().size() - recordedBefore};
	}
}

int main(const int _argc, char** _argv)
{
	const bool noEditorCase = _argc > 1 && std::string(_argv[1]) == "--no-editor";
	const bool headlessEnv = _argc > 1 && std::string(_argv[1]) == "--headless-env";
	namespace fs = std::filesystem;
	const auto root = fs::temp_directory_path() / ("pulpDeviceErrorTest-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
	MessageBox::setHeadless(true);

	if (headlessEnv)
	{
		int fakeEditorView = 0;
		const auto [cReq, cRec] = headlessEnvCase(false, &fakeEditorView);
		check(cReq == 1 && cRec == 0, "control, no variable: the error reaches Pulp's alert path (" + std::to_string(cReq) + " requested, " + std::to_string(cRec) + " recorded)");
		const auto [eReq, eRec] = headlessEnvCase(true, &fakeEditorView);
		check(eReq == 0 && eRec == 1, "GEARMULATOR_HEADLESS_DIALOGS, editor open: recorded, not shown (" + std::to_string(eReq) + " requested, " + std::to_string(eRec) + " recorded)");
		const auto [nReq, nRec] = headlessEnvCase(true, nullptr);
		check(nReq == 0 && nRec == 1, "GEARMULATOR_HEADLESS_DIALOGS, no editor: recorded, not shown (" + std::to_string(nReq) + " requested, " + std::to_string(nRec) + " recorded)");
		std::error_code ec0;
		fs::remove_all(root, ec0);
		std::printf("%s\n", g_failures ? "FAILED" : "all ok");
		return g_failures ? 1 : 0;
	}

	if (noEditorCase)
	{
#if GM_PULP_ALERT1
		alertPathCase("no editor", nullptr);
		std::error_code ec0;
		fs::remove_all(root, ec0);
		std::printf("%s\n", g_failures ? "FAILED" : "all ok");
		return g_failures ? 1 : 0;
#else
		std::printf("SKIP no-editor case: pending ALERT-1 (Pulp's free-standing alert); with no editor open Pulp has no window to show the message on\n");
		std::error_code ec0;
		fs::remove_all(root, ec0);
		return 77;
#endif
	}

	// control first: a device that starts shows nothing
	{
		TestProcessor p(false);
		p.getPlugin();
		pumpFor(3.0);
		check(deviceDialogs().empty(), "control: a device that starts shows no message");
	}

	{
		TestProcessor p(true);
		const auto romFolder = p.getPublicRomFolder();
		fs::remove_all(romFolder);	// the processor created it; OK has to create it again

		p.getPlugin();

		pumpFor(1.0);
		check(deviceDialogs().empty(), "no message after one second");

		pumpFor(2.0);
		const auto dialogs = deviceDialogs();
		check(dialogs.size() == 1, "one message after three seconds (" + std::to_string(dialogs.size()) + ")");
		if (!dialogs.empty())
		{
			const auto& d = dialogs.front();
			std::printf("     message: %s\n", d.message.c_str());
			check(d.type == MessageBox::Type::Ok && d.icon == MessageBox::Icon::Warning, "an OK message box with a warning icon");
			check(d.message.find("A firmware rom (512k .bin) is required") == 0, "it starts with the device's error");
			check(d.message.find("The firmware file needs to be copied to\n" + romFolder + "\n") != std::string::npos, "it names the ROM folder");
			check(d.message.find("The target folder will be opened once you click OK.") != std::string::npos, "it says OK opens the folder");

			check(!fs::exists(romFolder), "the ROM folder is not there before OK");
			check(MessageBox::answer(d.id, MessageBox::Result::Ok), "OK answers it");
			check(fs::is_directory(romFolder), "OK creates the ROM folder");
			const auto revealed = MessageBox::getRevealedPaths();
			check(!revealed.empty() && revealed.back() == romFolder, "OK reveals the ROM folder");
		}
	}

	// with an editor open: the alert goes to its view
	{
		int fakeEditorView = 0;
		alertPathCase("with editor", &fakeEditorView);
	}

	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
