#pragma once

// The product's global settings file, shared with the original plug-in:
// <documents>/The Usual Suspects/NodalRed2x/config/NodalRed2x.xml. The
// original keeps it as a framework PropertiesFile, one <VALUE name="..." val="..."/>
// per key under <PROPERTIES>. Both plug-ins read and write the same file, the
// way they share the patch database, so a scale chosen in one opens the other
// at the same size.
//
// Writing rules, because the file is not ours alone:
//  - the file is read again right before every write and only the one key
//    changes; every other line, unknown keys and values that hold XML stay as
//    they are, byte for byte;
//  - a file that does not parse is never written (the write fails and says
//    why); a missing file is created in the original's layout;
//  - the first write of a process copies the file to a backup beside it;
//  - the new text goes to a temporary file in the same folder that then
//    replaces the old one, so a reader never sees half a file.

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace pulp_importer_native_nodal {

inline constexpr std::string_view kNodalProductName = "NodalRed2x";

// <documents>/The Usual Suspects/NodalRed2x/, or TUS_DATA_FOLDER standing in for
// the documents folder, as for the patch manager and MIDI Learn.
inline std::filesystem::path nodal_product_data_folder() {
  std::filesystem::path root;
  if (const char* folder = std::getenv("TUS_DATA_FOLDER"); folder && *folder) {
    root = folder;
  } else {
    const char* home = std::getenv("HOME");
    root = std::filesystem::path(home ? home : ".") / "Documents";
  }
  return root / "The Usual Suspects" / std::string(kNodalProductName);
}

inline std::filesystem::path nodal_config_folder() { return nodal_product_data_folder() / "config"; }

// PULP_NODAL_CONFIG_PATH names the file directly (tests).
inline std::filesystem::path nodal_shared_config_path() {
  if (const char* path = std::getenv("PULP_NODAL_CONFIG_PATH"); path && *path) return path;
  return nodal_config_folder() / (std::string(kNodalProductName) + ".xml");
}

// ---- the file format --------------------------------------------------------

namespace nodal_config_detail {

inline void skip_space(std::string_view text, std::size_t& i) {
  while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) ++i;
}

inline bool is_name_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
         c == '-' || c == '.' || c == ':';
}

// Decodes the entities the framework writes (&amp; &quot; &lt; &gt; &apos; &#N; &#xN;).
inline std::optional<std::string> unescape(std::string_view in) {
  std::string out;
  out.reserve(in.size());
  for (std::size_t i = 0; i < in.size(); ++i) {
    if (in[i] != '&') {
      out += in[i];
      continue;
    }
    const auto end = in.find(';', i);
    if (end == std::string_view::npos) return std::nullopt;
    const auto entity = in.substr(i + 1, end - i - 1);
    if (entity == "amp") out += '&';
    else if (entity == "quot") out += '"';
    else if (entity == "lt") out += '<';
    else if (entity == "gt") out += '>';
    else if (entity == "apos") out += '\'';
    else if (entity.size() > 1 && entity[0] == '#') {
      const bool hex = entity[1] == 'x' || entity[1] == 'X';
      const std::string digits(entity.substr(hex ? 2 : 1));
      if (digits.empty()) return std::nullopt;
      char* stop = nullptr;
      const unsigned long cp = std::strtoul(digits.c_str(), &stop, hex ? 16 : 10);
      if (!stop || *stop != '\0' || cp > 0x10FFFF) return std::nullopt;
      // UTF-8
      if (cp < 0x80) out += static_cast<char>(cp);
      else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
      } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
      } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
      }
    } else {
      return std::nullopt;
    }
    i = end;
  }
  return out;
}

// Escapes an attribute value the way the original framework's XmlElement writes one: the five
// markup characters by name, control characters as numeric references.
inline std::string escape(std::string_view in) {
  std::string out;
  for (const char c : in) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '"': out += "&quot;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      default:
        if (static_cast<unsigned char>(c) < 32) out += "&#" + std::to_string(static_cast<int>(c)) + ";";
        else out += c;
    }
  }
  return out;
}

}  // namespace nodal_config_detail

// A parsed PropertiesFile that remembers where every value sits in the text,
// so a change rewrites only that value.
struct NodalPropertiesFile {
  struct Entry {
    std::string name;
    // the decoded val attribute; nothing for a value that holds XML
    std::optional<std::string> value;
    // where the raw val attribute's text sits (only for a val attribute)
    std::size_t value_begin = 0, value_end = 0;
  };
  std::string text;
  std::vector<Entry> entries;
  // where a new <VALUE/> goes: right before </PROPERTIES>, or the position of
  // a self-closing <PROPERTIES/> that has to open first
  std::size_t insert_at = 0;
  bool root_self_closing = false;

  const Entry* find(std::string_view name) const {
    for (const auto& e : entries)
      if (e.name == name) return &e;
    return nullptr;
  }

