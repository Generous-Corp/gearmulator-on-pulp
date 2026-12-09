#pragma once

#include "nodal_test_hooks.hpp"
#include "nodal_rml_lua_assets.hpp"
#include "nodal_rml_lua_bridge.hpp"
#include "nodal_rml_lua_interface.hpp"
#include "nodal_rml_document_transform.hpp"
#include "nodal_settings_links.hpp"
#include "nodal_rml_view.hpp"

#include <pulp/view/rmlui_backend.hpp>
#include <RmlUi/Lua/IncludeLua.h>

#include <dlfcn.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "nodal_rml_asset_manifest.hpp"

namespace pulp_importer_native_nodal {

// The production bundle owns a declared content closure.  The root is found
// beside the loaded plugin image, while PULP_NODAL_RML_ROOT is retained as a
// development override for an operator-supplied skin checkout.
class NodalRmlBundleAssets final : public pulp::view::rmlui::AssetProvider {
 public:
  // `pixels_per_point`: the backing scale of the window the editor shows in (2 on a Retina display),
  // shared with the view, which updates it and reloads the style sheets when it changes
  NodalRmlBundleAssets(NodalRmlHostAccess& access, std::uint32_t width,
                       std::uint32_t height, std::shared_ptr<float> pixels_per_point = nullptr)
      : rooted_(find_root(), nodal_rml_asset_manifest()),
        access_(access),
        // Fit the authored root exactly to the editor viewport. The input
        // router uses this same fit when mapping host coordinates back into
        // the authored 2275x1197 design space.
        root_scale_(std::min(static_cast<float>(width) / 2275.0f,
                             static_cast<float>(height) / 1197.0f)),
        pixels_per_point_(std::move(pixels_per_point)) {}

  pulp::view::rmlui::Status load(std::string_view path,
                                 pulp::view::rmlui::Asset& out) override {
    const auto status = rooted_.load(path, out);
    if (status == pulp::view::rmlui::Status::ok && path.size() > 5 &&
        path.substr(path.size() - 5) == ".rcss") {
      // px lengths keep the size the original gives them, one pixel of the
      // display (half a point on a Retina display), under the fit transform
      // below: the original lays out at a dp ratio of window pixels / 2275
      const float backing = pixels_per_point_ && *pixels_per_point_ > 0.0f ? *pixels_per_point_ : 1.0f;
      (void)scale_layout_px(out.bytes, root_scale_ * backing);
      return status;
    }
    if (status != pulp::view::rmlui::Status::ok ||
        path.find("n2xTrancy.rml") == std::string_view::npos)
      return status;

    // Usual Suspects skins declare the authored rootScale for the original
    // Framework editor.  Pulp hosts report the actual editor bounds separately;
    // fitting the authored 2275x1197 design here prevents a compact host from
    // opening on a clipped lower-right quadrant while leaving the source skin
    // bytes untouched. Pointer routing remains in the same source design
    // space, so buttons and knobs stay aligned with the rendered document.
    const auto marker = out.bytes.find("rootScale=");
    if (marker == std::string::npos || root_scale_ <= 0.0f)
      return status;
    const auto quote = out.bytes.find('"', marker);
    if (quote == std::string::npos)
      return status;
    const auto end = out.bytes.find('"', quote + 1);
    if (end == std::string::npos)
      return status;
    char scale[32] = {};
    std::snprintf(scale, sizeof(scale), "%.6f", root_scale_);
    out.bytes.replace(quote + 1, end - quote - 1, scale);
    // RmlUi does not implement the legacy rootScale attribute. Keep the
    // authored layout box so child coordinates remain in source space, then
    // apply the fit as a real RmlUi transform around the top-left origin. A
    // previous attempt changed the layout box to 840x442, which clipped the
    // source document and left the compact editor showing its lower section.
    const auto body_style = out.bytes.find(
        "style=\"left: 0dp; top: 0dp; width: 2275dp; height: 1197dp;\"");
    if (body_style != std::string::npos) {
      char dimensions[192] = {};
      std::snprintf(dimensions, sizeof(dimensions),
                    "style=\"left: 0dp; top: 0dp; width: 2275dp; height: 1197dp; transform: scale(%.6f); transform-origin: 0%% 0%%;\"",
                    root_scale_);
      out.bytes.replace(body_style, std::strlen(
          "style=\"left: 0dp; top: 0dp; width: 2275dp; height: 1197dp;\""),
                        dimensions);
    }
    (void)rewrite_nodal_main_page_root(out.bytes);
    (void)add_nodal_settings_links(out.bytes);
    // The source skin relies on the original framework's tab group implementation to hide the
    // two inactive page roots. RmlUi has no built-in meaning for those
    // source-specific attributes, so all three roots would otherwise paint
    // in document order (the performance panel wins the overlap) and absorb
    // pointer hits. Keep the source bytes immutable on disk while applying
    // the active page at the importer boundary. A page change causes the view
    // to reopen the document, which is UI-thread-only and leaves the audio
    // path untouched.
    for (const auto [id, page] :
         {std::pair<std::string_view, int>{"page_1_main", 0},
          {"page_2_browser", 1}, {"page_3_perf", 2}}) {
      const auto tag = out.bytes.find("id=\"" + std::string(id));
      if (tag == std::string::npos) continue;
      const auto start = out.bytes.rfind('<', tag);
      const auto end = out.bytes.find('>', tag);
      if (start == std::string::npos || end == std::string::npos ||
          end <= start) continue;
      const auto style = out.bytes.find("style=\"", start);
      if (style == std::string::npos || style > end) continue;
      const auto value_start = style + std::strlen("style=\"");
      const auto value_end = out.bytes.find('"', value_start);
      if (value_end == std::string::npos || value_end > end) continue;
      out.bytes.insert(value_end, std::string(" display: ") +
                                         (access_.rml_page() == page ? "block;"
                                                                      : "none;"));
    }
    return status;
  }

