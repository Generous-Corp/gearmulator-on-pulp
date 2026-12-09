#include "nodal_dialogs.hpp"

#include <deque>
#include <mutex>
#include <sstream>

#include <pulp/events/main_thread_dispatcher.hpp>
#include <pulp/platform/file_dialog.hpp>

#if defined(__APPLE__)
#include "nodal_native_dialogs.hpp"
#endif

namespace pulp_importer_native_nodal::dialogs {
namespace {

struct Recorded {
  uint32_t id = 0;
  Type type = Type::Ok;
  bool open = true;
  std::string header, message, answer;
  FileDesc file;
  std::function<void(bool)> onResult;
  std::function<void(const std::vector<std::string>&)> onFiles;
};

struct Store {
  std::mutex mutex;
  std::deque<Recorded> dialogs;
  uint32_t nextId = 1;
  bool headless = false;
};

Store& store() {
  static Store s;
  return s;
}

constexpr size_t kMaxClosed = 100;

void trim(Store& s) {
  size_t closed = 0;
  for (const auto& d : s.dialogs) closed += d.open ? 0 : 1;
  while (closed > kMaxClosed && !s.dialogs.empty() && !s.dialogs.front().open) {
    s.dialogs.pop_front();
    --closed;
  }
}

std::string json(const std::string& v) {
  std::string r = "\"";
  for (const auto c : v) {
    switch (c) {
      case '"': r += "\\\""; break;
      case '\\': r += "\\\\"; break;
      case '\n': r += "\\n"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); r += b; }
        else r += c;
    }
  }
  return r + "\"";
}

// runs `fn` from the main thread's run loop, outside any RmlUi event in progress
void later(std::function<void()> fn) {
  if (!pulp::events::MainThreadDispatcher::call_async(fn)) fn();
}

std::string extension_of(const std::string& patterns) {
  const auto dot = patterns.rfind('.');
  return dot == std::string::npos ? std::string() : patterns.substr(dot + 1);
}

}  // namespace

void set_headless(const bool headless) {
  std::scoped_lock lock(store().mutex);
  store().headless = headless;
}

bool headless() {
  std::scoped_lock lock(store().mutex);
  return store().headless;
}

void show_message(const Type type, const std::string& header, const std::string& message, std::function<void(bool)> done) {
  if (headless()) {
    auto& s = store();
    std::scoped_lock lock(s.mutex);
    Recorded r;
    r.id = s.nextId++;
    r.type = type;
    r.header = header;
    r.message = message;
    r.onResult = std::move(done);
    s.dialogs.push_back(std::move(r));
    trim(s);
    return;
  }
  later([type, header, message, done = std::move(done)] {
#if defined(__APPLE__)
    const auto yes = native_dialogs::message(type == Type::Ok ? 0 : type == Type::YesNo ? 1 : 2, header, message);
#else
    const auto yes = false;  // no plug-in message box on this platform yet
#endif
    if (done) done(yes);
  });
}

void show_file(const FileDesc& desc, std::function<void(const std::vector<std::string>&)> done) {
  if (headless()) {
    auto& s = store();
    std::scoped_lock lock(s.mutex);
    Recorded r;
    r.id = s.nextId++;
    r.type = Type::File;
    r.header = desc.title;
    r.file = desc;
    r.onFiles = std::move(done);
    s.dialogs.push_back(std::move(r));
    trim(s);
    return;
  }
  later([desc, done = std::move(done)] {
    std::vector<std::string> files;
    std::vector<pulp::platform::FileFilter> filters;
    if (const auto ext = extension_of(desc.patterns); !ext.empty()) filters.push_back({ext, ext});
    if (desc.save) {
      if (const auto f = pulp::platform::FileDialog::save_file(desc.title, filters, desc.initialPath)) files.push_back(*f);
    } else if (desc.folders) {
#if defined(__APPLE__)
      files = native_dialogs::choose_folders(desc.title, desc.initialPath, desc.multiple);
#else
      if (const auto f = pulp::platform::FileDialog::choose_folder(desc.title, desc.initialPath)) files.push_back(*f);
#endif
    } else if (desc.multiple) {
      files = pulp::platform::FileDialog::open_files(desc.title, filters, desc.initialPath);
    } else if (const auto f = pulp::platform::FileDialog::open_file(desc.title, filters, desc.initialPath)) {
      files.push_back(*f);
    }
    if (done) done(files);
  });
}

void reveal(const std::string& path) {
  if (headless()) return;
#if defined(__APPLE__)
  native_dialogs::reveal(path);
#endif
}

std::string to_json() {
  auto& s = store();
  std::scoped_lock lock(s.mutex);
  std::string out = "[";
  bool first = true;
  for (const auto& d : s.dialogs) {
    const char* type = d.type == Type::Ok ? "ok" : d.type == Type::YesNo ? "yesNo" : d.type == Type::OkCancel ? "okCancel" : "file";
    out += std::string(first ? "" : ",") + "{\"id\":" + std::to_string(d.id) + ",\"type\":\"" + type +
           "\",\"open\":" + (d.open ? "true" : "false") + ",\"header\":" + json(d.header);
    if (d.type == Type::File)
      out += ",\"initialPath\":" + json(d.file.initialPath) + ",\"patterns\":" + json(d.file.patterns) +
             ",\"save\":" + (d.file.save ? "true" : "false") + ",\"folders\":" + (d.file.folders ? "true" : "false") +
             ",\"multiple\":" + (d.file.multiple ? "true" : "false");
    else
      out += ",\"message\":" + json(d.message);
    if (!d.open) out += ",\"answer\":" + json(d.answer);
    out += "}";
    first = false;
  }
  return out + "]";
}

bool answer(const uint32_t id, const bool yes) {
  std::function<void(bool)> cb;
  {
    auto& s = store();
    std::scoped_lock lock(s.mutex);
    for (auto& d : s.dialogs) {
      if (d.id != id || !d.open || d.type == Type::File) continue;
      d.open = false;
      d.answer = d.type == Type::YesNo ? (yes ? "yes" : "no") : d.type == Type::OkCancel ? (yes ? "ok" : "cancel") : "ok";
      cb = std::move(d.onResult);
      break;
    }
  }
  if (!cb) return false;
  cb(yes);
  return true;
}

bool answer_files(const uint32_t id, const std::vector<std::string>& files) {
  std::function<void(const std::vector<std::string>&)> cb;
  bool found = false;
  {
    auto& s = store();
    std::scoped_lock lock(s.mutex);
    for (auto& d : s.dialogs) {
      if (d.id != id || !d.open || d.type != Type::File) continue;
      d.open = false;
      std::string a;
      for (const auto& f : files) a += (a.empty() ? "" : "\n") + f;
      d.answer = a;
      cb = std::move(d.onFiles);
      found = true;
      break;
    }
  }
  if (!found) return false;
  if (cb) cb(files);
  return true;
}

}  // namespace pulp_importer_native_nodal::dialogs
