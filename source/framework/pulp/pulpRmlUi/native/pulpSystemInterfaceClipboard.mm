// Pulp counterpart of juceRmlUi/rmlSystemInterfaceJuce.cpp: the clipboard half of
// SystemInterface, on the general pasteboard.

#import <AppKit/AppKit.h>

#include "juceRmlUi/rmlSystemInterface.h"

namespace juceRmlUi
{
	void SystemInterface::SetClipboardText(const Rml::String& _text)
	{
		@autoreleasepool
		{
			NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
			[pasteboard clearContents];
			[pasteboard setString:[NSString stringWithUTF8String:_text.c_str()] forType:NSPasteboardTypeString];
		}
	}

	void SystemInterface::GetClipboardText(Rml::String& _text)
	{
		@autoreleasepool
		{
			NSString* string = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
			_text = string ? std::string(string.UTF8String) : std::string();
		}
	}
}