 private:
  static std::filesystem::path find_root() {
    if (const auto* override_root = std::getenv("PULP_NODAL_RML_ROOT");
        override_root != nullptr && *override_root != '\0')
      return std::filesystem::path(override_root);

    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&find_root), &info) == 0 ||
        info.dli_fname == nullptr)
      return {};
    auto cursor = std::filesystem::absolute(info.dli_fname).parent_path();
    for (int depth = 0; depth != 6 && !cursor.empty(); ++depth) {
      const auto candidate = cursor / "../Resources/rml";
      if (std::filesystem::is_regular_file(candidate / "n2xTrancy.rml"))
        return std::filesystem::weakly_canonical(candidate);
      cursor = cursor.parent_path();
    }
    return {};
  }

  pulp::view::rmlui::RootedAssetProvider rooted_;
  NodalRmlHostAccess& access_;
  float root_scale_ = 0.0f;
  std::shared_ptr<float> pixels_per_point_;
};

inline std::unique_ptr<pulp::view::View> make_nodal_rml_view(
    NodalRmlHostAccess& access, std::uint32_t width, std::uint32_t height) {
  if (NODAL_TEST_ENV("PULP_NODAL_AUTOMATION_SELFTEST"))
    std::fprintf(stderr, "NODAL_AUTOMATION_SELFTEST production_factory\n");
  auto pixels_per_point = std::make_shared<float>(1.0f);
  auto assets = std::make_unique<NodalRmlBundleAssets>(access, width, height, pixels_per_point);
  auto lua = std::make_unique<NodalRmlLuaInterface>(access);
  auto view = std::make_unique<NodalRmlView>(
      std::move(assets), std::move(lua),
      std::make_unique<NodalRmlActionSink>(access), access, width, height,
      "n2xTrancy.rml");
  view->set_pixels_per_point(std::move(pixels_per_point));
  if (NODAL_TEST_ENV("PULP_NODAL_AUTOMATION_SELFTEST")) {
    const auto [attempted, accepted] = view->automation_selftest();
    std::fprintf(stderr, "NODAL_AUTOMATION_SELFTEST production_rml_view attempted=%d accepted=%d\n",
                 attempted, accepted);
  }
  return view;
}

}  // namespace pulp_importer_native_nodal