  // The file's text, or nothing when it is not a PropertiesFile this code
  // understands (then nothing may be written over it).
  static std::optional<NodalPropertiesFile> parse(std::string text) {
    using namespace nodal_config_detail;
    NodalPropertiesFile file;
    std::string_view t(text);
    std::size_t i = 0;
    // prolog: declaration, comments, whitespace
    for (;;) {
      skip_space(t, i);
      if (t.compare(i, 2, "<?") == 0) {
        const auto end = t.find("?>", i);
        if (end == std::string_view::npos) return std::nullopt;
        i = end + 2;
      } else if (t.compare(i, 4, "<!--") == 0) {
        const auto end = t.find("-->", i);
        if (end == std::string_view::npos) return std::nullopt;
        i = end + 3;
      } else {
        break;
      }
    }
    if (t.compare(i, 11, "<PROPERTIES") != 0) return std::nullopt;
    std::size_t j = i + 11;
    skip_space(t, j);
    if (t.compare(j, 2, "/>") == 0) {
      file.root_self_closing = true;
      file.insert_at = i;
      j += 2;
      skip_space(t, j);
      if (j != t.size()) return std::nullopt;
      file.text = std::move(text);
      return file;
    }
    if (j >= t.size() || t[j] != '>') return std::nullopt;
    i = j + 1;
    for (;;) {
      skip_space(t, i);
      if (t.compare(i, 4, "<!--") == 0) {
        const auto end = t.find("-->", i);
        if (end == std::string_view::npos) return std::nullopt;
        i = end + 3;
        continue;
      }
      if (t.compare(i, 13, "</PROPERTIES>") == 0) {
        // keep the indentation of the last line: insert at the start of the closing line
        std::size_t line = i;
        while (line > 0 && (t[line - 1] == ' ' || t[line - 1] == '\t')) --line;
        file.insert_at = line;
        i += 13;
        skip_space(t, i);
        if (i != t.size()) return std::nullopt;
        break;
      }
      if (t.compare(i, 6, "<VALUE") != 0 || i + 6 >= t.size() || is_name_char(t[i + 6])) return std::nullopt;
      std::size_t k = i + 6;
      Entry entry;
      bool have_name = false;
      bool self_closing = false;
      for (;;) {
        skip_space(t, k);
        if (t.compare(k, 2, "/>") == 0) {
          self_closing = true;
          k += 2;
          break;
        }
        if (k < t.size() && t[k] == '>') {
          ++k;
          break;
        }
        const auto name_begin = k;
        while (k < t.size() && is_name_char(t[k])) ++k;
        if (k == name_begin) return std::nullopt;
        const auto attribute = t.substr(name_begin, k - name_begin);
        skip_space(t, k);
        if (k >= t.size() || t[k] != '=') return std::nullopt;
        ++k;
        skip_space(t, k);
        if (k >= t.size() || (t[k] != '"' && t[k] != '\'')) return std::nullopt;
        const char quote = t[k++];
        const auto close = t.find(quote, k);
        if (close == std::string_view::npos) return std::nullopt;
        const auto raw = t.substr(k, close - k);
        if (raw.find('<') != std::string_view::npos) return std::nullopt;
        auto decoded = unescape(raw);
        if (!decoded) return std::nullopt;
        if (attribute == "name") {
          entry.name = *decoded;
          have_name = true;
        } else if (attribute == "val") {
          entry.value = std::move(*decoded);
          entry.value_begin = k;
          entry.value_end = close;
        }
        k = close + 1;
      }
      if (!have_name) return std::nullopt;
      if (!self_closing) {
        // a value that holds XML: skip its content, tags balanced
        int depth = 1;
        while (depth > 0) {
          const auto lt = t.find('<', k);
          if (lt == std::string_view::npos) return std::nullopt;
          if (t.compare(lt, 4, "<!--") == 0) {
            const auto end = t.find("-->", lt);
            if (end == std::string_view::npos) return std::nullopt;
            k = end + 3;
            continue;
          }
          if (t.compare(lt, 9, "<![CDATA[") == 0) {
            const auto end = t.find("]]>", lt);
            if (end == std::string_view::npos) return std::nullopt;
            k = end + 3;
            continue;
          }
          const auto gt = t.find('>', lt);
          if (gt == std::string_view::npos) return std::nullopt;
          if (t[lt + 1] == '/') --depth;
          else if (t[gt - 1] != '/') ++depth;
          k = gt + 1;
        }
        entry.value.reset();  // the val attribute does not describe an XML value
      }
      file.entries.push_back(std::move(entry));
      i = k;
    }
    file.text = std::move(text);
    return file;
  }

  // The text with `name` set to `value`: the existing val replaced in place,
  // or a new line in the original's layout. False for a value that holds XML.
  std::optional<std::string> with_value(std::string_view name, std::string_view value) const {
    using namespace nodal_config_detail;
    for (const auto& e : entries) {
      if (e.name != name) continue;
      if (!e.value || e.value_end <= e.value_begin) return std::nullopt;
      std::string out = text;
      out.replace(e.value_begin, e.value_end - e.value_begin, escape(value));
      return out;
    }
    // The framework ends lines with CRLF; follow whatever the file uses
    const std::string newline = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    const std::string line = "  <VALUE name=\"" + escape(name) + "\" val=\"" + escape(value) + "\"/>" + newline;
    std::string out = text;
    if (root_self_closing) {
      const auto end = out.find("/>", insert_at);
      out.replace(insert_at, end + 2 - insert_at, "<PROPERTIES>" + newline + line + "</PROPERTIES>");
      return out;
    }
    out.insert(insert_at, line);
    return out;
  }

