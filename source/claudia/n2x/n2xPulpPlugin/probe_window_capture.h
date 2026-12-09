// In-process window capture for the AU probes: pixels come from the editor's own render, never from the window server, so no
// probe can raise a Screen Recording prompt.
//
//   probe_capture::set_library(handle)   the dlopen handle of the plug-in under test, set once after it is loaded
//   probe_capture::window_image(window)  the window's content as a CGImage the caller releases (null on failure)
//
// A plug-in built with GM_PULP_EDITOR_TEST_HOOKS=ON exports gmTestEditorCapture(path): the editor's renderer reads its next frame
// back and writes a PNG, which this reads and deletes. A plug-in without that entry point (the original, drawn by AppKit) is
// captured from its own view hierarchy with -cacheDisplayInRect:. The first path runs the main run loop while it waits for the
// frame; call from the main thread (other threads are forwarded to it, so the main thread must be running its run loop).
#pragma once

#import <Cocoa/Cocoa.h>
#import <ImageIO/ImageIO.h>

#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>

namespace probe_capture {

inline void*& library() { static void* handle = nullptr; return handle; }
inline void set_library(void* handle) { library() = handle; }

// Decoded from the file's bytes held in memory: a CGImage made from a file URL decodes lazily from the file, which the caller deletes
// right after, and then reads back blank.
inline CGImageRef image_from_file(const std::string& path) {
  NSData* bytes = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:path.c_str()]];
  if (!bytes.length) return nullptr;
  CGImageSourceRef source = CGImageSourceCreateWithData(static_cast<CFDataRef>(bytes), nullptr);
  if (!source) return nullptr;
  CGImageRef image = CGImageSourceGetStatus(source) == kCGImageStatusComplete && CGImageSourceGetCount(source) > 0 ?
      CGImageSourceCreateImageAtIndex(source, 0, nullptr) : nullptr;
  CFRelease(source);
  return image;
}

inline CGImageRef hook_image() {
  using Capture = int (*)(const char*);
  void* handle = library();
  auto hook = handle ? reinterpret_cast<Capture>(dlsym(handle, "gmTestEditorCapture")) : nullptr;
  if (!hook) return nullptr;
  static std::atomic<unsigned> counter{0};
  const std::string path = std::string(NSTemporaryDirectory().UTF8String) + "probe-capture-" +
      std::to_string(getpid()) + "-" + std::to_string(counter++) + ".png";
  unlink(path.c_str());
  if (!hook(path.c_str())) return nullptr;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  CGImageRef image = nullptr;
  while (!image && std::chrono::steady_clock::now() < deadline) {
    [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
    if (access(path.c_str(), R_OK) == 0) image = image_from_file(path);
  }
  unlink(path.c_str());
  return image;
}

inline CGImageRef view_image(NSWindow* window) {
  NSView* view = window.contentView;
  if (!view) return nullptr;
  NSBitmapImageRep* rep = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
  if (!rep) return nullptr;
  [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
  return CGImageRetain(rep.CGImage);
}

inline CGImageRef window_image_on_main(NSWindow* window) {
  if (CGImageRef image = hook_image()) return image;
  if (library() && dlsym(library(), "gmTestEditorCapture")) return nullptr;  // the hook exists but gave no frame: do not fall back
  return view_image(window);
}

// view_only: capture the window's own view hierarchy even when the plug-in exports the editor hook (a fixture view the probe put
// in the window, such as a capture-orientation fiducial, is not the plug-in's editor).
inline CGImageRef window_image(NSWindow* window, bool view_only = false) {
  if ([NSThread isMainThread]) return view_only ? view_image(window) : window_image_on_main(window);
  __block CGImageRef image = nullptr;
  dispatch_sync(dispatch_get_main_queue(), ^{ image = view_only ? view_image(window) : window_image_on_main(window); });
  return image;
}

}  // namespace probe_capture
