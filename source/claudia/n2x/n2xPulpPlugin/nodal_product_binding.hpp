#pragma once

#include "nodal_product_model.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace pulp_importer_native_nodal {

// The direct fields are the public model names consumed by a future RmlUi
// adapter.  This type intentionally has no RmlUi, framework, or renderer headers;
// an adapter can copy these values into DataModelConstructor::BindFunc fields
// after constructing its model and before loading a document.
struct NodalProductModelFields final {
  uint8_t part = 0;
  int lfo2_dest_value = 0;
  std::string patch_name;
  std::string patch_datasource;
  std::string patch_categories;
  std::string patch_tags;
  std::string status;

  friend bool operator==(const NodalProductModelFields& left,
                         const NodalProductModelFields& right) {
    return left.part == right.part &&
           left.lfo2_dest_value == right.lfo2_dest_value &&
           left.patch_name == right.patch_name &&
           left.patch_datasource == right.patch_datasource &&
           left.patch_categories == right.patch_categories &&
           left.patch_tags == right.patch_tags && left.status == right.status;
  }
  friend bool operator!=(const NodalProductModelFields& left,
                         const NodalProductModelFields& right) {
    return !(left == right);
  }
};

inline NodalProductModelFields nodal_product_model_fields(
    const NodalProductModelSnapshot& snapshot) {
  return {snapshot.part,
          snapshot.lfo2_dest_value,
          snapshot.patch_name,
          snapshot.patch_datasource,
          snapshot.patch_categories,
          snapshot.patch_tags,
          snapshot.status};
}

// Adapter-neutral publication and write contract for one Nodal instance.
//
// The caller owns the authoritative state and supplies callbacks for writes
// and part selection.  The binding never invents values, writes directly to
// the audio thread, or reports a successful write without an authoritative
// post-write snapshot.  This keeps the native UI path independent while
// giving a future RmlUi adapter one narrow seam to consume.
class NodalProductModelBinding final {
public:
  enum class GesturePhase : uint8_t { Begin, Update, End };
  using PublishCallback =
      std::function<bool(const NodalProductModelSnapshot&,
                         const NodalProductModelFields&)>;
  using DirtyCallback = std::function<void(std::string_view)>;
  using Lfo2DestWriter =
      std::function<std::optional<NodalProductModelSnapshot>(uint8_t, int,
                                                              GesturePhase)>;
  using CurrentPartProvider =
      std::function<std::optional<NodalProductModelSnapshot>(uint8_t)>;
  using RebindCallback =
      std::function<bool(uint8_t, const NodalProductModelFields&)>;
  using AuthoritativeCheck =
      std::function<bool(const NodalProductModelSnapshot&)>;

  NodalProductModelBinding(PublishCallback publish, DirtyCallback dirty,
                           Lfo2DestWriter write_lfo2_dest,
                           CurrentPartProvider current_part,
                           RebindCallback rebind,
                           AuthoritativeCheck authoritative = {})
      : publish_(std::move(publish)),
        dirty_(std::move(dirty)),
        write_lfo2_dest_(std::move(write_lfo2_dest)),
        current_part_(std::move(current_part)),
        rebind_(std::move(rebind)),
        authoritative_(std::move(authoritative)) {}

  // Publish an authoritative snapshot into the direct model fields.  Invalid
  // snapshots are rejected before any callback is invoked.  The initial
  // publication emits every field's dirty notification; subsequent
  // publications emit only fields whose readback changed.
  bool publish(const NodalProductModelSnapshot& snapshot) {
    if (!valid(snapshot)) return false;
    const auto fields = nodal_product_model_fields(snapshot);
    if (authoritative_ && !authoritative_(snapshot)) return false;
    const auto previous = fields_;
    if (publish_ && !publish_(snapshot, fields)) return false;
    fields_ = fields;
    snapshot_ = snapshot;
    if (dirty_) {
      if (!previous || previous->lfo2_dest_value != fields.lfo2_dest_value)
        dirty_("Lfo2Dest_value");
      if (!previous || previous->patch_name != fields.patch_name)
        dirty_("patchName");
      if (!previous || previous->patch_datasource != fields.patch_datasource)
        dirty_("patchDatasource");
      if (!previous || previous->patch_categories != fields.patch_categories)
        dirty_("patchCategories");
      if (!previous || previous->patch_tags != fields.patch_tags)
        dirty_("patchTags");
      if (!previous || previous->status != fields.status) dirty_("status");
    }
    return true;
  }

  // A setter is successful only when the product callback returns a matching,
  // validated post-write snapshot.  Equal writes are no-ops, which avoids
  // redundant host gestures and model dirties.
  bool set_lfo2_dest(int value, GesturePhase phase = GesturePhase::Update) {
    if (!fields_ || value < kLfo2DestMin || value > kLfo2DestMax)
      return false;
    if (fields_->lfo2_dest_value == value) return true;
    if (!write_lfo2_dest_) return false;
    const auto updated = write_lfo2_dest_(fields_->part, value, phase);
    if (!updated || updated->part != fields_->part ||
        updated->lfo2_dest_value != value || !valid(*updated))
      return false;
    return publish(*updated);
  }

  // Rebind all direct fields from the provider for a new current part.  The
  // provider must return a snapshot whose part exactly matches the request;
  // stale or missing state fails closed and leaves the prior model intact.
  bool rebind_current_part(uint8_t part) {
    if (part >= kPartCount || !current_part_) return false;
    const auto updated = current_part_(part);
    if (!updated || updated->part != part || !valid(*updated)) return false;
    const auto updated_fields = nodal_product_model_fields(*updated);
    if (rebind_ && !rebind_(part, updated_fields)) return false;
    if (!publish(*updated)) return false;
    return true;
  }

  const std::optional<NodalProductModelFields>& fields() const noexcept {
    return fields_;
  }
  const std::optional<NodalProductModelSnapshot>& snapshot() const noexcept {
    return snapshot_;
  }
  std::optional<uint8_t> current_part() const noexcept {
    return fields_ ? std::optional<uint8_t>(fields_->part) : std::nullopt;
  }

  static constexpr int kLfo2DestMin = 0;
  static constexpr int kLfo2DestMax = 8;
  static constexpr uint8_t kPartCount = 4;

private:
  static bool valid(const NodalProductModelSnapshot& snapshot) {
    // Metadata is product-owned and cannot be silently replaced by a fixture.
    return snapshot.part < kPartCount &&
           snapshot.lfo2_dest_value >= kLfo2DestMin &&
           snapshot.lfo2_dest_value <= kLfo2DestMax &&
           !snapshot.selected_identity.empty() &&
           nodal_valid_preset_dump(snapshot.selected_identity) &&
           !snapshot.patch_name.empty() &&
           !snapshot.patch_datasource.empty() && !snapshot.status.empty();
  }

  PublishCallback publish_;
  DirtyCallback dirty_;
  Lfo2DestWriter write_lfo2_dest_;
  CurrentPartProvider current_part_;
  RebindCallback rebind_;
  AuthoritativeCheck authoritative_;
  std::optional<NodalProductModelFields> fields_;
  std::optional<NodalProductModelSnapshot> snapshot_;
};

} // namespace pulp_importer_native_nodal