  // A new file in the layout the original writes (the original framework's XmlElement, CRLF).
  static std::string empty_text() {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n\r\n<PROPERTIES>\r\n</PROPERTIES>\r\n";
  }
};

// ---- reading and writing ----------------------------------------------------

struct NodalSharedConfigLog {
  // the last reason a write was refused, for receipts and tests
  std::string last_error;
  // where this process put its backup, once it did
  std::filesystem::path backup;
};

inline NodalSharedConfigLog& nodal_shared_config_log() {
  static NodalSharedConfigLog log;
  return log;
}

inline std::mutex& nodal_shared_config_mutex() {
  static std::mutex mutex;
  return mutex;
}

inline std::optional<std::string> nodal_read_text_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

// A value of the shared file, or nothing when the file or the key is absent,
// the file does not parse, or the key holds XML.
inline std::optional<std::string> nodal_config_get(std::string_view key) {
  std::lock_guard lock(nodal_shared_config_mutex());
  auto text = nodal_read_text_file(nodal_shared_config_path());
  if (!text) return std::nullopt;
  const auto file = NodalPropertiesFile::parse(std::move(*text));
  if (!file) return std::nullopt;
  const auto* entry = file->find(key);
  if (!entry) return std::nullopt;
  return entry->value;
}

inline std::optional<double> nodal_config_get_double(std::string_view key) {
  const auto value = nodal_config_get(key);
  if (!value || value->empty()) return std::nullopt;
  char* end = nullptr;
  const double parsed = std::strtod(value->c_str(), &end);
  if (!end || end == value->c_str() || !std::isfinite(parsed)) return std::nullopt;
  return parsed;
}

// the original framework's getBoolValue: "1"/"true" (any case) are true, anything else false;
// `fallback` when the key is absent.
inline bool nodal_config_get_bool(std::string_view key, bool fallback) {
  const auto value = nodal_config_get(key);
  if (!value) return fallback;
  std::string lower = *value;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
  if (lower == "true") return true;
  char* end = nullptr;
  const long parsed = std::strtol(lower.c_str(), &end, 10);
  return end != lower.c_str() && parsed != 0;
}

inline bool nodal_config_set(std::string_view key, std::string_view value) {
  std::lock_guard lock(nodal_shared_config_mutex());
  auto& log = nodal_shared_config_log();
  const auto path = nodal_shared_config_path();
  std::error_code error;
  std::string text;
  if (std::filesystem::exists(path, error)) {
    auto existing = nodal_read_text_file(path);
    if (!existing) {
      log.last_error = "cannot read " + path.string();
      return false;
    }
    text = std::move(*existing);
  } else {
    text = NodalPropertiesFile::empty_text();
  }
  const auto file = NodalPropertiesFile::parse(text);
  if (!file) {
    log.last_error = "not written: " + path.string() + " does not parse as a PropertiesFile";
    std::fprintf(stderr, "Nodal settings: %s\n", log.last_error.c_str());
    return false;
  }
  if (const auto* entry = file->find(key); entry && entry->value && *entry->value == value) return true;
  const auto updated = file->with_value(key, value);
  if (!updated) {
    log.last_error = "not written: " + std::string(key) + " holds XML";
    return false;
  }
  std::filesystem::create_directories(path.parent_path(), error);
  // back up the file once per process, before its first change
  if (log.backup.empty() && std::filesystem::exists(path, error)) {
    const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    const auto backup = path.string() + ".pulp-backup-" + std::to_string(stamp);
    std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing, error);
    if (error) {
      log.last_error = "not written: backup failed (" + error.message() + ")";
      return false;
    }
    log.backup = backup;
  }
  const auto temporary = path.string() + ".pulp-tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out << *updated;
    out.flush();
    if (!out) {
      out.close();
      std::filesystem::remove(temporary, error);
      log.last_error = "not written: cannot write " + temporary;
      return false;
    }
  }
  std::filesystem::rename(temporary, path, error);
  if (error) {
    std::filesystem::remove(temporary, error);
    log.last_error = "not written: replace failed";
    return false;
  }
  log.last_error.clear();
  return true;
}

inline bool nodal_config_set_bool(std::string_view key, bool value) {
  return nodal_config_set(key, value ? "1" : "0");
}

inline bool nodal_config_set_int(std::string_view key, long long value) {
  return nodal_config_set(key, std::to_string(value));
}

// The framework writes a double as "125.0" or "137.5".
inline bool nodal_config_set_double(std::string_view key, double value) {
  char text[64];
  if (std::nearbyint(value) == value) std::snprintf(text, sizeof text, "%.1f", value);
  else std::snprintf(text, sizeof text, "%.15g", value);
  return nodal_config_set(key, text);
}

}  // namespace pulp_importer_native_nodal
