#pragma once

#include "rml_control_action.hpp"

// Private, renderer-neutral product seam for the opt-in RmlUi editor.  This
// header deliberately knows nothing about the frontend toolkit, RmlUi, or a
// product adapter creates a snapshot from its authoritative state and passes
// it here before loading a document.  The native AU/CLAP editor does not use
// this type.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace pulp_importer_rml {

struct ProductSnapshot final {
  uint8_t part = 0;
  int lfo2_dest_value = 0;
  std::string patch_name;
  std::string patch_datasource;
  std::string patch_categories;
  std::string patch_tags;
  std::string status;
};

// These are the direct model names used by the existing RmlUi scripts.  The
// adapter callback can map them to DataModelConstructor::Bind/BindFunc values
// without exposing any RmlUi headers in the product bridge.
struct DirectFields final {
  std::optional<uint8_t> part_current;
  std::optional<int> lfo2_dest_value;
  std::optional<std::string> patch_name;
  std::optional<std::string> patch_datasource;
  std::optional<std::string> patch_categories;
  std::optional<std::string> patch_tags;
  std::optional<std::string> status;

  friend bool operator==(const DirectFields& left, const DirectFields& right) {
    return left.part_current == right.part_current &&
           left.lfo2_dest_value == right.lfo2_dest_value &&
           left.patch_name == right.patch_name &&
           left.patch_datasource == right.patch_datasource &&
           left.patch_categories == right.patch_categories &&
           left.patch_tags == right.patch_tags && left.status == right.status;
  }
};

class ProductHostAdapter final {
 public:
  enum class GesturePhase : uint8_t { Begin, Update, End };
  enum class BrowserAction : uint8_t {
    Previous,
    Next,
    StoreProgram,
    StorePerformance,
  };
  using PublishCallback = std::function<bool(const DirectFields&)>;
  using DirtyCallback = std::function<void(std::string_view)>;
  using WriteCallback = std::function<std::optional<ProductSnapshot>(
      uint8_t, int, GesturePhase)>;
  using RebindCallback =
      std::function<std::optional<ProductSnapshot>(uint8_t)>;
  using PresetCallback =
      std::function<std::optional<ProductSnapshot>(bool next)>;
  using BrowserCallback =
      std::function<std::optional<ProductSnapshot>(BrowserAction)>;

  ProductHostAdapter(PublishCallback publish, DirtyCallback dirty,
                     WriteCallback write_lfo2_dest = {},
                     RebindCallback rebind = {}, PresetCallback preset = {})
      : publish_(std::move(publish)),
        dirty_(std::move(dirty)),
        write_lfo2_dest_(std::move(write_lfo2_dest)),
        rebind_(std::move(rebind)),
        preset_(std::move(preset)) {}

  ProductHostAdapter(PublishCallback publish, DirtyCallback dirty,
                     WriteCallback write_lfo2_dest, RebindCallback rebind,
                     PresetCallback preset, BrowserCallback browser)
      : publish_(std::move(publish)),
        dirty_(std::move(dirty)),
        write_lfo2_dest_(std::move(write_lfo2_dest)),
        rebind_(std::move(rebind)),
        preset_(std::move(preset)),
        browser_(std::move(browser)) {}

  // Publish an authoritative product snapshot. std::nullopt is an explicit
  // PatchManager deselection: every patch field is cleared, while the current
  // part remains available to the document. The callback must accept the
  // complete replacement or the adapter leaves the prior model untouched.
  bool publish(std::optional<ProductSnapshot> snapshot) {
    if (snapshot && !valid(*snapshot)) return false;
    DirectFields next = fields_for(snapshot);
    // A browser deselection changes PatchManager state, not the selected
    // current part. Keep partCurrent bound while clearing every patch field.
    if (!snapshot && fields_) {
      next.part_current = fields_->part_current;
      next.lfo2_dest_value = fields_->lfo2_dest_value;
    }
    if (publish_ && !publish_(next)) return false;
    const auto previous = fields_;
    fields_ = next;
    selected_ = snapshot.has_value();
    dirty_changes(previous, next);
    return true;
  }

