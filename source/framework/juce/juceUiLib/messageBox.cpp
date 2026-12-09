#include "messageBox.h"
#include "messageBoxNative.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>


namespace genericUI
{
	namespace
	{
		// the dialogs recorded while headless
		struct Recorded
		{
			MessageBox::Dialog dialog;
			MessageBox::Callback onResult;
			MessageBox::FileCallback onFiles;
		};

		constexpr size_t g_maxClosed = 100;

		struct Store
		{
			std::mutex mutex;
			std::deque<Recorded> dialogs;
			uint32_t nextId = 1;
			bool headless = false;
			std::deque<std::string> revealed;
		};

		Store& store()
		{
			static Store s;
			return s;
		}

		uint32_t record(MessageBox::Dialog&& _dialog, MessageBox::Callback _onResult, MessageBox::FileCallback _onFiles)
		{
			auto& s = store();
			std::lock_guard lock(s.mutex);
			_dialog.id = s.nextId++;
			const auto id = _dialog.id;
			// a validation run can ask for each recorded dialog on stderr, so a missed alert is visible from outside
			if(const auto* env = std::getenv("GEARMULATOR_HEADLESS_DIALOGS_LOG"); env && *env && *env != '0')
				std::fprintf(stderr, "MessageBox (headless): recorded dialog %u: %s\n", id, _dialog.header.c_str());
			s.dialogs.push_back({std::move(_dialog), std::move(_onResult), std::move(_onFiles)});

			size_t closed = 0;
			for(const auto& d : s.dialogs)
				closed += d.dialog.open ? 0 : 1;
			for(auto it = s.dialogs.begin(); closed > g_maxClosed && it != s.dialogs.end();)
			{
				if(it->dialog.open)
				{
					++it;
					continue;
				}
				it = s.dialogs.erase(it);
				--closed;
			}
			return id;
		}

		void recordBox(const MessageBox::Type _type, const MessageBox::Icon _icon, const std::string& _header, const std::string& _message, MessageBox::Callback _callback, const std::string& _button = {})
		{
			MessageBox::Dialog d;
			d.type = _type;
			d.icon = _icon;
			d.header = _header;
			d.message = _message;
			d.button = _button;
			record(std::move(d), std::move(_callback), {});
		}

		MessageBox::Callback toResultCallback(std::function<void()> _callback)
		{
			return [callback = std::move(_callback)](MessageBox::Result)
			{
				if(callback)
					callback();
			};
		}

		const char* toString(const MessageBox::Result _result, const MessageBox::Type _type)
		{
			const bool yes = _result == MessageBox::Result::Yes;
			switch(_type)
			{
			case MessageBox::Type::YesNo:		return yes ? "yes" : "no";
			case MessageBox::Type::OkCancel:	return yes ? "ok" : "cancel";
			default:							return "ok";
			}
		}
	}

	MessageBox::FileDialog::~FileDialog()
	{
		if(!m_id)
			return;

		// the owner is gone, so is the callback's
		auto& s = store();
		std::lock_guard lock(s.mutex);
		for(auto& d : s.dialogs)
		{
			if(d.dialog.id != m_id || !d.dialog.open)
				continue;
			d.dialog.open = false;
			d.dialog.answer = "closed by its owner";
			d.onFiles = {};
		}
	}

	void MessageBox::showYesNo(const Icon _icon, const std::string& _header, const std::string& _message, Callback _callback)
	{
		if(isHeadless())
			return recordBox(Type::YesNo, _icon, _header, _message, std::move(_callback));

		messageBoxNative::showYesNo(_icon, _header, _message, std::move(_callback));
	}

	void MessageBox::showOkCancel(const Icon _icon, const std::string& _header, const std::string& _message, Callback _callback)
	{
		if(isHeadless())
			return recordBox(Type::OkCancel, _icon, _header, _message, std::move(_callback));

		messageBoxNative::showOkCancel(_icon, _header, _message, std::move(_callback));
	}

	void MessageBox::showOk(const Icon _icon, const std::string& _header, const std::string& _message, const Parent _parent/* = nullptr*/)
	{
		if(isHeadless())
			return recordBox(Type::Ok, _icon, _header, _message, {});

		messageBoxNative::showOk(_icon, _header, _message, _parent, {});
	}

