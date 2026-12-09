#include "nodal_native_dialogs.hpp"

#import <AppKit/AppKit.h>

namespace pulp_importer_native_nodal::native_dialogs {

bool message(const int kind, const std::string& header, const std::string& message) {
  @autoreleasepool {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = [NSString stringWithUTF8String:header.c_str()];
    alert.informativeText = [NSString stringWithUTF8String:message.c_str()];
    alert.alertStyle = kind == 0 ? NSAlertStyleInformational : NSAlertStyleWarning;
    if (kind == 1) {
      [alert addButtonWithTitle:@"Yes"];
      [alert addButtonWithTitle:@"No"];
    } else {
      [alert addButtonWithTitle:@"OK"];
      if (kind == 2) [alert addButtonWithTitle:@"Cancel"];
    }
    return [alert runModal] == NSAlertFirstButtonReturn;
  }
}

std::vector<std::string> choose_folders(const std::string& title, const std::string& initialPath, const bool multiple) {
  std::vector<std::string> result;
  @autoreleasepool {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.title = [NSString stringWithUTF8String:title.c_str()];
    panel.message = panel.title;
    panel.canChooseDirectories = YES;
    panel.canChooseFiles = NO;
    panel.canCreateDirectories = YES;
    panel.allowsMultipleSelection = multiple ? YES : NO;
    if (!initialPath.empty())
      panel.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:initialPath.c_str()] isDirectory:YES];
    if ([panel runModal] == NSModalResponseOK)
      for (NSURL* url in panel.URLs)
        if (url.fileURL) result.emplace_back(url.path.UTF8String);
  }
  return result;
}

void reveal(const std::string& path) {
  @autoreleasepool {
    NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
    [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[url]];
  }
}

}  // namespace pulp_importer_native_nodal::native_dialogs
