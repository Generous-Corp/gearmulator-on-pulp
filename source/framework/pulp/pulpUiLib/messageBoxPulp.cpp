// genericUI::messageBoxNative on Pulp's platform layer: asynchronous alerts (show_alert_async)
// and file dialogs (FileDialog::open_async / save_async), parented to an editor's view.
//
// An alert needs a window. A dialog that names no parent goes to the editor registered as
// pulpMessageBox::DefaultParent; with no editor open there is none, the platform reports the
// alert unavailable, and the callback runs with the negative answer (No / Cancel) so the
// caller's flow still ends. That case is logged; the original shows a free-standing box.

#include "juceUiLib/messageBoxNative.h"
#include "pulpMessageBox.h"

#include <pulp/platform/alert.hpp>
#include <pulp/platform/file_dialog.hpp>
#include <pulp/platform/main_thread.hpp>
#include <pulp/platform/reveal_in_file_manager.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

namespace genericUI
{
	namespace
	{
		// one scope for the dialogs of this binary; destroying it at unload closes them
		pulp::platform::MainThreadScope& scope()
		{
			static pulp::platform::MainThreadScope s;
			return s;
		}

		std::vector<MessageBox::Parent>& openEditors()
		{
			static std::vector<MessageBox::Parent> v;
			return v;
		}

		pulp::platform::AlertStyle toStyle(const MessageBox::Icon _icon)
		{
			switch (_icon)
			{
			case MessageBox::Icon::Warning:	return pulp::platform::AlertStyle::warning;
			default:						return pulp::platform::AlertStyle::informational;
			}
		}

		bool g_testGuard = false;
		bool g_testPresenter = false;
		bool g_testFileBackend = false;

		[[noreturn]] void guardTripped(const char* _what, const std::string& _detail)
		{
			std::fprintf(stderr, "TEST GUARD: real %s called (%s). A test must answer dialogs through "
				"genericUI::pulpMessageBox::TestDialogs or run MessageBox headless.\n", _what, _detail.c_str());
			std::fflush(stderr);
			// exit at once, without unwinding into the code that called the platform; a signal would read as
			// a crash rather than as the guard
			std::_Exit(70);
		}

		void logUnavailable(const std::string& _header)
		{
			std::fprintf(stderr, "[pulp] message box \"%s\": no editor window to show it on\n", _header.c_str());
		}

		void showAlert(const MessageBox::Icon _icon, const std::string& _header, const std::string& _message, const MessageBox::Parent _parent,
			const pulp::platform::AlertButtons _buttons, std::vector<std::string> _labels, std::function<void(pulp::platform::AlertResult)> _done)
		{
			if (g_testGuard && !g_testPresenter)
				guardTripped("alert", _header);
			pulp::platform::AlertRequest r;
			r.title = _header;
			r.message = _message;
			r.buttons = _buttons;
			r.style = toStyle(_icon);
			r.button_labels = std::move(_labels);
			pulp::platform::show_alert_async(scope(), pulpMessageBox::resolveParent(_parent), std::move(r),
				[header = _header, done = std::move(_done)](const pulp::platform::AlertResult _result)
				{
					if (_result == pulp::platform::AlertResult::unavailable)
						logUnavailable(header);
					if (done)
						done(_result);
				});
		}

		MessageBox::Result toResult(const pulp::platform::AlertResult _r)
		{
			return _r == pulp::platform::AlertResult::yes || _r == pulp::platform::AlertResult::ok ? MessageBox::Result::Yes : MessageBox::Result::No;
		}

		// FileDialog's contract: destroying it cancels the dialog without its callback
		class PulpFileDialog final : public MessageBox::NativeFileDialog
		{
		public:
			explicit PulpFileDialog(std::shared_ptr<bool> _alive) : m_alive(std::move(_alive)) {}
			~PulpFileDialog() override
			{
				*m_alive = false;
				session.cancel();
			}
			pulp::platform::DialogSession session;
		private:
			std::shared_ptr<bool> m_alive;
		};
	}

	namespace pulpMessageBox
	{
		DefaultParent::DefaultParent(const MessageBox::Parent _view) : m_view(_view)
		{
			openEditors().push_back(_view);
		}

		DefaultParent::~DefaultParent()
		{
			auto& v = openEditors();
			if (const auto it = std::find(v.rbegin(), v.rend(), m_view); it != v.rend())
				v.erase(std::next(it).base());
		}

		void enableTestGuard() { g_testGuard = true; }
		bool isTestGuardEnabled() { return g_testGuard; }

		TestDialogs::TestDialogs(Present _present, std::optional<pulp::platform::FileDialog::AsyncBackend> _files)
		{
			pulp::platform::AlertPresenter p;
			p.present = std::move(_present);
			pulp::platform::set_alert_presenter(std::move(p));
			g_testPresenter = true;
			if (_files)
			{
				pulp::platform::FileDialog::set_async_backend(std::move(*_files));
				m_files = true;
				g_testFileBackend = true;
			}
		}

		TestDialogs::~TestDialogs()
		{
			pulp::platform::set_alert_presenter({});
			g_testPresenter = false;
			if (m_files)
			{
				pulp::platform::FileDialog::clear_async_backend();
				g_testFileBackend = false;
			}
		}

		MessageBox::Parent resolveParent(const MessageBox::Parent _requested)
		{
			if (_requested)
				return _requested;
			const auto& v = openEditors();
			return v.empty() ? nullptr : v.back();
		}

