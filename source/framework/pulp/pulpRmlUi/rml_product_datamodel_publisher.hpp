#pragma once

#include "rml_product_host_adapter.hpp"
#include "rml_api_compat.hpp"

#include <RmlUi/Core/DataModelHandle.h>

#include <functional>
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace pulp_importer_rml {

// Private bridge from the renderer-neutral product fields to RmlUi's public
// DataModelConstructor API.  A host creates the two model constructors, binds
// them before LoadDocument, and routes ProductHostAdapter publication/dirty
// callbacks to apply()/dirty().  No native format target owns this type.
class ProductDataModelPublisher final {
 public:
  using Lfo2DestSetter = std::function<bool(int)>;
  using ControlSyncCallback = std::function<void()>;

  ProductDataModelPublisher(pulp::rml::CoreInstance& core,
                            Rml::DataModelConstructor& part_current,
                            Rml::DataModelConstructor& patch_manager,
                            Lfo2DestSetter setter = {},
                            ControlSyncCallback control_sync = {})
      : core_(core),
        part_current_(part_current),
        patch_manager_(patch_manager),
        lfo2_dest_setter_(std::move(setter)),
        control_sync_(std::move(control_sync)) {}

  bool bind() {
    if (bound_) return true;
    if (!part_current_.BindFunc("part", [this](Rml::Variant& value) {
          value = fields_.part_current.value_or(0);
        }) ||
        !part_current_.BindFunc("Lfo2Dest_value", [this](Rml::Variant& value) {
          value = fields_.lfo2_dest_value.value_or(0);
        }, [this](const Rml::Variant& value) {
          if (lfo2_dest_setter_) lfo2_dest_setter_(pulp::rml::VariantGet<int>(value, core_));
        }) ||
        !part_current_.BindFunc("Lfo2Dest_text", [this](Rml::Variant& value) {
          value = Rml::String(std::to_string(fields_.lfo2_dest_value.value_or(0)));
        }) ||
        !part_current_.BindFunc("Lfo2Dest_min", [](Rml::Variant& value) {
          value = 0;
        }) ||
        !part_current_.BindFunc("Lfo2Dest_max", [](Rml::Variant& value) {
          value = 8;
        }) ||
        !part_current_.BindFunc("Lfo2Dest_default", [](Rml::Variant& value) {
          value = 0;
        }) ||
        !patch_manager_.BindFunc("patchName", [this](Rml::Variant& value) {
          value = Rml::String(fields_.patch_name.value_or(""));
        }) ||
        !patch_manager_.BindFunc("patchDatasource", [this](Rml::Variant& value) {
          value = Rml::String(fields_.patch_datasource.value_or(""));
        }) ||
        !patch_manager_.BindFunc("patchCategories", [this](Rml::Variant& value) {
          value = Rml::String(fields_.patch_categories.value_or(""));
        }) ||
        !patch_manager_.BindFunc("patchTags", [this](Rml::Variant& value) {
          value = Rml::String(fields_.patch_tags.value_or(""));
        }) ||
        !patch_manager_.BindFunc("status", [this](Rml::Variant& value) {
          value = Rml::String(fields_.status.value_or(""));
        }))
      return false;
    part_handle_ = part_current_.GetModelHandle();
    patch_handle_ = patch_manager_.GetModelHandle();
    bound_ = static_cast<bool>(part_handle_) && static_cast<bool>(patch_handle_);
    return bound_;
  }

  bool apply(const DirectFields& fields) {
    if (!bound_) return false;
    changed_ = {
        !has_applied_ || fields_.part_current != fields.part_current,
        !has_applied_ || fields_.lfo2_dest_value != fields.lfo2_dest_value,
        !has_applied_ || fields_.patch_name != fields.patch_name,
        !has_applied_ || fields_.patch_datasource != fields.patch_datasource,
        !has_applied_ || fields_.patch_categories != fields.patch_categories,
        !has_applied_ || fields_.patch_tags != fields.patch_tags,
        !has_applied_ || fields_.status != fields.status};
    fields_ = fields;
    has_applied_ = true;
    return true;
  }

  // Publish one complete authoritative replacement and dirty every changed
  // model field. Hosts use this as the ProductHostAdapter publication callback
  // after browser/preset actions; a failed apply leaves the previous model
  // values untouched and therefore cannot expose stale partial state.
  bool publish_fields(const DirectFields& fields) {
    if (!apply(fields)) return false;
    for (const auto name : {"part", "Lfo2Dest_value", "patchName",
                            "patchDatasource", "patchCategories", "patchTags",
                            "status"})
      dirty(name);
    return true;
  }

  std::function<bool(const DirectFields&)> publication_callback() {
    return [this](const DirectFields& fields) { return publish_fields(fields); };
  }

  bool dirty(std::string_view name) {
    if (!bound_) return false;
    if ((name == "partCurrent" || name == "part") && changed_[0]) {
      part_handle_.DirtyVariable("part");
      changed_[0] = false;
      return true;
    }
    if (name == "Lfo2Dest_value" && changed_[1]) {
      part_handle_.DirtyVariable("Lfo2Dest_value");
      part_handle_.DirtyVariable("Lfo2Dest_text");
      if (control_sync_) control_sync_();
      changed_[1] = false;
      return true;
    }
    const auto patch_index = name == "patchName"       ? 2
                             : name == "patchDatasource" ? 3
                             : name == "patchCategories" ? 4
                             : name == "patchTags"       ? 5
                             : name == "status"          ? 6
                                                        : -1;
    if (patch_index >= 0 && changed_[static_cast<size_t>(patch_index)]) {
      patch_handle_.DirtyVariable(Rml::String(name));
      changed_[static_cast<size_t>(patch_index)] = false;
      return true;
    }
    return false;
  }

  const DirectFields& fields() const noexcept { return fields_; }
  Rml::DataModelHandle part_handle() const noexcept { return part_handle_; }
  Rml::DataModelHandle patch_handle() const noexcept { return patch_handle_; }

 private:
  pulp::rml::CoreInstance& core_;
  Rml::DataModelConstructor& part_current_;
  Rml::DataModelConstructor& patch_manager_;
  Lfo2DestSetter lfo2_dest_setter_;
  ControlSyncCallback control_sync_;
  Rml::DataModelHandle part_handle_;
  Rml::DataModelHandle patch_handle_;
  DirectFields fields_;
  std::array<bool, 7> changed_{};
  bool has_applied_ = false;
  bool bound_ = false;
};

}  // namespace pulp_importer_rml
