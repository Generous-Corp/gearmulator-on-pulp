#include "nodal_editor_scale.hpp"
#include "nodal_resize_grip.hpp"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace pulp_importer_native_nodal;

namespace {
int failures = 0;
void check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}
}  // namespace

int main() {
  // The default editor size is the original product's 100 % scale.
  check(kNodalEditorWidth == 1137 && kNodalEditorHeight == 598,
        "design space is 1137x598");
  const auto hints = nodal_editor_view_size();
  check(hints.preferred_width == 1137 && hints.preferred_height == 598,
        "default view size is 1137x598");
  check(hints.design_width == 1137 && hints.design_height == 598,
        "design space is pinned at 1137x598");
  check(nodal_editor_size_for_scale(100.0) == NodalScaledSize{1137, 598},
        "100 % maps to 1137x598");

  // The scale choices the product offers, each with a proportional size.
  const std::array<int, 11> expected{50, 65, 75, 85, 100, 125, 150, 175, 200, 250, 300};
  check(kNodalEditorScaleChoices == expected, "scale choices match the product");
  check(nodal_editor_size_for_scale(50.0) == NodalScaledSize{568, 299}, "50 % size");
  check(nodal_editor_size_for_scale(200.0) == NodalScaledSize{2275, 1197}, "200 % size");
  check(nodal_editor_size_for_scale(400.0) == NodalScaledSize{4550, 2394}, "400 % size");
  for (const int choice : kNodalEditorScaleChoices) {
    const auto size = nodal_editor_size_for_scale(choice);
    check(std::abs(size.width * kNodalAuthoredHeight / kNodalAuthoredWidth - size.height) <= 1.0,
          "every scale keeps the authored aspect");
    const auto open = nodal_editor_view_size(choice);
    check(open.preferred_width == size.width && open.preferred_height == size.height &&
              open.design_width == size.width && open.design_height == size.height,
          "the design space is the opening size");
    check(nodal_scale_is_choice(nodal_scale_percent_for_width(size.width), choice),
          "a window width maps back to its scale");
  }
  check(kNodalEditorMinWidth == nodal_editor_size_for_scale(50.0).width &&
            kNodalEditorMaxWidth == nodal_editor_size_for_scale(400.0).width,
        "resize envelope spans the smallest and largest scale");

  // Persistence goes through the shared settings file's "scale" key, outside any preset.
  const auto dir = std::filesystem::temp_directory_path() / "pulp-nodal-editor-scale-test";
  std::error_code error;
  std::filesystem::remove_all(dir, error);
  std::filesystem::create_directories(dir, error);
  const auto path = dir / "editor-scale.v1";
  const auto config = dir / "NodalRed2x.xml";
  setenv("PULP_NODAL_EDITOR_SCALE_PATH", path.c_str(), 1);
  setenv("PULP_NODAL_CONFIG_PATH", config.c_str(), 1);

  check(!nodal_read_editor_scale(path), "a missing preference is absent");
  check(nodal_stored_editor_scale() == 100.0, "no stored scale opens at 100 %");
  check(nodal_editor_view_size(nodal_stored_editor_scale()).preferred_width == 1137,
        "no stored scale opens at the default size");
  for (const double percent : {50.0, 75.0, 125.0, 300.0, 400.0, 113.5}) {
    check(nodal_store_editor_scale(percent), "scale write");
    const auto read = nodal_config_get_double("scale");
    check(read && std::abs(*read - percent) < 1e-6, "scale round-trips through the shared key");
    check(nodal_stored_editor_scale() == percent, "stored scale is the one written");
    check(nodal_editor_view_size(nodal_stored_editor_scale()).preferred_width ==
              nodal_editor_size_for_scale(percent).width,
          "the editor opens at the stored scale");
  }
  // The original writes the key itself ("125" from its settings page, "125.0" from a resize).
  check(nodal_config_set("scale", "250"), "an integer scale as the original's settings page writes it");
  check(nodal_stored_editor_scale() == 250.0, "an integer scale is read");
  // Out of range in the shared file opens at 100 % (the original allows 25 % through MCP).
  check(nodal_config_set("scale", "25"), "write");
  check(nodal_stored_editor_scale() == 100.0, "an out-of-range shared scale opens at 100 %");

  // The old preference file moves into the shared key once and is kept.
  std::filesystem::remove(config, error);
  check(nodal_write_editor_scale(path, 175.0), "old preference written");
  check(nodal_stored_editor_scale() == 175.0, "the old preference is migrated");
  check(std::filesystem::exists(path) && std::filesystem::exists(path.string() + ".migrated"),
        "the old file stays and the migration is marked");
  check(nodal_store_editor_scale(85.0) && nodal_stored_editor_scale() == 85.0,
        "after migration the shared key wins");
  check(nodal_write_editor_scale(path, 300.0), "old preference changed later");
  check(nodal_stored_editor_scale() == 85.0, "the migration happens once");

  // The old file's own parser still rejects what it never wrote.
  for (const char* bad : {"scale=150\n", "pulp.nodal.editor-scale.v1\nscale=\n",
                          "pulp.nodal.editor-scale.v1\nscale=abc\n",
                          "pulp.nodal.editor-scale.v1\nscale=10\n",
                          "pulp.nodal.editor-scale.v1\nscale=9000\n",
                          "pulp.nodal.editor-scale.v1\nscale=nan\n",
                          "pulp.nodal.editor-scale.v1\nscale=150"}) {
    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out << bad;
    }
    check(!nodal_read_editor_scale(path), "malformed preference is rejected");
  }
  check(!nodal_write_editor_scale(path, std::nan("")), "a non-number is not written");
  check(!nodal_store_editor_scale(std::nan("")), "a non-number is not stored");
  check(nodal_sanitize_scale_percent(0.0) == 100.0 && nodal_sanitize_scale_percent(1e9) == 100.0,
        "out-of-range scale sanitizes to the default");

  std::filesystem::remove_all(dir, error);
  if (failures == 0) std::cout << "native_nodal_editor_scale_test: PASS\n";
  return failures == 0 ? 0 : 1;
}