		bool noticeAccepted(const pulp::platform::AlertResult _result)
		{
			return _result == pulp::platform::AlertResult::ok;
		}

		std::string toExtensionList(const std::string& _patterns)
		{
			std::string out;
			size_t start = 0;
			while (start <= _patterns.size())
			{
				auto end = _patterns.find_first_of(",;", start);
				if (end == std::string::npos)
					end = _patterns.size();
				auto p = _patterns.substr(start, end - start);
				p.erase(0, p.find_first_not_of(" \t"));
				p.erase(p.find_last_not_of(" \t") + 1);
				if (p == "*" || p == "*.*")
					return {};
				if (p.rfind("*.", 0) == 0)
					p = p.substr(2);
				else if (!p.empty() && p[0] == '.')
					p = p.substr(1);
				if (!p.empty())
					out += (out.empty() ? "" : ";") + p;
				start = end + 1;
			}
			return out;
		}
	}

	namespace messageBoxNative
	{
		void showYesNo(const MessageBox::Icon _icon, const std::string& _header, const std::string& _message, MessageBox::Callback _callback)
		{
			showAlert(_icon, _header, _message, nullptr, pulp::platform::AlertButtons::yes_no, {},
				[cb = std::move(_callback)](const pulp::platform::AlertResult _r) { if (cb) cb(toResult(_r)); });
		}

		void showOkCancel(const MessageBox::Icon _icon, const std::string& _header, const std::string& _message, MessageBox::Callback _callback)
		{
			showAlert(_icon, _header, _message, nullptr, pulp::platform::AlertButtons::ok_cancel, {},
				[cb = std::move(_callback)](const pulp::platform::AlertResult _r) { if (cb) cb(toResult(_r)); });
		}

		void showOk(const MessageBox::Icon _icon, const std::string& _header, const std::string& _message, const MessageBox::Parent _parent, std::function<void()> _callback)
		{
			showAlert(_icon, _header, _message, _parent, pulp::platform::AlertButtons::ok, {},
				[cb = std::move(_callback)](pulp::platform::AlertResult) { if (cb) cb(); });
		}

		void showNotice(const MessageBox::Icon _icon, const std::string& _header, const std::string& _message, const std::string& _button, std::function<void()> _callback)
		{
			// the callback is the user's acceptance (the legal disclaimer's "I Agree"): only a press of the button counts,
			// never an alert the platform could not show (no window yet, or one already showing a sheet)
			showAlert(_icon, _header, _message, nullptr, pulp::platform::AlertButtons::ok, {_button},
				[cb = std::move(_callback)](const pulp::platform::AlertResult _r) { if (cb && pulpMessageBox::noticeAccepted(_r)) cb(); });
		}

		std::unique_ptr<MessageBox::NativeFileDialog> showFileDialog(const MessageBox::FileDialogDesc& _desc, MessageBox::FileCallback _callback)
		{
			if (g_testGuard && !g_testFileBackend)
				guardTripped("file dialog", _desc.title);
			using F = MessageBox::FileFlags;
			auto alive = std::make_shared<bool>(true);
			auto dialog = std::make_unique<PulpFileDialog>(alive);
			std::vector<pulp::platform::FileFilter> filters;
			if (const auto ext = pulpMessageBox::toExtensionList(_desc.patterns); !ext.empty())
				filters.push_back({_desc.patterns, ext});
			const auto parent = pulpMessageBox::resolveParent(nullptr);

			if (hasFlag(_desc.flags, F::Save))
			{
				pulp::platform::FileDialog::SaveRequest r;
				r.title = _desc.title;
				r.filters = std::move(filters);
				r.default_path = _desc.initialPath;
				dialog->session = pulp::platform::FileDialog::save_async(scope(), parent, std::move(r),
					[alive, cb = std::move(_callback)](std::optional<std::string> _file)
					{
						if (!*alive || !cb)
							return;
						cb(_file ? std::vector<std::string>{*_file} : std::vector<std::string>{});
					});
			}
			else
			{
				pulp::platform::FileDialog::OpenRequest r;
				r.title = _desc.title;
				r.filters = std::move(filters);
				r.default_path = _desc.initialPath;
				r.choose_files = hasFlag(_desc.flags, F::CanSelectFiles) || !hasFlag(_desc.flags, F::CanSelectDirectories);
				r.choose_directories = hasFlag(_desc.flags, F::CanSelectDirectories);
				r.multiple = hasFlag(_desc.flags, F::CanSelectMultipleItems);
				dialog->session = pulp::platform::FileDialog::open_async(scope(), parent, std::move(r),
					[alive, cb = std::move(_callback)](std::vector<std::string> _files)
					{
						if (*alive && cb)
							cb(_files);
					});
			}
			return dialog;
		}

		void revealInFileManager(const std::string& _path)
		{
			if (g_testGuard)
				guardTripped("revealInFileManager", _path);
			const auto outcome = pulp::platform::reveal_in_file_manager(_path);
			if (outcome != pulp::platform::RevealOutcome::revealed && outcome != pulp::platform::RevealOutcome::opened_containing_folder)
				std::fprintf(stderr, "[pulp] could not show %s in the file manager\n", _path.c_str());
		}

		bool isHeadlessHost()
		{
			// no plug-in validation helper of the Pulp formats opens editors or dialogs; a
			// session without a window server is caught by the platform (alerts unavailable)
			return false;
		}
	}
}
