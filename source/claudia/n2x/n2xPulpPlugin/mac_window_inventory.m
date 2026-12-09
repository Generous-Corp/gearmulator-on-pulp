#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

// Include hidden and elevated-layer floating editors. Presence is diagnostic,
// not proof of visible presentation; retain layer and visibility in the receipt.
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    char* end = NULL;
    errno = 0;
    long requested = strtol(argv[1], &end, 10);
    if (errno || end == argv[1] || *end || requested <= 0 || requested > INT_MAX) return 2;
    @autoreleasepool {
        CFArrayRef windows = CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID);
        if (!windows) return 3;
        for (NSDictionary* window in (__bridge NSArray*)windows) {
            if ([window[(id)kCGWindowOwnerPID] intValue] != requested) continue;
            CGRect bounds;
            if (!CGRectMakeWithDictionaryRepresentation(
                    (__bridge CFDictionaryRef)window[(id)kCGWindowBounds], &bounds)) continue;
            // Exclude menus and tiny utility windows, retaining real editors.
            if (bounds.size.width < 100 || bounds.size.height < 100) continue;
            printf("WINDOW pid=%ld id=%u layer=%d onscreen=%d x=%.0f y=%.0f w=%.0f h=%.0f\n",
                   requested, [window[(id)kCGWindowNumber] unsignedIntValue],
                   [window[(id)kCGWindowLayer] intValue],
                   [window[(id)kCGWindowIsOnscreen] boolValue],
                   bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height);
        }
        CFRelease(windows);
    }
    return 0;
}
