#pragma once

#include "messageBox.h"

// The native windows behind MessageBox, implemented once per frontend: messageBoxJuce.cpp for
// the JUCE frontend. MessageBox calls these only when it is not headless; recording and
// answering headless dialogs stays in messageBox.cpp.

namespace genericUI::messageBoxNative
{
	void showYesNo(MessageBox::Icon _icon, const std::string& _header, const std::string& _message, MessageBox::Callback _callback);
	void showOkCancel(MessageBox::Icon _icon, const std::string& _header, const std::string& _message, MessageBox::Callback _callback);

	// _callback may be empty
	void showOk(MessageBox::Icon _icon, const std::string& _header, const std::string& _message, MessageBox::Parent _parent, std::function<void()> _callback);
	void showNotice(MessageBox::Icon _icon, const std::string& _header, const std::string& _message, const std::string& _button, std::function<void()> _callback);

	// The dialog stays open while the returned object exists
	std::unique_ptr<MessageBox::NativeFileDialog> showFileDialog(const MessageBox::FileDialogDesc& _desc, MessageBox::FileCallback _callback);

	void revealInFileManager(const std::string& _path);

	// A host without a desktop, or a tool that loads the plugin and must not get a window
	bool isHeadlessHost();
}
