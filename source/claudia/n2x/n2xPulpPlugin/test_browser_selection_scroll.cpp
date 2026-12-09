#include "browser_selection_state.h"

#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

int main() {
  auto check = [](std::size_t actual, std::size_t expected, const char* name) {
    if (actual != expected) {
      std::cerr << name << ": expected " << expected << ", got " << actual << "\n";
      return false;
    }
    return true;
  };
  const std::vector<std::size_t> catalog{10, 11, 12, 13, 14, 15, 16, 17, 18};
  bool pass = true;
  pass &= check(native_nodal::preserve_browser_scroll(catalog, 17, 0, 5), 3, "off-page selection");
  pass &= check(native_nodal::preserve_browser_scroll(catalog, 12, 4, 5), 2, "selection above viewport");
  pass &= check(native_nodal::preserve_browser_scroll(catalog, 16, 3, 5), 3, "selection in viewport");
  pass &= check(native_nodal::preserve_browser_scroll(catalog, 18, 99, 5), 4, "scroll clamp");
  const std::vector<std::size_t> filtered{10, 11, 12};
  pass &= check(native_nodal::preserve_browser_scroll(filtered, 17, 4, 5), 0, "filtered selection reset");
  pass &= check(native_nodal::browser_source_row_visible("Imported/Deep", "deep", false), 1,
                "collapsed nested search match");
  pass &= check(native_nodal::browser_source_row_visible("Imported/Deep", "other", true), 0,
                "nonmatching source search");
  pass &= check(native_nodal::browser_source_row_visible("Imported/Deep", "", false), 0,
                "collapsed nested normal tree");
  pass &= check(native_nodal::browser_source_row_visible("Imported/Deep", "", true), 1,
                "expanded nested normal tree");
  if (!pass) return 1;
  std::cout << "browser selection scroll: PASS\n";
}
