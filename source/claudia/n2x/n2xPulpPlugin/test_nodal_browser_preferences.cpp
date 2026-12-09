#include "nodal_browser_preferences.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

using namespace pulp_importer_native_nodal;

static int check(bool condition, const char* message) {
  if (!condition) std::cerr << message << '\n';
  return condition ? 0 : 1;
}

int main() {
  const auto path = std::filesystem::temp_directory_path() /
                    "pulp-nodal-browser-layout-test.v1";
  std::error_code error;
  std::filesystem::remove(path, error);
  std::filesystem::remove(path.string() + ".tmp", error);

  if (check(!nodal_read_browser_grid_mode(path), "missing preference was not absent"))
    return 1;
  if (check(nodal_write_browser_grid_mode(path, true), "grid preference write failed"))
    return 1;
  if (check(nodal_read_browser_grid_mode(path) == true,
            "grid preference did not round-trip"))
    return 1;
  if (check(nodal_write_browser_grid_mode(path, false), "list preference write failed"))
    return 1;
  if (check(nodal_read_browser_grid_mode(path) == false,
            "list preference did not round-trip"))
    return 1;

  {
    std::ofstream malformed(path, std::ios::binary | std::ios::trunc);
    malformed << "mode=grid\n";
  }
  if (check(!nodal_read_browser_grid_mode(path),
            "malformed preference did not fail closed"))
    return 1;

  std::filesystem::remove(path, error);
  std::filesystem::remove(path.string() + ".tmp", error);
  return 0;
}
