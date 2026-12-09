#include <pulp/view/rmlui_backend.hpp>

#include <cstdio>

int main() {
  using namespace pulp::view::rmlui;

  // This is deliberately a Pulp SDK consumer test, not a replacement for the
  // ROM-backed Nodal host probe. It verifies the installed exported target can
  // create, load, render, and tear down one RmlUi context through Pulp's
  // renderer-neutral contract.
  Headless headless;
  headless.add_asset("main.rml",
                     "<rml><body><div style='display:block;width:40px;height:20px;"
                     "background-color:#204060;'></div></body></rml>");
  Backend backend(headless, headless, headless, &headless);
  if (backend.open(320, 200) != Status::ok) {
    std::fputs("PULP_RMLUI_SDK_CONSUMER_FAIL open\n", stderr);
    return 1;
  }
  if (backend.load_document("main.rml") != Status::ok) {
    std::fputs("PULP_RMLUI_SDK_CONSUMER_FAIL load_document\n", stderr);
    return 1;
  }
  backend.render();
  if (headless.frame_width() != 320 || headless.frame_height() != 200 ||
      headless.commands().empty()) {
    std::fputs("PULP_RMLUI_SDK_CONSUMER_FAIL render\n", stderr);
    return 1;
  }
  backend.close();
  if (backend.is_open()) {
    std::fputs("PULP_RMLUI_SDK_CONSUMER_FAIL close\n", stderr);
    return 1;
  }
  std::puts("PULP_RMLUI_SDK_CONSUMER_PASS");
  return 0;
}