  bool set_lfo2_dest(int value,
                     GesturePhase phase = GesturePhase::Update) {
    if (!selected_ || !fields_ || !fields_->part_current ||
        !fields_->lfo2_dest_value || value < kLfo2DestMin ||
        value > kLfo2DestMax)
      return false;
    if (*fields_->lfo2_dest_value == value) return true;
    if (!write_lfo2_dest_) return false;
    const auto updated = write_lfo2_dest_(*fields_->part_current, value, phase);
    if (!updated || !valid(*updated) || updated->part != *fields_->part_current ||
        updated->lfo2_dest_value != value)
      return false;
    return publish(*updated);
  }

  // Route a source-authored `param`/`valueOn`/`valueOff` action through the
  // same authoritative write and readback path used by native controls.  The
  // allowlist is intentional: an unknown parameter must never turn into an
  // untyped host write merely because a skin authored it.
  bool apply_control_action(const ControlAction& action) {
    if (action.parameter != "Lfo2Dest") return false;
    return set_lfo2_dest(action.value, GesturePhase::End);
  }

  ControlActionCallback control_action_callback() {
    return [this](const ControlAction& action) {
      return apply_control_action(action);
    };
  }

  bool rebind_current_part(uint8_t part) {
    if (part >= kPartCount || !rebind_) return false;
    const auto updated = rebind_(part);
    if (!updated || !valid(*updated) || updated->part != part) return false;
    return publish(*updated);
  }

  // A browser step is accepted only when the product returns a complete,
  // authoritative replacement snapshot.  A missing snapshot is rejection,
  // not deselection: stale browser fields must remain untouched.
  bool step_preset(bool next) {
    if (!selected_) return false;
    const auto updated = browser_
        ? browser_(next ? BrowserAction::Next : BrowserAction::Previous)
        : (preset_ ? preset_(next) : std::nullopt);
    if (!updated || !valid(*updated)) return false;
    return publish(*updated);
  }

  // Store is a momentary browser action.  The product must return a complete
  // authoritative snapshot after the write; a missing or malformed response
  // leaves the previously published model untouched.
  bool store_program() { return store(BrowserAction::StoreProgram); }

  bool store_performance() { return store(BrowserAction::StorePerformance); }

  const std::optional<DirectFields>& fields() const noexcept { return fields_; }

  static constexpr int kLfo2DestMin = 0;
  static constexpr int kLfo2DestMax = 8;
  static constexpr uint8_t kPartCount = 4;

 private:
  static bool valid(const ProductSnapshot& value) {
    return value.part < kPartCount &&
           value.lfo2_dest_value >= kLfo2DestMin &&
           value.lfo2_dest_value <= kLfo2DestMax && !value.patch_name.empty() &&
           !value.patch_datasource.empty() && !value.status.empty();
  }

  static DirectFields fields_for(
      const std::optional<ProductSnapshot>& snapshot) {
    if (!snapshot) return {};
    return {snapshot->part,
            snapshot->lfo2_dest_value,
            snapshot->patch_name,
            snapshot->patch_datasource,
            snapshot->patch_categories,
            snapshot->patch_tags,
            snapshot->status};
  }

  void dirty_changes(const std::optional<DirectFields>& previous,
                     const DirectFields& next) {
    if (!dirty_) return;
    const auto changed = [&](auto member, std::string_view name) {
      if (!previous || (*previous).*member != next.*member) dirty_(name);
    };
    changed(&DirectFields::part_current, "partCurrent");
    changed(&DirectFields::lfo2_dest_value, "Lfo2Dest_value");
    changed(&DirectFields::patch_name, "patchName");
    changed(&DirectFields::patch_datasource, "patchDatasource");
    changed(&DirectFields::patch_categories, "patchCategories");
    changed(&DirectFields::patch_tags, "patchTags");
    changed(&DirectFields::status, "status");
  }

  PublishCallback publish_;
  DirtyCallback dirty_;
  WriteCallback write_lfo2_dest_;
  RebindCallback rebind_;
  PresetCallback preset_;
  BrowserCallback browser_;
  std::optional<DirectFields> fields_;
  bool selected_ = false;

  bool store(BrowserAction action) {
    if (!selected_ || !browser_) return false;
    const auto updated = browser_(action);
    if (!updated || !valid(*updated)) return false;
    return publish(*updated);
  }
};

}  // namespace pulp_importer_rml
