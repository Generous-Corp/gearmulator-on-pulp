// Tests genericUI::MessageBox on Pulp's platform layer (messageBoxPulp.cpp). Alerts and file
// dialogs are answered by Pulp's test presenters through TestDialogs (the test guard stops anything else), so
// no window opens; the main run loop is spun here.

#include "juceUiLib/messageBox.h"
#include "pulpMessageBox.h"

#include <pulp/platform/alert.hpp>
#include <pulp/platform/file_dialog.hpp>

#include <CoreFoundation/CoreFoundation.h>

#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace
{
	int g_failures = 0;
#define CHECK(_cond) do { if(!(_cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #_cond); ++g_failures; } else std::printf("PASS %s\n", #_cond); } while(0)

	template<typename F> bool spinUntil(F _done, const double _seconds = 2.0)
	{
		const auto end = CFAbsoluteTimeGetCurrent() + _seconds;
		while(!_done() && CFAbsoluteTimeGetCurrent() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, true);
		return _done();
	}

	void spinFor(const double _seconds)
	{
		const auto end = CFAbsoluteTimeGetCurrent() + _seconds;
		while(CFAbsoluteTimeGetCurrent() < end)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, true);
	}

	using genericUI::MessageBox;

	// the last alert the presenter saw, and the button it presses
	struct Presented { pulp::platform::AlertRequest request; std::vector<std::string> titles; };
	std::vector<Presented> g_presented;
	long g_press = 0;

	void presentAndPress(const pulp::platform::AlertRequest& _r, const pulp::platform::AlertButtonPlan& _plan, std::function<void(long)> _respond)
	{
		g_presented.push_back({_r, _plan.titles});
		_respond(g_press);
	}

	void testPatterns()
	{
		using genericUI::pulpMessageBox::toExtensionList;
		CHECK(toExtensionList("*.syx,*.mid,*.midi") == "syx;mid;midi");
		CHECK(toExtensionList("*.syx") == "syx");
		CHECK(toExtensionList("*") == "");
		CHECK(toExtensionList("") == "");
	}

	void testDefaultParent()
	{
		int a = 0, b = 0;
		auto* va = &a; auto* vb = &b;
		CHECK(genericUI::pulpMessageBox::resolveParent(nullptr) == nullptr);
		{
			genericUI::pulpMessageBox::DefaultParent pa(va);
			CHECK(genericUI::pulpMessageBox::resolveParent(nullptr) == va);
			{
				genericUI::pulpMessageBox::DefaultParent pb(vb);
				CHECK(genericUI::pulpMessageBox::resolveParent(nullptr) == vb);
				CHECK(genericUI::pulpMessageBox::resolveParent(va) == va);
			}
			CHECK(genericUI::pulpMessageBox::resolveParent(nullptr) == va);
		}
		CHECK(genericUI::pulpMessageBox::resolveParent(nullptr) == nullptr);
	}

	void testAlerts()
	{
		genericUI::pulpMessageBox::TestDialogs dialogs(presentAndPress);
		int view = 0;
		genericUI::pulpMessageBox::DefaultParent parent(&view);

		// yes/no: the first button is Yes, the second No
		std::optional<MessageBox::Result> r;
		g_press = 0;
		MessageBox::showYesNo(MessageBox::Icon::Question, "Q", "Proceed?", [&](MessageBox::Result _r) { r = _r; });
		CHECK(spinUntil([&] { return r.has_value(); }) && *r == MessageBox::Result::Yes);
		CHECK(!g_presented.empty() && g_presented.back().request.buttons == pulp::platform::AlertButtons::yes_no);
		r.reset(); g_press = 1;
		MessageBox::showYesNo(MessageBox::Icon::Question, "Q", "Proceed?", [&](MessageBox::Result _r) { r = _r; });
		CHECK(spinUntil([&] { return r.has_value(); }) && *r == MessageBox::Result::No);

		// ok/cancel: Cancel maps to No (== Cancel)
		r.reset(); g_press = 1;
		MessageBox::showOkCancel(MessageBox::Icon::Warning, "W", "Overwrite?", [&](MessageBox::Result _r) { r = _r; });
		CHECK(spinUntil([&] { return r.has_value(); }) && *r == MessageBox::Result::Cancel);
		CHECK(g_presented.back().request.style == pulp::platform::AlertStyle::warning);

		// ok with a callback, and a notice with its own button text
		bool ok = false;
		g_press = 0;
		MessageBox::showOk(MessageBox::Icon::Info, "I", "Done", [&] { ok = true; });
		CHECK(spinUntil([&] { return ok; }));
		ok = false;
		MessageBox::showNotice(MessageBox::Icon::Info, "Legal", "Text", "I agree", [&] { ok = true; });
		CHECK(spinUntil([&] { return ok; }) && g_presented.back().titles.size() == 1 && g_presented.back().titles[0] == "I agree");
	}

	// a notice is accepted only when its button is pressed: an alert the platform could not show (no window yet, or one
	// already showing a sheet) or any other answer leaves the legal disclaimer unseen
	void testNoticeAccepted()
	{
		using pulp::platform::AlertResult;
		CHECK(genericUI::pulpMessageBox::noticeAccepted(AlertResult::ok));
		CHECK(!genericUI::pulpMessageBox::noticeAccepted(AlertResult::unavailable));
		CHECK(!genericUI::pulpMessageBox::noticeAccepted(AlertResult::cancel));
		CHECK(!genericUI::pulpMessageBox::noticeAccepted(AlertResult::no));
	}

	void testFileDialogs()
	{
		std::optional<pulp::platform::FileDialog::OpenRequest> lastOpen;
		std::optional<pulp::platform::FileDialog::SaveRequest> lastSave;
		std::function<void(std::vector<std::string>)> pendingOpen;
		pulp::platform::FileDialog::AsyncBackend backend;
		backend.open = [&](const pulp::platform::FileDialog::OpenRequest& _r, std::function<void(std::vector<std::string>)> _done) { lastOpen = _r; pendingOpen = std::move(_done); };
		backend.save = [&](const pulp::platform::FileDialog::SaveRequest& _r, std::function<void(std::optional<std::string>)> _done) { lastSave = _r; _done(std::string("/tmp/out.syx")); };
		backend.cancel = [&] { if (pendingOpen) { auto d = std::move(pendingOpen); pendingOpen = {}; d({}); } };
		genericUI::pulpMessageBox::TestDialogs dialogs(presentAndPress, backend);

		using F = MessageBox::FileFlags;
		MessageBox::FileDialogDesc d;
		d.title = "Import";
		d.patterns = "*.syx,*.mid";
		d.initialPath = "/tmp";
		d.flags = F::Open | F::CanSelectDirectories | F::CanSelectMultipleItems;
		std::vector<std::string> got; bool called = false;
		auto dialog = MessageBox::showFileDialog(d, [&](const std::vector<std::string>& _f) { got = _f; called = true; });
		CHECK(lastOpen && lastOpen->choose_directories && lastOpen->multiple && !lastOpen->choose_files);
		CHECK(lastOpen && lastOpen->filters.size() == 1 && lastOpen->filters[0].extensions == "syx;mid" && lastOpen->default_path == "/tmp");
		pendingOpen({"/tmp/a.syx", "/tmp/b.mid"});
		CHECK(spinUntil([&] { return called; }) && got.size() == 2);

		// destroying the dialog cancels it without the callback
		called = false;
		dialog = MessageBox::showFileDialog(d, [&](const std::vector<std::string>&) { called = true; });
		dialog.reset();
		spinFor(0.2);
		CHECK(!called);

		d.flags = F::Save | F::CanSelectFiles;
		got.clear(); called = false;
		dialog = MessageBox::showFileDialog(d, [&](const std::vector<std::string>& _f) { got = _f; called = true; });
		CHECK(spinUntil([&] { return called; }) && got.size() == 1 && got[0] == "/tmp/out.syx" && lastSave && lastSave->title == "Import");
	}

	void testHeadlessStoreUnchanged()
	{
		// the headless path is upstream's own (messageBox.cpp, compiled unchanged): recorded, answered by id
		MessageBox::setHeadless(true);
		std::optional<MessageBox::Result> r;
		MessageBox::showYesNo(MessageBox::Icon::Question, "Headless", "?", [&](MessageBox::Result _r) { r = _r; });
		const auto dialogs = MessageBox::getDialogs();
		CHECK(!dialogs.empty() && dialogs.back().header == "Headless" && dialogs.back().open);
		CHECK(MessageBox::answer(dialogs.back().id, MessageBox::Result::Yes) && r && *r == MessageBox::Result::Yes);
		MessageBox::setHeadless(false);
	}

	// --trip-<what>: the guard must stop a real reveal, file dialog or alert (ctest expects the TEST GUARD line)
	int trip(const std::string& _what)
	{
		if (!genericUI::pulpMessageBox::isTestGuardEnabled())
		{
			std::printf("the test guard is not enabled in this binary\n");
			return 1;
		}
		if (_what == "reveal")
			MessageBox::revealInFileManager("/tmp");
		else if (_what == "alert")
			MessageBox::showOk(MessageBox::Icon::Info, "guard", "an alert with no test presenter");
		else if (_what == "file")
		{
			MessageBox::FileDialogDesc d;
			d.title = "guard";
			d.flags = MessageBox::FileFlags::Open | MessageBox::FileFlags::CanSelectFiles;
			auto dialog = MessageBox::showFileDialog(d, [](const std::vector<std::string>&) {});
		}
		std::printf("NOT STOPPED: the real %s was reached\n", _what.c_str());
		return 1;
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc > 1 && std::string(_argv[1]).rfind("--trip-", 0) == 0)
		return trip(std::string(_argv[1]).substr(7));

	CHECK(genericUI::pulpMessageBox::isTestGuardEnabled());
	testPatterns();
	testDefaultParent();
	testAlerts();
	testNoticeAccepted();
	testFileDialogs();
	testHeadlessStoreUnchanged();
	std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
