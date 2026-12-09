#include "nodal_rml_document_transform.hpp"

#include "nodal_test_require.hpp"
#include <string>

int main() {
  std::string document =
      R"(<rml><head></head><body><img id="page_1_main" class="jucePos" src="panel_1_main.png" tabgroup="pages" tabpage="0" style="left: 60dp; top: 60dp; width: 2153dp; height: 803dp;"><img id="conditional" src="panel_1_main_lfo2.png"></img><button id="led"/></img><div id="page_2_browser"/></body></rml>)";
  NODAL_REQUIRE(pulp_importer_native_nodal::rewrite_nodal_main_page_root(document));
  NODAL_REQUIRE(document.find("<div id=\"page_1_main\"") != std::string::npos);
  NODAL_REQUIRE(document.find("src=\"panel_1_main.png\"") == std::string::npos);
  NODAL_REQUIRE(document.find("decorator: image(panel_1_main.png scale-none left top);") !=
         std::string::npos);
  NODAL_REQUIRE(document.find("z-index: 0;") != std::string::npos);
  // The stacking rules are inserted once, verbatim. Whether RmlUi honours
  // them is asserted on the live document's computed z-index by
  // native_nodal_rml_stacking; this test only checks the text is placed.
  NODAL_REQUIRE(document.find(pulp_importer_native_nodal::kNodalRmlStackingStyle) != std::string::npos);
  NODAL_REQUIRE(document.find("!important") == std::string::npos);
  NODAL_REQUIRE(document.find("<button id=\"led\"/>") != std::string::npos);
  NODAL_REQUIRE(document.find("</div>") != std::string::npos);
  NODAL_REQUIRE(!pulp_importer_native_nodal::rewrite_nodal_main_page_root(document));

  // The framework export authors footer controls before the page image. The page
  // container moves to just after the background so the footer paints after
  // it, and the move must not inject markup or text of its own.
  std::string exported =
      R"(<rml><head></head><body><img id="bg" src="bg.png"></img><button id="footer_store" class="juceButton"/><img id="page_1_main" class="jucePos" src="panel_1_main.png" style="left: 60dp; top: 60dp; width: 2153dp; height: 803dp;"><div id="nested"></div><button id="led"/></img></body></rml>)";
  NODAL_REQUIRE(pulp_importer_native_nodal::rewrite_nodal_main_page_root(exported));
  const auto bg_close = exported.find("</img>", exported.find("<img id=\"bg\""));
  const auto page = exported.find("<div id=\"page_1_main\"");
  const auto footer = exported.find("<button id=\"footer_store\"");
  NODAL_REQUIRE(bg_close != std::string::npos && page != std::string::npos &&
         footer != std::string::npos);
  NODAL_REQUIRE(bg_close < page && page < footer);
  NODAL_REQUIRE(exported.find("<div id=\"nested\"></div><button id=\"led\"/></div>", page) !=
         std::string::npos);
  NODAL_REQUIRE(exported.find('\\') == std::string::npos);

  // Layout px lengths become dp at the editor's fit, sprite rectangles,
  // other units, comments and identifiers containing "px" do not
  std::string rcss =
      "@spritesheet knobs { src: knobs.png; knob_0: 0px 113px 113px 113px; }\n"
      ".listentry { height: 1.2em; border: 2px transparent; padding: 4dp; }\n"
      "/* border: 2px */ treenode { border-top: 2px #0f0; margin: -1px 0.5px; left: 0px; }\n"
      ".pxlabel { width: 10dp; } #box2px { top: 3px; }";
  NODAL_REQUIRE(pulp_importer_native_nodal::scale_layout_px(rcss, 0.5f) == 6);
  NODAL_REQUIRE(rcss.find("knob_0: 0px 113px 113px 113px;") != std::string::npos);
  NODAL_REQUIRE(rcss.find("border: 4dp transparent; padding: 4dp;") != std::string::npos);
  NODAL_REQUIRE(rcss.find("/* border: 2px */") != std::string::npos);
  NODAL_REQUIRE(rcss.find("border-top: 4dp #0f0; margin: -2dp 1dp; left: 0dp;") != std::string::npos);
  NODAL_REQUIRE(rcss.find(".pxlabel { width: 10dp; } #box2px { top: 6dp; }") != std::string::npos);
  NODAL_REQUIRE(pulp_importer_native_nodal::scale_layout_px(rcss, 0.5f) == 0);
  return 0;
}
