#pragma once

#include <functional>
#include <memory>
#include <string>
#include <cstdint>
#include <vector>

namespace genericUI
{
	// Every native window of the framework goes through here: message boxes and file dialogs. Headless (isHeadless())
	// none opens. Each one is recorded instead and stays open until answer() closes it, which runs its callback, so an
	// automated client (the MCP server) can drive them without windows on the desktop
	class MessageBox
	{
	public:
		enum class Icon : uint8_t
		{
		    None,
		    Question,
		    Warning,
		    Info,
		};

		enum class Result : uint8_t
		{
			Yes = 0,
			No = 1,
			Ok = Yes,
			Cancel = No
		};

		enum class Type : uint8_t
		{
			Ok,
			YesNo,
			OkCancel,
			File,
		};

		// Options of a file dialog, combined with |
		enum class FileFlags : uint32_t
		{
			None = 0,
			Open = 1 << 0,
			Save = 1 << 1,
			CanSelectFiles = 1 << 2,
			CanSelectDirectories = 1 << 3,
			CanSelectMultipleItems = 1 << 4,
			WarnAboutOverwriting = 1 << 5,
		};

		// The window a message box belongs to. Opaque here; the frontend's implementation knows
		// what it holds (the JUCE frontend: a component pointer made with toMessageBoxParent()
		// from messageBoxJuce.h)
		using Parent = void*;

		// The frontend's file dialog, kept alive by a FileDialog
		class NativeFileDialog
		{
		public:
			virtual ~NativeFileDialog() = default;
		};

		using Callback = std::function<void(Result)>;
		using FileCallback = std::function<void(const std::vector<std::string>& _files)>;	// none: cancelled

		struct FileDialogDesc
		{
			std::string title;
			std::string initialPath;
			std::string patterns;		// "*.syx,*.mid"
			FileFlags flags = FileFlags::None;
		};

		// A file dialog, open as long as this exists. Destroying it cancels it without its callback
		class FileDialog
		{
		public:
			~FileDialog();
			FileDialog(const FileDialog&) = delete;
			FileDialog& operator = (const FileDialog&) = delete;

		private:
			friend class MessageBox;
			FileDialog() = default;

			std::unique_ptr<NativeFileDialog> m_native;
			uint32_t m_id = 0;	// recorded, while headless
		};

		struct Dialog
		{
			uint32_t id = 0;
			Type type = Type::Ok;
			Icon icon = Icon::None;
			std::string header;			// a file dialog: its title
			std::string message;
			std::string button;			// the text of an Ok button that has its own
			FileDialogDesc file;
			bool open = true;
			std::string answer;			// what closed it: ok, yes, no, cancel, or the files, one per line
		};

		static void showYesNo(Icon _icon, const std::string& _header, const std::string& _message, Callback _callback);
		static void showOkCancel(Icon _icon, const std::string& _header, const std::string& _message, Callback _callback);
		static void showOk(Icon _icon, const std::string& _header, const std::string& _message, Parent _parent = nullptr);
		static void showOk(Icon _icon, const std::string& _header, const std::string& _message, Parent _parent, std::function<void()> _callback);
		static void showOk(Icon _icon, const std::string& _header, const std::string& _message, std::function<void()> _callback);

		// one button with a text of its own, the legal disclaimer for example
		static void showNotice(Icon _icon, const std::string& _header, const std::string& _message, const std::string& _button, std::function<void()> _callback);

		static std::unique_ptr<FileDialog> showFileDialog(const FileDialogDesc& _desc, FileCallback _callback);

		// shows a file or folder in the system file manager (Finder, Explorer). While headless it only records the path
		static void revealInFileManager(const std::string& _path);
		// the paths revealed while headless, oldest first (the last 100)
		static std::vector<std::string> getRevealedPaths();

		// no windows: the host cannot show any (isHeadlessHost()), the environment variable GEARMULATOR_HEADLESS_DIALOGS
		// is set or setHeadless(true) was called
		static bool isHeadless();
		static void setHeadless(bool _headless);

		// a host without desktop, or a build tool that loads the plugin to read its properties and crashes on a window
		static bool isHeadlessHost();

		// the dialogs recorded while headless: the open ones and the last ones closed
		static std::vector<Dialog> getDialogs();

		// closes an open dialog and runs its callback: a message box with a result, a file dialog with files (none =
		// cancel). False if there is no such open dialog or it is of the other kind
		static bool answer(uint32_t _id, Result _result);
		static bool answer(uint32_t _id, const std::vector<std::string>& _files);
	};

	constexpr MessageBox::FileFlags operator | (MessageBox::FileFlags _a, MessageBox::FileFlags _b)
	{
		return static_cast<MessageBox::FileFlags>(static_cast<uint32_t>(_a) | static_cast<uint32_t>(_b));
	}

	constexpr bool hasFlag(MessageBox::FileFlags _flags, MessageBox::FileFlags _flag)
	{
		return (static_cast<uint32_t>(_flags) & static_cast<uint32_t>(_flag)) != 0;
	}
}
