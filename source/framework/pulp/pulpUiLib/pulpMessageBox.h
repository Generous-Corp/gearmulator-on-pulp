#pragma once

// The Pulp frontend's side of genericUI::MessageBox (messageBoxPulp.cpp), and what an
// editor needs to give it.

#include "juceUiLib/messageBox.h"

#include <pulp/platform/alert.hpp>
#include <pulp/platform/file_dialog.hpp>

#include <functional>
#include <optional>
#include <string>

namespace genericUI::pulpMessageBox
{
	// While an editor is open it registers its native view (an NSView* on macOS) as the
	// parent of dialogs that name none. Upstream code shows several dialogs without a parent
	// (yes/no, ok/cancel, notices, file dialogs); on Pulp's platform layer an alert needs a
	// window, so they go to the most recently registered open editor. Main thread only.
	class DefaultParent
	{
	public:
		explicit DefaultParent(MessageBox::Parent _view);
		~DefaultParent();
		DefaultParent(const DefaultParent&) = delete;
		DefaultParent& operator = (const DefaultParent&) = delete;
	private:
		MessageBox::Parent m_view;
	};

	// The parent a dialog with _requested == nullptr would use (for tests).
	MessageBox::Parent resolveParent(MessageBox::Parent _requested);

	// ---- The test guard. A test binary must never reach the real platform: a Finder reveal, a file dialog or an
	// alert window would appear on the desk of whoever runs it. gmPulpTestGuard (linked into every Pulp-lane test
	// executable, which configure checks) enables the guard at startup. With it on, a real reveal, a real file
	// dialog or a real alert ends the binary (exit code 70) with "TEST GUARD: ..." on stderr. A test that shows dialogs
	// answers them through TestDialogs, or runs MessageBox headless (dialogs and reveals are then recorded).
	void enableTestGuard();
	bool isTestGuardEnabled();

	// Installs a test presenter for alerts and, if given, a test backend for file dialogs, for its lifetime;
	// under the guard these are the only way a dialog may be shown
	class TestDialogs
	{
	public:
		using Present = std::function<void(const pulp::platform::AlertRequest&, const pulp::platform::AlertButtonPlan&, std::function<void(long)>)>;
		explicit TestDialogs(Present _present, std::optional<pulp::platform::FileDialog::AsyncBackend> _files = std::nullopt);
		~TestDialogs();
		TestDialogs(const TestDialogs&) = delete;
		TestDialogs& operator = (const TestDialogs&) = delete;
	private:
		bool m_files = false;
	};

	// "*.syx,*.mid" -> "syx;mid" (the extension list of a Pulp file filter). Empty for no
	// pattern or a match-all pattern ("*", "*.*").
	std::string toExtensionList(const std::string& _patterns);

	// Whether a notice's result is the user's acceptance (the legal disclaimer's "I Agree"): only a press of its button,
	// never an alert the platform could not show (no window yet, or one already showing a sheet)
	bool noticeAccepted(pulp::platform::AlertResult _result);
}
