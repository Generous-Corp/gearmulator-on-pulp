#pragma once

#include <pulp/runtime/crypto.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pulp_importer_native_nodal {

// Content keys, and tinted copies, for the textures an RmlUi session draws.
//
// Canvas backends cache decoded images by the SHA-256 of their bytes. Without
// a caller-supplied key the CoreGraphics canvas hashes the whole texture on
// every draw, and RmlUi draws a glyph atlas once per glyph: the Browser page
// spent ~430 ms per paint hashing its font atlas. RmlUi texture bytes are
// immutable once generated (the backend hands them out as
// shared_ptr<const std::string>), so a texture is hashed, and tinted, once per
// lifetime and the key is passed to the canvas with each draw.
//
// Entries are matched by the owning shared_ptr (through a weak_ptr), never by
// buffer address: a freed atlas whose memory is reused for new pixels never
// matches its old entry. UI thread only, like the session that owns it.
class NodalRmlTextureCache {
 public:
  struct Entry {
    std::weak_ptr<const std::string> source;
    bool tinted = false;
    std::uint32_t tint = 0;  // RGBA8 tint applied to an RGBA atlas
    std::vector<std::uint8_t> pixels;  // the tinted copy; empty when untinted
    std::string key;  // lowercase hex SHA-256 of the bytes drawn
    std::uint64_t used = 0;

    [[nodiscard]] const std::uint8_t* data() const {
      if (tinted) return pixels.data();
      const auto bytes = source.lock();
      return bytes ? reinterpret_cast<const std::uint8_t*>(bytes->data()) : nullptr;
    }
  };

  static constexpr std::size_t kMaxEntries = 64;

  // The bytes as RmlUi generated them.
  const Entry& untinted(const std::shared_ptr<const std::string>& source) {
    if (auto* entry = find(source, false, 0)) return *entry;
    Entry entry{source, false, 0, {}, {}, 0};
    entry.key = pulp::runtime::sha256_hex(
        reinterpret_cast<const std::uint8_t*>(source->data()), source->size());
    return insert(std::move(entry));
  }

  // A premultiplied RGBA atlas multiplied by `tint` (RGBA8), as RmlUi colours
  // glyphs through their vertex colour.
  template <class Tint>
  const Entry& tinted(const std::shared_ptr<const std::string>& source, std::uint32_t tint,
                      Tint&& apply) {
    if (auto* entry = find(source, true, tint)) return *entry;
    Entry entry{source, true, tint, {}, {}, 0};
    entry.pixels.assign(source->begin(), source->end());
    apply(entry.pixels);
    entry.key = pulp::runtime::sha256_hex(entry.pixels.data(), entry.pixels.size());
    return insert(std::move(entry));
  }

  [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
  [[nodiscard]] std::uint64_t hashes() const noexcept { return hashes_; }

 private:
  static bool same_owner(const std::weak_ptr<const std::string>& a,
                         const std::shared_ptr<const std::string>& b) {
    return !a.owner_before(b) && !b.owner_before(a);
  }

  Entry* find(const std::shared_ptr<const std::string>& source, bool tinted,
              std::uint32_t tint) {
    for (auto& entry : entries_)
      if (entry.tinted == tinted && entry.tint == tint && !entry.source.expired() &&
          same_owner(entry.source, source)) {
        entry.used = ++clock_;
        return &entry;
      }
    return nullptr;
  }

  const Entry& insert(Entry entry) {
    ++hashes_;
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [](const Entry& e) { return e.source.expired(); }),
                   entries_.end());
    if (entries_.size() >= kMaxEntries)
      entries_.erase(std::min_element(entries_.begin(), entries_.end(),
                                      [](const Entry& a, const Entry& b) {
                                        return a.used < b.used;
                                      }));
    entry.used = ++clock_;
    entries_.push_back(std::move(entry));
    return entries_.back();
  }

  std::vector<Entry> entries_;
  std::uint64_t clock_ = 0;
  std::uint64_t hashes_ = 0;
};

}  // namespace pulp_importer_native_nodal