	void MessageBox::showOk(Icon _icon, const std::string& _header, const std::string& _message, const Parent _parent, std::function<void()> _callback)
	{
		if(isHeadless())
			return recordBox(Type::Ok, _icon, _header, _message, toResultCallback(std::move(_callback)));

		messageBoxNative::showOk(_icon, _header, _message, _parent, std::move(_callback));
	}

	void MessageBox::showOk(Icon _icon, const std::string& _header, const std::string& _message, std::function<void()> _callback)
	{
		return showOk(_icon, _header, _message, nullptr, std::move(_callback));
	}

	void MessageBox::showNotice(const Icon _icon, const std::string& _header, const std::string& _message, const std::string& _button, std::function<void()> _callback)
	{
		if(isHeadless())
			return recordBox(Type::Ok, _icon, _header, _message, toResultCallback(std::move(_callback)), _button);

		messageBoxNative::showNotice(_icon, _header, _message, _button, std::move(_callback));
	}

	std::unique_ptr<MessageBox::FileDialog> MessageBox::showFileDialog(const FileDialogDesc& _desc, FileCallback _callback)
	{
		std::unique_ptr<FileDialog> dialog(new FileDialog());

		if(isHeadless())
		{
			Dialog d;
			d.type = Type::File;
			d.header = _desc.title;
			d.file = _desc;
			dialog->m_id = record(std::move(d), {}, std::move(_callback));
			return dialog;
		}

		dialog->m_native = messageBoxNative::showFileDialog(_desc, std::move(_callback));
		return dialog;
	}

	void MessageBox::revealInFileManager(const std::string& _path)
	{
		if(isHeadless())
		{
			auto& s = store();
			std::lock_guard lock(s.mutex);
			s.revealed.push_back(_path);
			if(s.revealed.size() > g_maxClosed)
				s.revealed.pop_front();
			return;
		}
		messageBoxNative::revealInFileManager(_path);
	}

	std::vector<std::string> MessageBox::getRevealedPaths()
	{
		auto& s = store();
		std::lock_guard lock(s.mutex);
		return {s.revealed.begin(), s.revealed.end()};
	}

	bool MessageBox::isHeadless()
	{
		if(isHeadlessHost())
			return true;
		if(const auto* env = std::getenv("GEARMULATOR_HEADLESS_DIALOGS"); env && *env && *env != '0')
			return true;
		auto& s = store();
		std::lock_guard lock(s.mutex);
		return s.headless;
	}

	void MessageBox::setHeadless(const bool _headless)
	{
		auto& s = store();
		std::lock_guard lock(s.mutex);
		s.headless = _headless;
	}

	bool MessageBox::isHeadlessHost()
	{
		return messageBoxNative::isHeadlessHost();
	}

	std::vector<MessageBox::Dialog> MessageBox::getDialogs()
	{
		auto& s = store();
		std::lock_guard lock(s.mutex);
		std::vector<Dialog> result;
		for(const auto& d : s.dialogs)
			result.push_back(d.dialog);
		return result;
	}

	bool MessageBox::answer(const uint32_t _id, const Result _result)
	{
		Callback callback;
		{
			auto& s = store();
			std::lock_guard lock(s.mutex);
			auto it = std::find_if(s.dialogs.begin(), s.dialogs.end(), [&](const Recorded& _d) { return _d.dialog.id == _id; });
			if(it == s.dialogs.end() || !it->dialog.open || it->dialog.type == Type::File)
				return false;
			it->dialog.open = false;
			it->dialog.answer = toString(_result, it->dialog.type);
			callback = std::move(it->onResult);
		}
		if(callback)
			callback(_result);
		return true;
	}

	bool MessageBox::answer(const uint32_t _id, const std::vector<std::string>& _files)
	{
		FileCallback callback;
		{
			auto& s = store();
			std::lock_guard lock(s.mutex);
			auto it = std::find_if(s.dialogs.begin(), s.dialogs.end(), [&](const Recorded& _d) { return _d.dialog.id == _id; });
			if(it == s.dialogs.end() || !it->dialog.open || it->dialog.type != Type::File)
				return false;
			it->dialog.open = false;
			for(const auto& f : _files)
				it->dialog.answer += (it->dialog.answer.empty() ? "" : "\n") + f;
			if(_files.empty())
				it->dialog.answer = "cancel";
			callback = std::move(it->onFiles);
		}
		if(callback)
			callback(_files);
		return true;
	}
}
